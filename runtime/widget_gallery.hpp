#pragma once

// Deterministic showcase: only this offscreen command supplies example readings.
// The same Card::draw path serves the live Desktop Studio surfaces.
IWICBitmap *drawFixtureSleeve(IWICImagingFactory *factory)
{
    // Original geometric cover for the offscreen example. The live provider uses player artwork.
    constexpr int side = 160;
    std::vector<unsigned> pixels(side * side);
    for (int y = 0; y < side; y++)
        for (int x = 0; x < side; x++)
        {
            float u = x / float(side), v = y / float(side);
            unsigned color = blend(0x54496c, 0xe8b7a6, std::clamp(v * 1.25f + u * .12f, 0.f, 1.f));
            if (std::hypot(u - .66f, v - .355f) < .15f)
                color = 0xf7d3ac;
            for (int band = 0; band < 4; band++)
            {
                float ridge = .50f + band * .105f + .10f * std::sin(3.4f * u + band * .61f) +
                              .042f * std::cos(7.4f * u + band * .52f);
                if (v > ridge)
                    color = blend(0x99809f, 0x28263e, band / 3.f);
            }
            pixels[y * side + x] = 0xff000000 | color;
        }
    IWICBitmap *image = nullptr;
    factory->CreateBitmapFromMemory(side, side, GUID_WICPixelFormat32bppBGRA, side * 4, UINT(pixels.size() * 4),
                                    reinterpret_cast<BYTE *>(pixels.data()), &image);
    return image;
}
int renderWidgetGallery(const wchar_t *destination)
{
    galleryMode = true;
    IWICImagingFactory *factory = nullptr;
    IWICBitmap *bitmap = nullptr;
    ID2D1RenderTarget *target = nullptr;
    IWICStream *stream = nullptr;
    IWICBitmapEncoder *encoder = nullptr;
    IWICBitmapFrameEncode *frame = nullptr;
    constexpr UINT width = 960, height = 484;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  __uuidof(IWICImagingFactory), reinterpret_cast<void **>(&factory));
    if (SUCCEEDED(hr))
        hr = factory->CreateBitmap(width, height, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bitmap);
    if (SUCCEEDED(hr))
    {
        auto props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
        hr = d2d->CreateWicBitmapRenderTarget(bitmap, props, &target);
    }
    if (SUCCEEDED(hr))
    {
        current.theme = stockTheme("Midnight");
        sensors.cpu = 32;
        sensors.mem = 9.7 * 1073741824;
        sensors.memTotal = 32. * 1073741824;
        sensors.cores = {12, 23, 52, 69, 24, 45, 20, 11, 78, 33, 47, 38, 27, 14, 41, 55};
        for (int i = 0; i < 32; i++)
            bands[i] = BYTE(25 + 160 * std::abs(std::sin(i * .39f) * std::cos(i * .16f)));
        foregroundWindow.title = L"Desktop Studio";
        galleryCover = drawFixtureSleeve(factory);
        if (!galleryCover)
            hr = E_FAIL;
        helpers.mediaState["title"] = "Morning Light";
        helpers.mediaState["artist"] = "Audio preview";
        auto draw = [&](const char *type, float x, float y, float w, float h, const char *style = "",
                        const char *preset = "Midnight") {
            if (FAILED(hr))
                return;
            Tile t;
            t.target = target;
            target->AddRef();
            hr = target->CreateSolidColorBrush(rgb(0), &t.brush);
            if (FAILED(hr))
                return;
            t.w.type = type;
            t.w.style = style;
            t.w.surface = h <= 46 ? "top" : "desktop";
            t.w.hasTheme = true;
            t.w.theme = stockTheme(preset);
            target->SetTransform(D2D1::Matrix3x2F::Translation(x, y));
            Card(t, w, h).draw();
            if (t.w.type == "nowPlaying" && !t.sleeve)
                hr = E_FAIL;
        };
        target->BeginDraw();
        target->Clear(rgb(0x111111));
        draw("activeWindow", 24, 20, 170, 36);
        draw("bluetooth", 205, 20, 186, 36);
        draw("date", 403, 20, 154, 36);
        draw("systemArea", 569, 20, 248, 36);
        draw("clock", 828, 20, 108, 36);
        draw("clock", 24, 74, 352, 152, "digital");
        draw("clock", 390, 74, 294, 152, "analog", "Orbit");
        draw("clock", 698, 74, 238, 152, "minimal", "Inkline");
        draw("cores", 24, 240, 352, 134);
        draw("nowPlaying", 390, 240, 294, 134, "", "Smoke");
        draw("memory", 698, 240, 238, 134);
        draw("visualizer", 24, 388, 352, 76);
        draw("cpu", 390, 388, 294, 76, "", "Inkline");
        draw("date", 698, 388, 238, 76, "", "Smoke");
        HRESULT rendered = target->EndDraw();
        if (SUCCEEDED(hr))
            hr = rendered;
    }
    if (SUCCEEDED(hr))
        hr = factory->CreateStream(&stream);
    if (SUCCEEDED(hr))
        hr = stream->InitializeFromFilename(destination, GENERIC_WRITE);
    if (SUCCEEDED(hr))
        hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
    if (SUCCEEDED(hr))
        hr = encoder->Initialize(stream, WICBitmapEncoderNoCache);
    if (SUCCEEDED(hr))
        hr = encoder->CreateNewFrame(&frame, nullptr);
    if (SUCCEEDED(hr))
        hr = frame->Initialize(nullptr);
    if (SUCCEEDED(hr))
        hr = frame->SetSize(width, height);
    WICPixelFormatGUID pixels = GUID_WICPixelFormat32bppBGRA;
    if (SUCCEEDED(hr))
        hr = frame->SetPixelFormat(&pixels);
    if (SUCCEEDED(hr))
        hr = frame->WriteSource(bitmap, nullptr);
    if (SUCCEEDED(hr))
        hr = frame->Commit();
    if (SUCCEEDED(hr))
        hr = encoder->Commit();
    release(galleryCover);
    release(frame);
    release(encoder);
    release(stream);
    release(target);
    release(bitmap);
    release(factory);
    return SUCCEEDED(hr) ? 0 : 65;
}
