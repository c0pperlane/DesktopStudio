#pragma once

// Native popup menus follow the look they open from: dark on a dark bar or widget, light on a light
// one, and the system colours in high contrast. Win32 has no documented switch for dark menus;
// uxtheme's SetPreferredAppMode (ordinal 135) and FlushMenuThemes (ordinal 136) are what Explorer
// itself uses since Windows 10 1903. When they are missing the menus simply stay classic.
namespace MenuTheme
{
enum Mode { Default = 0, AllowDark = 1, ForceDark = 2, ForceLight = 3 };
inline HMODULE uxtheme()
{
    static HMODULE module = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return module;
}
inline bool available()
{
    return uxtheme() && GetProcAddress(uxtheme(), MAKEINTRESOURCEA(135));
}
// Remembers the last mode so repeated menus do not flush the theme cache every time.
inline int &lastMode()
{
    static int mode = -1;
    return mode;
}
inline bool apply(Mode mode)
{
    using SetMode = int(WINAPI *)(int);
    using Flush = void(WINAPI *)();
    if (!uxtheme()) return false;
    static auto set = reinterpret_cast<SetMode>(GetProcAddress(uxtheme(), MAKEINTRESOURCEA(135)));
    static auto flush = reinterpret_cast<Flush>(GetProcAddress(uxtheme(), MAKEINTRESOURCEA(136)));
    if (!set) return false;
    if (lastMode() == int(mode)) return true;
    set(int(mode));
    if (flush) flush();
    lastMode() = int(mode);
    return true;
}
inline void allowWindow(HWND window, bool dark)
{
    using Allow = BOOL(WINAPI *)(HWND, BOOL);
    if (!uxtheme() || !window) return;
    static auto allow = reinterpret_cast<Allow>(GetProcAddress(uxtheme(), MAKEINTRESOURCEA(133)));
    if (allow) allow(window, dark);
}
// Perceived lightness of a 0xRRGGBB colour (Rec. 709 luma, 0..1).
inline float luma(unsigned rgb)
{
    return (.2126f * ((rgb >> 16) & 255) + .7152f * ((rgb >> 8) & 255) + .0722f * (rgb & 255)) / 255.f;
}
inline bool darkSurface(unsigned background) { return luma(background) < .5f; }
// Windows' own app setting, for menus that do not open from a themed surface.
inline bool appsUseDark()
{
    DWORD light = 1, size = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
    return light == 0;
}
inline Mode modeFor(bool dark, bool highContrast)
{
    return highContrast ? Default : dark ? ForceDark : ForceLight;
}
// TrackPopupMenuEx with the menu themed for a surface whose background is `background`.
inline int track(HMENU menu, UINT flags, POINT at, HWND owner, bool dark, bool highContrast,
                 const TPMPARAMS *exclude = nullptr)
{
    apply(modeFor(dark, highContrast));
    allowWindow(owner, dark && !highContrast);
    return int(TrackPopupMenuEx(menu, flags, at.x, at.y, owner, const_cast<TPMPARAMS *>(exclude)));
}
}
