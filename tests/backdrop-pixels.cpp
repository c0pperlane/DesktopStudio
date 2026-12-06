// Opt-in visual regression. This draws and reads only a small synthetic pattern.
#define wWinMain StudioRuntimeEntry
#include "../runtime/main.cpp"
#undef wWinMain
#include <cstdio>

namespace {
constexpr int width = 146, height = 54;
constexpr wchar_t patternClass[] = L"DesktopStudio.Test.BackdropPattern";
using Frame = std::array<int, width * height>;

LRESULT CALLBACK patternProc(HWND window, UINT message, WPARAM wp, LPARAM lp)
{
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message != WM_PAINT) return DefWindowProcW(window, message, wp, lp);
    PAINTSTRUCT ps{};
    auto dc = BeginPaint(window, &ps);
    RECT bounds{};
    GetClientRect(window, &bounds);
    for (int y = 0; y < bounds.bottom; y += 4)
        for (int x = 0; x < bounds.right; x += 4) {
            const bool check = ((x / 4 + y / 4) % 2) != 0;
            const bool white = x < 16 ? check : x < 60 ? false : x > 112 ? true : check;
            RECT block{x, y, x + 4, y + 4};
            FillRect(dc, &block, static_cast<HBRUSH>(GetStockObject(white ? WHITE_BRUSH : BLACK_BRUSH)));
        }
    EndPaint(window, &ps);
    return 0;
}
void present()
{
    for (int i = 0; i < 9; ++i) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(18);
    }
    DwmFlush();
}
Frame readPattern(int x, int y)
{
    HDC screen = GetDC(nullptr), memory = CreateCompatibleDC(screen);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void *pixels = nullptr;
    auto bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    auto old = SelectObject(memory, bitmap);
    Frame frame{};
    if (pixels && BitBlt(memory, 0, 0, width, height, screen, x, y, SRCCOPY | CAPTUREBLT)) {
        GdiFlush();
        for (size_t i = 0; i < frame.size(); ++i) frame[i] = static_cast<DWORD *>(pixels)[i] & 255;
    }
    SelectObject(memory, old);
    DeleteObject(bitmap);
    DeleteDC(memory);
    ReleaseDC(nullptr, screen);
    return frame;
}
struct Contrast { int fine, broad; };
Contrast contrastOf(const Frame &pattern, const Frame &frame)
{
    int black = 0, white = 0, broad = 0;
    for (int y = 22; y < 32; ++y) {
        for (int x = 60; x < 84; ++x) {
            const int index = y * width + x;
            (pattern[index] > 128 ? white : black) += frame[index];
        }
        broad += frame[y * width + 120] - frame[y * width + 25];
    }
    return {(white - black) / 120, broad / 10};
}
bool checkFace(int x, int y, const Frame &pattern, const std::string &mode)
{
    const bool bar = mode != "pinned", shared = mode == "continuous";
    Frame frames[4];
    for (int sample = 0; sample < 4; ++sample) {
        current = Profile{};
        current.theme.radius = 26;
        const int opacity = sample < 2 ? 35 : 100;
        const bool blur = (sample % 2) != 0;
        if (bar) {
            current.topBarBackdrop = mode;
            current.topBarMaterial = {opacity, blur};
            // The appearance preset and the other bar both stay opaque.
            current.dockMaterial = {100, false};
        } else {
            current.theme.backgroundOpacity = opacity;
            current.theme.backdropBlur = blur;
            current.topBarMaterial = {100, false};
        }
        Tile t;
        t.w.id = "Desktop Studio blur test";
        t.w.type = "spacer";
        t.w.surface = bar ? "top" : "pinned";
        t.w.through = shared;
        t.dockBacking = shared;
        t.rect = {x, y, x + width, y + height};
        t.visible = true;
        tileWindow(t, true);
        if (!t.hwnd) return false;
        InvalidateRect(t.hwnd, nullptr, FALSE);
        UpdateWindow(t.hwnd);
        present();
        frames[sample] = readPattern(x, y);
    }
    int exterior = 0, opaque = 0;
    for (int yPos = 0; yPos < height; ++yPos)
        for (int xPos = 0; xPos < width; ++xPos) {
            const int index = yPos * width + xPos;
            opaque = std::max(opaque, std::abs(frames[3][index] - frames[2][index]));
            if (std::min(xPos, width - 1 - xPos) < 3 && std::min(yPos, height - 1 - yPos) < 3)
                exterior = std::max(exterior, std::abs(frames[1][index] - pattern[index]));
        }
    auto plain = contrastOf(pattern, frames[0]), frosted = contrastOf(pattern, frames[1]);
    printf("%s: exterior %d, opaque delta %d, fine contrast %d -> %d, broad %d -> %d\n",
           mode.c_str(), exterior, opaque, plain.fine, frosted.fine, plain.broad, frosted.broad);
    // A tint reduces both spatial frequencies equally. A brush drawn on top
    // of the surface also obscures its normal 35% tint over the broad bands.
    return exterior <= 2 && opaque <= 2 && plain.fine > 80 && frosted.fine + 15 < frosted.broad &&
           frosted.fine + 20 < plain.fine && frosted.broad > 25 && frosted.broad <= plain.broad + 3;
}
}
int main()
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 2;
    instance = GetModuleHandleW(nullptr);
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d)) ||
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown **)&dw))) return 2;
    for (auto entry : {std::make_pair(patternClass, patternProc), std::make_pair(TileClass, tileProc)}) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = entry.second;
        wc.hInstance = instance;
        wc.lpszClassName = entry.first;
        if (!RegisterClassW(&wc)) return 2;
    }
    monitors = displays();
    if (monitors.empty()) return 2;
    const int x = monitors.front().work.right - 260, y = monitors.front().work.bottom - 240;
    HWND window = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT,
        patternClass, L"", WS_POPUP, x - 16, y - 16, width + 32, height + 32, nullptr, nullptr, instance, nullptr);
    if (!window) return 2;
    SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    UpdateWindow(window);
    Frame pattern;
    bool ok = false;
    for (int attempt = 0; attempt < 4 && !ok; ++attempt) {
        present();
        pattern = readPattern(x, y);
        const auto baseline = contrastOf(pattern, pattern);
        ok = baseline.fine > 200 && baseline.broad > 200;
        if (!ok) SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE);
    }
    if (ok) {
        for (const char *mode : {"islands", "continuous", "pinned"}) ok &= checkFace(x, y, pattern, mode);
    } else puts("Pattern unavailable on the interactive desktop.");
    DestroyWindow(window);
    return ok ? 0 : 1;
}
