#pragma once

// Compare the production waveform against the same card with no foreground, including
// the alpha channel. Pixel centers more than one AA pixel outside the inner contour
// belong entirely to the border or the desktop.
bool cardForegroundContained(IWICImagingFactory *factory, const char *surface, const char *finish,
                             int dpi, int radius, BYTE level)
{
    const int width = scaled(151, dpi), height = scaled(45, dpi);
    Tile empty, sample;
    empty.w.type = "spacer";
    empty.w.surface = surface;
    empty.w.finish = finish;
    empty.w.hasTheme = true;
    empty.w.theme.radius = radius;
    empty.w.theme.panel = empty.w.theme.bg = 0x121212;
    empty.w.theme.accent = empty.w.theme.accent2 = 0xff55ee;
    sample.w = empty.w;
    sample.w.type = "visualizer";
    sample.w.style = "waveform";
    std::vector<DWORD> reference, drawn;
    wave.fill(level);
    if (!EdgeChecks::raster(factory, empty, dpi, width, height, reference) ||
        !EdgeChecks::raster(factory, sample, dpi, width, height, drawn)) return false;

    const float border = std::round((empty.w.finish == "outline" ? 2.f : 1.5f) * dpi / 96.f);
    const float outerRadius = std::min(radius * dpi / 96.f, height / 2.f);
    const float innerRadius = std::max(0.f, outerRadius - border);
    int interiorPaint = 0;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
        {
            const auto index = size_t(y) * width + x;
            if (reference[index] == drawn[index]) continue;
            const float px = x + .5f, py = y + .5f;
            const float dx = std::max(border + innerRadius - std::min(px, width - px), 0.f);
            const float dy = std::max(border + innerRadius - std::min(py, height - py), 0.f);
            if (std::hypot(dx, dy) > innerRadius + .85f) return false;
            if (px > width / 4.f && px < width * .75f) ++interiorPaint;
        }
    return interiorPaint > width / 4;
}

// At a large radius, cropping alone chops the heading and outside grid cells.
// Measure the left edge of a live core grid halfway down the card, away from text.
bool coreGridCornerInset(IWICImagingFactory *factory, int dpi, int radius)
{
    const int width = scaled(154, dpi), height = scaled(116, dpi);
    Tile empty, sample;
    empty.w.type = "spacer";
    empty.w.surface = "desktop";
    empty.w.finish = "soft";
    empty.w.hasTheme = true;
    empty.w.theme.radius = radius;
    sample.w = empty.w;
    sample.w.type = "cores";
    std::vector<DWORD> reference, drawn;
    if (!EdgeChecks::raster(factory, empty, dpi, width, height, reference) ||
        !EdgeChecks::raster(factory, sample, dpi, width, height, drawn)) return false;

    int first = width;
    for (int y = height / 2; y < height * 3 / 4; ++y)
        for (int x = 0; x < first; ++x)
            if (drawn[size_t(y) * width + x] != reference[size_t(y) * width + x]) first = x;
    const float border = std::round(1.5f * dpi / 96);
    const float safeInset = border + (radius * dpi / 96.f - border) * (1.f - 1.f / std::sqrt(2.f));
    return std::abs(first - std::max(width * .06f, safeInset)) <= 1.f;
}

template <class Report> void checkCardCornerCoverage(Report add)
{
    IWICImagingFactory *factory = nullptr;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                     __uuidof(IWICImagingFactory), reinterpret_cast<void **>(&factory));
    const auto previousWave = wave;
    const auto previousCores = sensors.cores;
    sensors.cores.assign(16, 74.);
    const bool previousContrast = contrast;
    contrast = false;
    for (int dpi : {96, 120, 144, 192})
    {
        add(("widgetRoundedCoreGridInset_" + std::to_string(dpi)).c_str(),
            coreGridCornerInset(factory, dpi, 22) && coreGridCornerInset(factory, dpi, 50));
        for (const char *surface : {"desktop", "pinned"})
        {
            bool ok = true;
            for (const char *finish : {"soft", "outline"})
                for (int radius : {0, 32})
                    for (BYTE level : {BYTE(0), BYTE(255)})
                        ok &= cardForegroundContained(factory, surface, finish, dpi, radius, level);
            add((std::string("widgetInnerCorner_") + surface + "_" + std::to_string(dpi)).c_str(), ok);
        }
    }
    contrast = previousContrast;
    wave = previousWave;
    sensors.cores = previousCores;
    release(factory);
}
