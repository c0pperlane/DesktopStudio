#pragma once

// Media writes a single 1 MiB-bounded image into its own session directory.
// An artwork identifier in the state file grants no access to other paths.
IWICBitmapSource *galleryCover = nullptr;
ID2D1BitmapBrush *albumArt(Tile &tile)
{
    const auto &m = helpers.mediaState;
    std::string key;
    if (galleryCover)
        key = "preview";
    else if (!m.get("artwork").str().empty())
        for (auto field : {"source", "title", "artist", "album", "artwork"})
            key += m.get(field).str() + '\x1f';
    if (key == tile.sleeveKey)
        return tile.sleeve;
    tile.sleeveKey = key;
    release(tile.sleeve);
    if (key.empty())
        return nullptr;

    std::string file;
    if (!galleryCover &&
        (!readBytes(join(helpers.mediaDir, L"artwork.bin"), file, 1024 * 1024) || file.empty()))
        return nullptr;
    IWICImagingFactory *factory = nullptr;
    IWICStream *stream = nullptr;
    IWICBitmapDecoder *decoder = nullptr;
    IWICBitmapFrameDecode *frame = nullptr;
    IWICBitmapClipper *clip = nullptr;
    IWICBitmapScaler *scaler = nullptr;
    IWICFormatConverter *converter = nullptr;
    ID2D1Bitmap *bitmap = nullptr;

    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  __uuidof(IWICImagingFactory), reinterpret_cast<void **>(&factory));
    IWICBitmapSource *src = galleryCover;
    if (!src)
    {
        if (SUCCEEDED(hr))
            hr = factory->CreateStream(&stream);
        if (SUCCEEDED(hr))
            hr = stream->InitializeFromMemory(reinterpret_cast<BYTE *>(file.data()), DWORD(file.size()));
        if (SUCCEEDED(hr))
            hr = factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder);
        if (SUCCEEDED(hr))
            hr = decoder->GetFrame(0, &frame);
        src = frame;
    }
    UINT width = 0, height = 0;
    if (SUCCEEDED(hr))
        hr = src->GetSize(&width, &height);
    if (!width || !height || width > 8192 || height > 8192 || uint64_t(width) * height > 16 * 1024 * 1024)
        hr = E_FAIL;
    if (SUCCEEDED(hr))
        hr = factory->CreateBitmapClipper(&clip);
    if (SUCCEEDED(hr))
    {
        auto side = std::min(width, height);
        WICRect box{int((width - side) / 2), int((height - side) / 2), int(side), int(side)};
        hr = clip->Initialize(src, &box);
    }
    if (SUCCEEDED(hr))
        hr = factory->CreateBitmapScaler(&scaler);
    if (SUCCEEDED(hr))
        hr = scaler->Initialize(clip, 160, 160, WICBitmapInterpolationModeFant);
    if (SUCCEEDED(hr))
        hr = factory->CreateFormatConverter(&converter);
    if (SUCCEEDED(hr))
        hr = converter->Initialize(scaler, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                   WICBitmapPaletteTypeCustom);
    if (SUCCEEDED(hr))
    {
        auto prop = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
        hr = tile.target->CreateBitmapFromWicBitmap(converter, &prop, &bitmap);
    }
    if (SUCCEEDED(hr))
        tile.target->CreateBitmapBrush(bitmap, &tile.sleeve);
    release(bitmap);
    release(converter);
    release(scaler);
    release(clip);
    release(frame);
    release(decoder);
    release(stream);
    release(factory);
    return tile.sleeve;
}
