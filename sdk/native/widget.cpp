#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cstring>
extern "C" __declspec(dllexport) const char* __cdecl studio_render(const char* input) {
    static char json[256];
    static bool showUsed = false;
    if (std::strstr(input, "\"action\":\"click\"")) showUsed = !showUsed;
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof(m);
    if (!GlobalMemoryStatusEx(&m)) return R"({"label":"Available memory","text":"Unavailable"})";
    const double gib = 1024.0 * 1024 * 1024;
    std::snprintf(json, sizeof json,
        R"({"label":"%s memory","text":"%.1f GiB %s","value":%.2f,"max":%.2f})",
        showUsed ? "Used" : "Available", (showUsed ? m.ullTotalPhys - m.ullAvailPhys : m.ullAvailPhys) / gib,
        showUsed ? "used" : "free", (showUsed ? m.ullTotalPhys - m.ullAvailPhys : m.ullAvailPhys) / gib, m.ullTotalPhys / gib);
    return json;
}
