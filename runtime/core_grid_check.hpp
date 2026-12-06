#pragma once

// Render the processor grid card through Card::draw and measure its ink by colour:
// the caption is drawn in pure red, the total in pure green and the cells blend to blue,
// so each part's bounding box is read back from the physical pixels at every scale.
namespace CoreGridChecks
{
struct Ink
{
    RECT grid{LONG_MAX, LONG_MAX, LONG_MIN, LONG_MIN}, label = grid, value = grid, reading = grid, caption = grid;
    static bool empty(const RECT &r) { return r.right < r.left; }
    static void add(RECT &r, int x, int y)
    {
        r.left = std::min(r.left, LONG(x)); r.top = std::min(r.top, LONG(y));
        r.right = std::max(r.right, LONG(x + 1)); r.bottom = std::max(r.bottom, LONG(y + 1));
    }
};

bool measure(IWICImagingFactory *factory, const std::wstring &dir, unsigned dpi, int widthDip, int heightDip,
             bool showLabel, Ink &ink, int &width, int &height, const char *type = "cores")
{
    width = scaled(widthDip, dpi); height = scaled(heightDip, dpi);
    Tile tile;
    tile.w.type = type;
    tile.w.surface = "desktop";
    tile.w.logical = true;
    tile.w.coreLabels = "none";
    tile.w.showLabel = showLabel;
    tile.w.finish = "soft";
    tile.w.hasTheme = true;
    tile.w.theme.radius = 22;
    tile.w.theme.bg = tile.w.theme.panel = tile.w.theme.border = 0x000000;
    tile.w.theme.muted = 0xff0000;
    tile.w.theme.accent = 0x00ff00;
    tile.w.theme.accent2 = 0x0000ff;
    tile.w.theme.text = tile.w.type == "cores" ? 0x000000 : 0xffffff;
    tile.rect = {0, 0, width, height};
    std::vector<DWORD> pixels;
    if (!EdgeChecks::raster(factory, tile, dpi, width, height, pixels)) return false;
    if (!dir.empty())
        EdgeChecks::writeSample(join(dir, L"caption-" + wide(tile.w.type) + L"-" + std::to_wstring(dpi) + (showLabel ? L"-label" : L"-nolabel") + L".bmp"),
                                pixels, width, height);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
        {
            DWORD c = pixels[size_t(y) * width + x];
            int red = (c >> 16) & 255, green = (c >> 8) & 255, blue = c & 255;
            if (blue > 24 && blue > red && blue > green) Ink::add(ink.grid, x, y);
            else if (red > 40 && green < 24 && blue < 24) Ink::add(ink.label, x, y);
            else if (green > 40 && red < 24 && blue < 24) Ink::add(ink.value, x, y);
            else if (red > 200 && green > 200 && blue > 200) Ink::add(ink.reading, x, y);
        }
    // Caption ink: muted pixels above the reading (the detail line below it shares that colour).
    for (int y = 0; y < std::min(height, int(ink.reading.top)); ++y)
        for (int x = 0; x < width; ++x)
        {
            DWORD c = pixels[size_t(y) * width + x];
            if (((c >> 16) & 255) > 40 && ((c >> 8) & 255) < 24 && (c & 255) < 24) Ink::add(ink.caption, x, y);
        }
    return true;
}

// Equal leading and trailing insets for the cells, a right-aligned total, and no caption row when hidden.
bool symmetricGrid(IWICImagingFactory *factory, const std::wstring &dir, Value &reason)
{
    const auto savedThreads = sensors.threads;
    const double savedCpu = sensors.cpu;
    const bool savedContrast = contrast;
    sensors.cpu = 1;
    contrast = false;
    sensors.threads.assign(16, 0);
    for (int i = 0; i < 16; ++i) sensors.threads[i] = 20 + (i * 37) % 75;
    bool ok = true;
    for (unsigned dpi : {96u, 120u, 144u, 192u})
        for (auto size : {std::pair<int, int>{203, 98}, {211, 143}, {304, 120}})
        {
            Ink shown, hidden;
            int width = 0, height = 0;
            const bool sample = dpi == 96 || dpi == 144;
            const std::wstring out = sample && size.first == 203 ? dir : L"";
            if (!measure(factory, out, dpi, size.first, size.second, true, shown, width, height) ||
                !measure(factory, out, dpi, size.first, size.second, false, hidden, width, height))
            {
                ok = false;
                continue;
            }
            const std::string key = std::to_string(dpi) + "_" + std::to_string(size.first) + "x" + std::to_string(size.second);
            const long left = shown.grid.left, right = width - shown.grid.right;
            const long hiddenLeft = hidden.grid.left, hiddenRight = width - hidden.grid.right;
            bool pass = !Ink::empty(shown.grid) && std::abs(left - right) <= 1 &&
                        !Ink::empty(hidden.grid) && std::abs(hiddenLeft - hiddenRight) <= 1;
            // The total ends at the cells' trailing edge; the caption starts at their leading edge.
            pass &= !Ink::empty(shown.value) && !Ink::empty(shown.label) &&
                    std::abs(shown.value.right - shown.grid.right) <= scaled(2, dpi) &&
                    std::abs(shown.label.left - shown.grid.left) <= scaled(2, dpi);
            // Hidden: no caption or total ink, and the cells take the reclaimed rows.
            pass &= Ink::empty(hidden.label) && Ink::empty(hidden.value) &&
                    hidden.grid.top < shown.grid.top - scaled(15, dpi) &&
                    std::abs((hidden.grid.top) - (height - hidden.grid.bottom)) <= 1;
            if (!pass)
            {
                reason[key + "_left"] = double(left); reason[key + "_right"] = double(right);
                reason[key + "_hiddenLeft"] = double(hiddenLeft); reason[key + "_hiddenRight"] = double(hiddenRight);
                reason[key + "_valueRight"] = double(shown.value.right); reason[key + "_gridRight"] = double(shown.grid.right);
                reason[key + "_hiddenTop"] = double(hidden.grid.top); reason[key + "_shownTop"] = double(shown.grid.top);
                reason[key + "_hiddenBottom"] = double(height - hidden.grid.bottom);
                reason[key + "_hiddenLabel"] = !Ink::empty(hidden.label); reason[key + "_hiddenValue"] = !Ink::empty(hidden.value);
            }
            ok &= pass;
        }
    // The same option on the CPU and Memory cards: no caption ink, and the reading moves up into its row.
    const double savedMem = sensors.mem, savedTotal = sensors.memTotal;
    sensors.mem = 9.7 * 1073741824; sensors.memTotal = 32. * 1073741824;
    for (const char *type : {"cpu", "memory"})
        for (unsigned dpi : {96u, 144u})
        {
            Ink shown, hidden;
            int width = 0, height = 0;
            bool pass = measure(factory, dir, dpi, 203, 120, true, shown, width, height, type) &&
                        measure(factory, dir, dpi, 203, 120, false, hidden, width, height, type) &&
                        !Ink::empty(shown.caption) && Ink::empty(hidden.caption) &&
                        !Ink::empty(shown.reading) && !Ink::empty(hidden.reading) &&
                        hidden.reading.top < shown.reading.top - scaled(12, dpi);
            if (!pass)
            {
                const auto key = std::string(type) + "_" + std::to_string(dpi);
                reason[key + "_shownCaption"] = !Ink::empty(shown.caption); reason[key + "_hiddenCaption"] = !Ink::empty(hidden.caption);
                reason[key + "_shownTop"] = double(shown.reading.top); reason[key + "_hiddenTop"] = double(hidden.reading.top);
            }
            ok &= pass;
        }
    sensors.mem = savedMem; sensors.memTotal = savedTotal;
    sensors.threads = savedThreads;
    sensors.cpu = savedCpu;
    contrast = savedContrast;
    return ok;
}
}

template <class Report> void checkCoreGridInsets(const std::wstring &dir, Report add)
{
    IWICImagingFactory *factory = nullptr;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IWICImagingFactory),
                     reinterpret_cast<void **>(&factory));
    Value reason;
    const bool ok = factory && CoreGridChecks::symmetricGrid(factory, dir, reason);
    if (!ok) writeAtomic(join(dir, L"failure-core-grid.json"), json::dump(reason));
    add("coreGridSymmetricInsetsAndHiddenLabel", ok);
    release(factory);
}
