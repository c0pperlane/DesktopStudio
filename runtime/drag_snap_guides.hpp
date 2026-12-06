#pragma once

// Two narrow, non-activating windows keep the wallpaper and the desktop widget
// surfaces out of the repaint path while a guide moves.
namespace dragGuides
{
    constexpr wchar_t className[] = L"DesktopStudio.Runtime.SnapGuide.1";
    struct Line
    {
        HWND window = nullptr;
        RECT bounds{};
        COLORREF color = 0;
        bool visible = false;
    };
    Line vertical, horizontal;

    LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wp, LPARAM lp)
    {
        if (message == WM_NCHITTEST) return HTTRANSPARENT;
        if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
        if (message == WM_ERASEBKGND) return 1;
        if (message == WM_PAINT)
        {
            PAINTSTRUCT paint{};
            HDC dc = BeginPaint(window, &paint);
            SetDCBrushColor(dc, COLORREF(GetWindowLongPtrW(window, GWLP_USERDATA)));
            FillRect(dc, &paint.rcPaint, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            EndPaint(window, &paint);
            return 0;
        }
        return DefWindowProcW(window, message, wp, lp);
    }

    void hide(Line &line)
    {
        if (line.visible) ShowWindow(line.window, SW_HIDE);
        line.visible = false;
    }

    void place(Line &line, const RECT &bounds, COLORREF color)
    {
        if (!line.window)
        {
            WNDCLASSW cls{};
            cls.hInstance = instance;
            cls.lpfnWndProc = procedure;
            cls.lpszClassName = className;
            if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;
            line.window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE,
                className, L"", WS_POPUP, 0, 0, 0, 0, control, nullptr, instance, nullptr);
            if (!line.window) return;
        }
        if (line.visible && line.color == color && EqualRect(&line.bounds, &bounds)) return;
        if (!line.visible || line.color != color)
        {
            SetWindowLongPtrW(line.window, GWLP_USERDATA, LONG_PTR(color));
            SetLayeredWindowAttributes(line.window, 0, contrast ? 255 : 195, LWA_ALPHA);
            InvalidateRect(line.window, nullptr, FALSE);
        }
        line.bounds = bounds;
        line.color = color;
        line.visible = SetWindowPos(line.window, HWND_TOPMOST, bounds.left, bounds.top, widthOf(bounds),
            heightOf(bounds), SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOOWNERZORDER) != FALSE;
    }
}

void hideDragSnapGuides()
{
    dragGuides::hide(dragGuides::vertical);
    dragGuides::hide(dragGuides::horizontal);
}

void showDragSnapGuides(const RECT &area, int guideX, int guideY, UINT dpi)
{
    const auto accent = current.theme.accent;
    const COLORREF color = contrast ? GetSysColor(COLOR_HIGHLIGHT) : RGB(accent >> 16, accent >> 8, accent);
    const int stroke = std::max(1, scaled(1, dpi));
    const auto width = widthOf(area), height = heightOf(area);
    if (guideX >= 0 && width >= stroke && height > 0)
    {
        const auto x = std::clamp<LONG>(area.left + guideX - stroke / 2, area.left, area.right - stroke);
        dragGuides::place(dragGuides::vertical, {x, area.top, x + stroke, area.bottom}, color);
    }
    else dragGuides::hide(dragGuides::vertical);
    if (guideY >= 0 && height >= stroke && width > 0)
    {
        const auto y = std::clamp<LONG>(area.top + guideY - stroke / 2, area.top, area.bottom - stroke);
        dragGuides::place(dragGuides::horizontal, {area.left, y, area.right, y + stroke}, color);
    }
    else dragGuides::hide(dragGuides::horizontal);
}
