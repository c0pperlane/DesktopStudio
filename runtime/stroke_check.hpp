#pragma once

// Render the same Card as the resident window to a software bitmap so the assertions
// inspect physical coverage independently of monitor DPI, desktop visibility and GPU.
bool renderStrokeSample(IWICImagingFactory *factory, int dpi, const char *finish, std::vector<DWORD> &pixels)
{
    int width = scaled(192, dpi), height = scaled(32, dpi);
    IWICBitmap *bitmap = nullptr;
    if (!factory || FAILED(factory->CreateBitmap(width, height, GUID_WICPixelFormat32bppPBGRA,
                                                  WICBitmapCacheOnLoad, &bitmap)))
        return false;
    Tile t;
    t.w.type = "activeWindow";
    t.w.surface = "top";
    t.w.finish = finish;
    t.w.hasTheme = true;
    t.w.theme.bg = 0;
    t.w.theme.border = t.w.theme.accent = 0xffffff;
    t.w.theme.radius = 16;
    auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), float(dpi), float(dpi));
    HRESULT hr = d2d->CreateWicBitmapRenderTarget(bitmap, props, &t.target);
    if (SUCCEEDED(hr))
        hr = t.target->CreateSolidColorBrush(rgb(0), &t.brush);
    if (SUCCEEDED(hr))
    {
        t.target->BeginDraw();
        t.target->Clear(D2D1::ColorF(0, 0.f));
        Card(t, 192, 32).draw();
        hr = t.target->EndDraw();
    }
    if (SUCCEEDED(hr))
    {
        pixels.resize(size_t(width) * height);
        hr = bitmap->CopyPixels(nullptr, width * 4, UINT(pixels.size() * 4), reinterpret_cast<BYTE *>(pixels.data()));
    }
    release(bitmap);
    return SUCCEEDED(hr);
}

bool strokeRegionContainsPaint(const std::vector<DWORD> &pixels, int width, int height)
{
    HWND window = CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", nullptr, WS_POPUP, 0, 0, width, height,
                                  nullptr, nullptr, instance, nullptr);
    if (!window)
        return false;
    shapeTile(window, width, height, height / 2, true);
    HRGN region = CreateRectRgn(0, 0, 0, 0);
    RECT box{}, client{0, 0, width, height};
    bool ok = region && GetWindowRgn(window, region) == COMPLEXREGION &&
              GetRgnBox(region, &box) != ERROR && EqualRect(&box, &client) && !PtInRegion(region, 0, 0);
    int antialiased = 0;
    for (int y = 0; y < height && ok; ++y)
        for (int x = 0; x < width; ++x)
        {
            unsigned alpha = pixels[size_t(y) * width + x] >> 24;
            if (alpha && !PtInRegion(region, x, y))
                ok = false;
            if (alpha > 8 && alpha < 247 && x < height / 2 && y < height / 2)
                ++antialiased;
        }
    if (ok)
    {
        shapeTile(window, width, height, 0, true);
        ok = GetWindowRgn(window, region) == ERROR;
    }
    if (region)
        DeleteObject(region);
    DestroyWindow(window);
    return ok && antialiased > 1;
}

// The normal message loop completes a compositor fallback between paints.
void paintHiddenTile(Tile &tile)
{
    HWND original = tile.hwnd;
    paint(tile);
    MSG recover{};
    if (PeekMessageW(&recover, original, UseRedirected, UseRedirected, PM_REMOVE))
    {
        DispatchMessageW(&recover);
        if (tile.hwnd && tile.hwnd != original)
            paint(tile);
    }
}
bool checkHwndStrokeFallback()
{
    if (monitors.empty())
        return false;
    Tile tile;
    tile.w.id = "stroke-fallback";
    tile.w.type = "activeWindow";
    tile.w.surface = "top";
    tile.w.hasTheme = true;
    tile.w.theme.radius = 16;
    tile.rect = {0, 0, 192, 32};
    tileWindow(tile);
    if (!tile.hwnd || IsWindowVisible(tile.hwnd) ||
        !(GetWindowLongPtrW(tile.hwnd, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP))
        return false;

    HRGN before = CreateRectRgn(0, 0, 0, 0), after = CreateRectRgn(0, 0, 0, 0);
    bool ok = before && after && GetWindowRgn(tile.hwnd, before) == COMPLEXREGION;
    tile.layer.failed = true;
    tile.visible = true;
    HWND original = tile.hwnd;
    paintHiddenTile(tile);
    ok = ok && tile.hwnd && tile.hwnd != original && !IsWindow(original);
    ok = ok && tile.target && tile.redraws == 1 && !tile.layer.chain &&
         !(GetWindowLongPtrW(tile.hwnd, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP) &&
         GetWindowRgn(tile.hwnd, after) == COMPLEXREGION && !EqualRgn(before, after) &&
         !PtInRegion(after, 0, 0) && PtInRegion(after, 96, 16);
    if (before)
        DeleteObject(before);
    if (after)
        DeleteObject(after);
    return ok;
}

template <class Report> void checkStrokeCoverage(Report add)
{
    IWICImagingFactory *factory = nullptr;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IWICImagingFactory),
                     reinterpret_cast<void **>(&factory));
    const bool previousContrast = contrast;
    contrast = false;
    // Physical counts are independent design expectations, including fractional Windows scales.
    struct Sample { int dpi, normalPen, outlinePen; };
    for (const Sample sample : {Sample{96, 2, 2}, {120, 2, 3}, {144, 2, 3}, {192, 3, 4}})
        for (bool outline : {false, true})
        {
            const char *finish = outline ? "outline" : "soft";
            const int width = scaled(192, sample.dpi), height = scaled(32, sample.dpi);
            std::vector<DWORD> pixels;
            bool ok = renderStrokeSample(factory, sample.dpi, finish, pixels);
            if (ok)
            {
                const int pen = outline ? sample.outlinePen : sample.normalPen;
                DWORD border = pixels[width / 2], fill = 0xff000000;
                ok = (border >> 24) == 255 && (border & 255) > 100;
                for (int y = 0; y <= pen; ++y)
                {
                    DWORD expected = y == pen ? fill : border;
                    ok &= pixels[y * width + width / 2] == expected &&
                          pixels[(height - 1 - y) * width + width / 2] == expected;
                }
                // At the icon's middle column, its outline and title divider form three distinct white bars.
                int glyphPixels = 0;
                for (int y = scaled(6, sample.dpi); y < height - scaled(6, sample.dpi); ++y)
                {
                    DWORD pixel = pixels[y * width + scaled(17, sample.dpi)];
                    ok &= pixel == fill || pixel == 0xffffffffu;
                    glyphPixels += pixel == 0xffffffffu;
                }
                ok &= glyphPixels == 3 * sample.normalPen;
                ok &= strokeRegionContainsPaint(pixels, width, height);
            }
            auto name = std::string("strokeRaster_") + finish + "_" + std::to_string(sample.dpi);
            add(name.c_str(), ok);
        }
    add("strokeHwndFallback", checkHwndStrokeFallback());
    contrast = previousContrast;
    release(factory);
}
