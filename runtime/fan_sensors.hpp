#pragma once
// Fans widget: fan speeds from user-mode sources only. Windows has no universal fan API and most
// boards expose fans only through the Super I/O chip or the embedded controller, which needs a
// kernel driver; Desktop Studio never installs, bundles or loads one. Instead each source below is
// probed, and whichever answer is used:
//   1. WMI Win32_Fan (CIM_Fan). Almost always present without a speed; DesiredSpeed when filled.
//   2. Laptop vendor WMI (getters only, never a method that sets a fan mode or speed):
//      Lenovo LENOVO_GAMEZONE_DATA / LENOVO_FAN_METHOD / LENOVO_OTHER_METHOD, ASUS AsusAtkWmi_WMNB DSTS.
//   3. Graphics drivers loaded only when installed: NVIDIA NVML, AMD ADL (Overdrive N and 8).
//   4. Monitors the user already runs: LibreHardwareMonitor / OpenHardwareMonitor WMI and HWiNFO
//      shared memory, which cover desktop motherboards through those tools' own drivers.
// Sampling runs on a background thread (Monitor) with one WMI connection kept open per namespace,
// and each source backs off on its own when it fails or finds nothing.
#include "platform.hpp"
#include <oleauto.h>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <string>

namespace fans
{
struct Fan
{
    std::string id;     // stable across runs: saved in the profile's "fansShown"
    std::string source; // lenovo, asus, wmi, nvml, adl, lhm, ohm, hwinfo
    std::string role;   // cpu, gpu, system, pump
    std::wstring label; // shown: CPU, GPU, System 1, Pump, Fan 2
    std::wstring name;  // the source's own name for it
    double rpm = NAN, percent = NAN;
    bool operator==(const Fan &o) const
    {
        auto same = [](double a, double b) { return (std::isnan(a) && std::isnan(b)) || a == b; };
        return id == o.id && label == o.label && same(rpm, o.rpm) && same(percent, o.percent);
    }
};
struct Provider
{
    std::string name;
    // ok: fans read; none: works but has no fans; absent: not installed or not this vendor;
    // denied: present but limited to administrators; error: failed (retried with back-off).
    std::string state = "absent";
    std::wstring detail;
    int fans = 0;
};
struct Snapshot
{
    std::vector<Fan> fans;
    std::vector<Provider> providers;
    bool laptop = false, ready = false;
    std::wstring manufacturer, model;
    uint64_t sequence = 0;
};

inline const wchar_t *monitorHint() { return L"Run LibreHardwareMonitor or HWiNFO for motherboard fans"; }

// ---- Animation -------------------------------------------------------------------------------
// Visual turns per second for a real speed. 0 RPM stands still; about 1000 RPM turns slowly; the
// curve flattens towards MaxTurns so 5000+ RPM is fast without the five blades aliasing at 30 fps
// (2 turns/s is 24 degrees per frame, under half the 72 degrees between blades).
constexpr double MaxTurns = 2.0;
inline double turnsPerSecond(double rpm)
{
    if (!(rpm > 0) || !std::isfinite(rpm)) return 0;
    return MaxTurns * (1 - std::exp(-rpm / 3000));
}
// Above ~3500 RPM the blades gain a motion blur, full at 6000 RPM, instead of spinning faster.
inline double blurAmount(double rpm)
{
    if (!std::isfinite(rpm)) return 0;
    return std::clamp((rpm - 3500) / 2500, 0., 1.);
}
// A fan known only by its duty cycle spins as if 100% were 4500 RPM.
inline double motionRpm(const Fan &f)
{
    if (std::isfinite(f.rpm)) return std::max(0., f.rpm);
    if (std::isfinite(f.percent)) return std::clamp(f.percent, 0., 100.) * 45;
    return 0;
}
// Advances a rotation phase (in turns, 0..1) by real elapsed time. A long gap (hidden, paused)
// moves at most a quarter second so the fan resumes smoothly instead of jumping.
inline double advancePhase(double phase, double rpm, double seconds)
{
    if (!(seconds > 0)) return phase;
    phase += turnsPerSecond(rpm) * std::min(seconds, .25);
    return phase - std::floor(phase);
}

// ---- Text --------------------------------------------------------------------------------------
inline std::wstring groupDigits(long long value, const std::wstring &separator)
{
    bool negative = value < 0;
    auto digits = std::to_wstring(negative ? -value : value);
    for (int at = int(digits.size()) - 3; at > 0; at -= 3) digits.insert(size_t(at), separator);
    return negative ? L"-" + digits : digits;
}
inline std::wstring thousandsSeparator()
{
    wchar_t text[8]{};
    if (GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_STHOUSAND, text, 8) > 0) return text;
    return L",";
}
inline std::wstring rpmNumber(double rpm, const std::wstring &separator)
{
    return groupDigits((long long)std::llround(std::max(0., rpm)), separator);
}
// "1,850 RPM", "1,850" (no unit), "45%" for a fan known only by its duty cycle, or an em dash.
inline std::wstring valueText(const Fan &f, bool unit, const std::wstring &separator)
{
    if (std::isfinite(f.rpm)) return rpmNumber(f.rpm, separator) + (unit ? L" RPM" : L"");
    if (std::isfinite(f.percent)) return std::to_wstring(int(std::lround(std::clamp(f.percent, 0., 100.)))) + L"%";
    return L"—";
}
// "1,850 RPM" for one fan, "1,850 · 2,100" for several.
inline std::wstring compactText(const std::vector<Fan> &shown, const std::wstring &separator)
{
    if (shown.size() == 1) return valueText(shown[0], true, separator);
    std::wstring out;
    for (const auto &f : shown) out += (out.empty() ? L"" : L" · ") + valueText(f, false, separator);
    return out;
}
// Screen readers: "Fans, CPU 1,850 RPM, GPU 0 RPM (stopped)".
inline std::wstring spokenName(const std::vector<Fan> &shown, const std::wstring &separator)
{
    std::wstring out = L"Fans";
    for (const auto &f : shown)
    {
        out += L", " + f.label + L" ";
        if (std::isfinite(f.rpm))
            out += rpmNumber(f.rpm, separator) + L" RPM" + (f.rpm < 1 ? L" (stopped)" : L"");
        else if (std::isfinite(f.percent))
            out += std::to_wstring(int(std::lround(f.percent))) + L" percent" + (f.percent < 1 ? L" (stopped)" : L"");
        else out += L"no reading";
    }
    return out;
}

// ---- Classification, labels and default selection ---------------------------------------------
inline std::wstring lower(std::wstring s)
{
    for (auto &c : s) c = wchar_t(towlower(c));
    return s;
}
inline bool contains(const std::wstring &text, const wchar_t *part) { return lower(text).find(part) != std::wstring::npos; }
inline std::string roleFor(const std::wstring &name, bool gpuParent)
{
    if (gpuParent || contains(name, L"gpu") || contains(name, L"vga") || contains(name, L"graphics")) return "gpu";
    if (contains(name, L"pump") || contains(name, L"aio")) return "pump";
    if (contains(name, L"cpu") || contains(name, L"processor")) return "cpu";
    return "system";
}
// CPU, CPU 2, GPU, GPU 2, Pump, System 1, System 2 ... in the order the sources report them.
inline void assignLabels(std::vector<Fan> &list)
{
    std::map<std::string, int> total, seen;
    for (const auto &f : list) total[f.role]++;
    for (auto &f : list)
    {
        int n = ++seen[f.role];
        if (f.role == "cpu") f.label = n == 1 ? L"CPU" : L"CPU " + std::to_wstring(n);
        else if (f.role == "gpu") f.label = n == 1 ? L"GPU" : L"GPU " + std::to_wstring(n);
        else if (f.role == "pump") f.label = n == 1 && total["pump"] == 1 ? L"Pump" : L"Pump " + std::to_wstring(n);
        else f.label = L"System " + std::to_wstring(n);
    }
}
// SMBIOS chassis types: portable, laptop, notebook, hand held, sub notebook, docking station,
// convertible, detachable, tablet and similar.
inline bool portableChassis(int type)
{
    for (int t : {8, 9, 10, 11, 12, 14, 18, 21, 30, 31, 32})
        if (type == t) return true;
    return false;
}
inline bool desktopChassis(int type)
{
    for (int t : {3, 4, 5, 6, 7, 13, 15, 16, 17, 23, 24, 34, 35, 36})
        if (type == t) return true;
    return false;
}
// A laptop by its chassis; when the chassis says neither, by having a battery.
inline bool isLaptop(const std::vector<int> &chassis, bool battery)
{
    for (int t : chassis)
        if (portableChassis(t)) return true;
    for (int t : chassis)
        if (desktopChassis(t)) return false;
    return battery;
}
// Defaults when the profile has no "fansShown": a laptop shows all of its fans (two or three);
// a desktop shows the CPU fan (else the first fan) and the first GPU fan.
inline std::vector<std::string> defaultSelection(const std::vector<Fan> &list, bool laptop)
{
    std::vector<std::string> out;
    if (list.empty()) return out;
    if (laptop)
    {
        for (const auto &f : list)
            if (out.size() < 4) out.push_back(f.id);
        return out;
    }
    const Fan *cpu = nullptr, *gpu = nullptr, *first = nullptr;
    for (const auto &f : list)
    {
        if (!cpu && f.role == "cpu") cpu = &f;
        if (!gpu && f.role == "gpu") gpu = &f;
        if (!first && f.role != "gpu") first = &f;
    }
    if (!cpu) cpu = first;
    if (cpu) out.push_back(cpu->id);
    if (gpu) out.push_back(gpu->id);
    return out;
}
// The fans a widget shows, in the detected order. An explicit selection may name fans that are
// absent right now (another PC, a monitor app closed); those are skipped.
inline std::vector<Fan> shownFans(const std::vector<Fan> &list, const std::vector<std::string> &chosen, bool explicitChoice,
                                  bool laptop)
{
    const auto ids = explicitChoice ? chosen : defaultSelection(list, laptop);
    std::vector<Fan> out;
    for (const auto &f : list)
        if (std::find(ids.begin(), ids.end(), f.id) != ids.end()) out.push_back(f);
    return out;
}

// ---- Monitor applications (parsers kept pure for the self-test) --------------------------------
// One LibreHardwareMonitor / OpenHardwareMonitor sensor row (its WMI "Sensor" class).
struct MonitorRow
{
    std::wstring identifier, name, type, parent;
    double value = NAN;
    int index = 0;
};
// Fan rows become fans; a "Control" row with the same parent and name gives its duty cycle.
inline std::vector<Fan> fansFromMonitorRows(const std::vector<MonitorRow> &rows, const std::string &source)
{
    std::vector<Fan> out;
    for (const auto &row : rows)
    {
        if (row.type != L"Fan") continue;
        Fan f;
        f.source = source;
        f.id = source + ":" + utf8(row.identifier);
        f.name = row.name;
        f.role = roleFor(row.name, lower(row.parent).rfind(L"/gpu", 0) == 0);
        if (std::isfinite(row.value) && row.value >= 0 && row.value < 50000) f.rpm = row.value;
        for (const auto &control : rows)
            if (control.type == L"Control" && control.parent == row.parent && control.name == row.name &&
                std::isfinite(control.value))
                f.percent = std::clamp(control.value, 0., 100.);
        out.push_back(f);
    }
    return out;
}
// HWiNFO's shared memory ("Global\HWiNFO_SENS_SM2", Sensors-only shared memory enabled in its settings).
namespace hwinfo
{
#pragma pack(push, 1)
struct Header
{
    DWORD signature, version, revision;
    long long pollTime;
    DWORD sensorOffset, sensorSize, sensorCount;
    DWORD readingOffset, readingSize, readingCount;
};
struct Sensor
{
    DWORD id, instance;
    char nameOriginal[128], nameUser[128];
};
struct Reading
{
    DWORD type, sensorIndex, id;
    char labelOriginal[128], labelUser[128], unit[16];
    double value, minimum, maximum, average;
};
#pragma pack(pop)
constexpr DWORD Signature = 0x53695748; // "HWiS"
constexpr DWORD FanReading = 3;
inline std::wstring text(const char *s, size_t limit)
{
    size_t n = 0;
    while (n < limit && s[n]) n++;
    // HWiNFO's original labels are in the ANSI code page; its UTF-8 copies follow in newer layouts.
    std::wstring out(n, L'\0');
    int made = n ? MultiByteToWideChar(CP_ACP, 0, s, int(n), out.data(), int(n)) : 0;
    out.resize(size_t(std::max(0, made)));
    return out;
}
inline std::vector<Fan> parse(const unsigned char *data, size_t size, std::wstring *problem = nullptr)
{
    std::vector<Fan> out;
    auto fail = [&](const wchar_t *why) { if (problem) *problem = why; return std::vector<Fan>{}; };
    if (!data || size < sizeof(Header)) return fail(L"No sensor data");
    Header h;
    memcpy(&h, data, sizeof h);
    if (h.signature != Signature) return fail(h.signature == 0x44414544 ? L"HWiNFO stopped sharing" : L"Unknown layout");
    auto fits = [&](DWORD offset, DWORD element, DWORD count, size_t needed) {
        return element >= needed && count < 65536 && uint64_t(offset) + uint64_t(element) * count <= size;
    };
    if (!fits(h.sensorOffset, h.sensorSize, h.sensorCount, sizeof(Sensor)) ||
        !fits(h.readingOffset, h.readingSize, h.readingCount, sizeof(Reading)))
        return fail(L"Unknown layout");
    for (DWORD i = 0; i < h.readingCount; i++)
    {
        Reading r;
        memcpy(&r, data + h.readingOffset + size_t(i) * h.readingSize, sizeof r);
        if (r.type != FanReading) continue;
        Sensor s{};
        bool known = r.sensorIndex < h.sensorCount;
        if (known) memcpy(&s, data + h.sensorOffset + size_t(r.sensorIndex) * h.sensorSize, sizeof s);
        Fan f;
        f.source = "hwinfo";
        char id[64];
        snprintf(id, sizeof id, "hwinfo:%08lx:%lu:%08lx", (unsigned long)s.id, (unsigned long)s.instance, (unsigned long)r.id);
        f.id = id;
        f.name = text(r.labelUser, 128);
        if (f.name.empty()) f.name = text(r.labelOriginal, 128);
        const auto sensorName = known ? text(s.nameOriginal, 128) : std::wstring();
        f.role = roleFor(f.name, contains(sensorName, L"gpu"));
        if (std::isfinite(r.value) && r.value >= 0 && r.value < 50000) f.rpm = r.value;
        out.push_back(f);
    }
    if (out.empty() && problem) *problem = L"No fan readings shared";
    return out;
}
} // namespace hwinfo

// Joins every source's fans. Vendor and driver readings come first; one monitor application's
// list follows (LibreHardwareMonitor, else OpenHardwareMonitor, else HWiNFO). A monitor's GPU fans
// are dropped when a graphics driver already reports as many, so a GPU is not listed twice.
inline std::vector<Fan> merge(const std::vector<std::vector<Fan>> &direct, const std::vector<std::vector<Fan>> &monitors)
{
    std::vector<Fan> out;
    int gpus = 0;
    for (const auto &list : direct)
        for (const auto &f : list)
        {
            out.push_back(f);
            gpus += f.role == "gpu";
        }
    for (const auto &list : monitors)
    {
        if (list.empty()) continue;
        int skip = gpus;
        for (const auto &f : list)
        {
            if (f.role == "gpu" && skip > 0) { skip--; continue; }
            out.push_back(f);
        }
        break;
    }
    assignLabels(out);
    return out;
}

// ---- WMI (declared here: the toolchain ships without wbemcli.h) --------------------------------
namespace wmi
{
struct ClassObject : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetQualifierSet(void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE Get(LPCWSTR name, LONG flags, VARIANT *value, LONG *type, LONG *flavor) = 0;
    virtual HRESULT STDMETHODCALLTYPE Put(LPCWSTR name, LONG flags, VARIANT *value, LONG type) = 0;
    virtual HRESULT STDMETHODCALLTYPE Delete(LPCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetNames(LPCWSTR, LONG, VARIANT *, SAFEARRAY **) = 0;
    virtual HRESULT STDMETHODCALLTYPE BeginEnumeration(LONG) = 0;
    virtual HRESULT STDMETHODCALLTYPE Next(LONG, BSTR *, VARIANT *, LONG *, LONG *) = 0;
    virtual HRESULT STDMETHODCALLTYPE EndEnumeration() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyQualifierSet(LPCWSTR, void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE Clone(ClassObject **) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetObjectText(LONG, BSTR *) = 0;
    virtual HRESULT STDMETHODCALLTYPE SpawnDerivedClass(LONG, ClassObject **) = 0;
    virtual HRESULT STDMETHODCALLTYPE SpawnInstance(LONG flags, ClassObject **instance) = 0;
    virtual HRESULT STDMETHODCALLTYPE CompareTo(LONG, ClassObject *) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyOrigin(LPCWSTR, BSTR *) = 0;
    virtual HRESULT STDMETHODCALLTYPE InheritsFrom(LPCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMethod(LPCWSTR name, LONG flags, ClassObject **in, ClassObject **out) = 0;
};
struct Enumerator : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Reset() = 0;
    virtual HRESULT STDMETHODCALLTYPE Next(LONG timeout, ULONG count, ClassObject **objects, ULONG *returned) = 0;
};
struct Services : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE OpenNamespace(BSTR, LONG, void *, void **, void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE CancelAsyncCall(void *) = 0;
    virtual HRESULT STDMETHODCALLTYPE QueryObjectSink(LONG, void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetObject(BSTR path, LONG flags, void *context, ClassObject **object, void **result) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetObjectAsync(BSTR, LONG, void *, void *) = 0;
    virtual HRESULT STDMETHODCALLTYPE PutClass(void *, LONG, void *, void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE PutClassAsync(void *, LONG, void *, void *) = 0;
    virtual HRESULT STDMETHODCALLTYPE DeleteClass(BSTR, LONG, void *, void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE DeleteClassAsync(BSTR, LONG, void *, void *) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateClassEnum(BSTR, LONG, void *, void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateClassEnumAsync(BSTR, LONG, void *, void *) = 0;
    virtual HRESULT STDMETHODCALLTYPE PutInstance(void *, LONG, void *, void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE PutInstanceAsync(void *, LONG, void *, void *) = 0;
    virtual HRESULT STDMETHODCALLTYPE DeleteInstance(BSTR, LONG, void *, void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE DeleteInstanceAsync(BSTR, LONG, void *, void *) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateInstanceEnum(BSTR, LONG, void *, Enumerator **) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateInstanceEnumAsync(BSTR, LONG, void *, void *) = 0;
    virtual HRESULT STDMETHODCALLTYPE ExecQuery(BSTR language, BSTR query, LONG flags, void *context, Enumerator **out) = 0;
    virtual HRESULT STDMETHODCALLTYPE ExecQueryAsync(BSTR, BSTR, LONG, void *, void *) = 0;
    virtual HRESULT STDMETHODCALLTYPE ExecNotificationQuery(BSTR, BSTR, LONG, void *, void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE ExecNotificationQueryAsync(BSTR, BSTR, LONG, void *, void *) = 0;
    virtual HRESULT STDMETHODCALLTYPE ExecMethod(BSTR path, BSTR method, LONG flags, void *context, ClassObject *in,
                                                 ClassObject **out, void **result) = 0;
};
struct Locator : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE ConnectServer(BSTR ns, BSTR user, BSTR password, BSTR locale, LONG flags, BSTR authority,
                                                    void *context, Services **out) = 0;
};
constexpr CLSID LocatorClass = {0x4590f811, 0x1d3a, 0x11d0, {0x89, 0x1f, 0x00, 0xaa, 0x00, 0x4b, 0x2e, 0x24}};
constexpr IID LocatorId = {0xdc12a687, 0x737f, 0x11cf, {0x88, 0x4d, 0x00, 0xaa, 0x00, 0x4b, 0x2e, 0x24}};
constexpr LONG ForwardOnly = 0x20, ReturnImmediately = 0x10;
constexpr HRESULT AccessDenied = HRESULT(0x80041003), InvalidNamespace = HRESULT(0x8004100E),
                  InvalidClass = HRESULT(0x80041010), NotFound = HRESULT(0x80041002), NotSupported = HRESULT(0x8004100C),
                  Timeout = HRESULT(0x00040004);
inline bool denied(HRESULT hr) { return hr == AccessDenied || hr == E_ACCESSDENIED; }
inline bool missing(HRESULT hr) { return hr == InvalidNamespace || hr == InvalidClass || hr == NotFound || hr == NotSupported; }

struct Bstr
{
    BSTR s;
    explicit Bstr(const wchar_t *text) : s(SysAllocString(text)) {}
    ~Bstr() { SysFreeString(s); }
    operator BSTR() const { return s; }
};
inline double number(const VARIANT &v)
{
    switch (v.vt)
    {
    case VT_I1: return v.cVal;
    case VT_UI1: return v.bVal;
    case VT_I2: return v.iVal;
    case VT_UI2: return v.uiVal;
    case VT_I4: case VT_INT: return v.lVal;
    case VT_UI4: case VT_UINT: return v.ulVal;
    case VT_I8: return double(v.llVal);
    case VT_UI8: return double(v.ullVal);
    case VT_R4: return v.fltVal;
    case VT_R8: return v.dblVal;
    case VT_BOOL: return v.boolVal ? 1 : 0;
    case VT_BSTR: // WMI carries uint64 and sint64 as strings
        if (v.bstrVal && *v.bstrVal)
        {
            wchar_t *end = nullptr;
            double n = wcstod(v.bstrVal, &end);
            if (end && !*end) return n;
        }
        return NAN;
    default: return NAN;
    }
}
inline double number(ClassObject *o, const wchar_t *name)
{
    VARIANT v;
    VariantInit(&v);
    double n = o && SUCCEEDED(o->Get(name, 0, &v, nullptr, nullptr)) ? number(v) : NAN;
    VariantClear(&v);
    return n;
}
inline std::wstring text(ClassObject *o, const wchar_t *name)
{
    VARIANT v;
    VariantInit(&v);
    std::wstring s;
    if (o && SUCCEEDED(o->Get(name, 0, &v, nullptr, nullptr)) && v.vt == VT_BSTR && v.bstrVal) s = v.bstrVal;
    VariantClear(&v);
    return s;
}
inline std::vector<int> integers(ClassObject *o, const wchar_t *name)
{
    std::vector<int> out;
    VARIANT v;
    VariantInit(&v);
    if (o && SUCCEEDED(o->Get(name, 0, &v, nullptr, nullptr)) && (v.vt & VT_ARRAY) && v.parray)
    {
        LONG low = 0, high = -1;
        SafeArrayGetLBound(v.parray, 1, &low);
        SafeArrayGetUBound(v.parray, 1, &high);
        for (LONG i = low; i <= high && out.size() < 64; i++)
        {
            VARIANT item;
            VariantInit(&item);
            item.vt = VARTYPE(v.vt & ~VT_ARRAY);
            if (item.vt == VT_I4 || item.vt == VT_UI2 || item.vt == VT_I2 || item.vt == VT_UI1 || item.vt == VT_UI4)
            {
                if (SUCCEEDED(SafeArrayGetElement(v.parray, &i, &item.lVal))) out.push_back(int(number(item)));
            }
        }
    }
    VariantClear(&v);
    return out;
}
// Names of a class's properties (for data classes whose column names vary between firmware).
inline std::vector<std::wstring> names(ClassObject *o)
{
    std::vector<std::wstring> out;
    SAFEARRAY *list = nullptr;
    if (!o || FAILED(o->GetNames(nullptr, 0x40 /* WBEM_FLAG_NONSYSTEM_ONLY */, nullptr, &list)) || !list) return out;
    LONG low = 0, high = -1;
    SafeArrayGetLBound(list, 1, &low);
    SafeArrayGetUBound(list, 1, &high);
    for (LONG i = low; i <= high; i++)
    {
        BSTR s = nullptr;
        if (SUCCEEDED(SafeArrayGetElement(list, &i, &s)) && s) { out.push_back(s); SysFreeString(s); }
    }
    SafeArrayDestroy(list);
    return out;
}

// One locator and one connection per namespace, kept open while the monitor runs.
class Session
{
    Locator *locator = nullptr;
    std::map<std::wstring, Services *> open;
    std::map<std::wstring, HRESULT> refused;

  public:
    ~Session() { close(); }
    void close()
    {
        for (auto &[name, s] : open) s->Release();
        open.clear();
        refused.clear();
        release(locator);
    }
    // Forget one namespace (a monitor app that exited) so the next call reconnects.
    void drop(const std::wstring &ns)
    {
        auto it = open.find(ns);
        if (it != open.end()) { it->second->Release(); open.erase(it); }
        refused.erase(ns);
    }
    static void blanket(IUnknown *proxy)
    {
        if (proxy)
            CoSetProxyBlanket(proxy, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL,
                              RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
    }
    Services *connect(const std::wstring &ns, HRESULT *hr = nullptr)
    {
        auto it = open.find(ns);
        if (it != open.end()) { if (hr) *hr = S_OK; return it->second; }
        HRESULT result = E_FAIL;
        if (!locator)
            result = CoCreateInstance(LocatorClass, nullptr, CLSCTX_INPROC_SERVER, LocatorId, (void **)&locator);
        Services *s = nullptr;
        if (locator)
        {
            Bstr path(ns.c_str());
            // 0x80 = WBEM_FLAG_CONNECT_USE_MAX_WAIT: fail within two minutes at most instead of hanging.
            result = locator->ConnectServer(path, nullptr, nullptr, nullptr, 0x80, nullptr, nullptr, &s);
        }
        if (hr) *hr = result;
        if (FAILED(result) || !s) { refused[ns] = result; return nullptr; }
        blanket(s);
        open[ns] = s;
        return s;
    }
    // Runs a WQL query; each object is passed to visit. Returns the first failure, if any.
    HRESULT query(const std::wstring &ns, const std::wstring &wql, const std::function<void(ClassObject *)> &visit)
    {
        HRESULT hr;
        auto *s = connect(ns, &hr);
        if (!s) return hr;
        Enumerator *e = nullptr;
        Bstr language(L"WQL"), text(wql.c_str());
        hr = s->ExecQuery(language, text, ForwardOnly | ReturnImmediately, nullptr, &e);
        if (FAILED(hr) || !e)
        {
            // A namespace that disappeared (monitor app closed) reconnects next time.
            if (hr == HRESULT(0x80010108) || hr == HRESULT(0x800706BA) || hr == HRESULT(0x800706BE)) drop(ns);
            return FAILED(hr) ? hr : E_FAIL;
        }
        blanket(e);
        for (int guard = 0; guard < 512; guard++)
        {
            ClassObject *o = nullptr;
            ULONG got = 0;
            hr = e->Next(3000, 1, &o, &got);
            if (got == 0 || !o) break;
            visit(o);
            o->Release();
        }
        e->Release();
        return FAILED(hr) ? hr : S_OK;
    }
    // A class definition, without touching any instance (allowed even where instances are locked).
    ClassObject *definition(const std::wstring &ns, const std::wstring &className, HRESULT *result = nullptr)
    {
        HRESULT hr;
        auto *s = connect(ns, &hr);
        ClassObject *c = nullptr;
        if (s)
        {
            Bstr path(className.c_str());
            hr = s->GetObject(path, 0, nullptr, &c, nullptr);
        }
        if (result) *result = hr;
        return SUCCEEDED(hr) ? c : nullptr;
    }
    bool hasMethod(const std::wstring &ns, const std::wstring &className, const wchar_t *method)
    {
        auto *c = definition(ns, className);
        if (!c) return false;
        ClassObject *in = nullptr, *out = nullptr;
        bool found = SUCCEEDED(c->GetMethod(method, 0, &in, &out));
        release(in);
        release(out);
        c->Release();
        return found;
    }
    // Calls a getter on an instance path with one optional unsigned integer argument and returns
    // one numeric output property. Only ever used with getters.
    HRESULT callGetter(const std::wstring &ns, const std::wstring &className, const std::wstring &instancePath,
                       const wchar_t *method, const wchar_t *argument, unsigned argumentValue, const wchar_t *output,
                       double &value)
    {
        value = NAN;
        HRESULT hr;
        auto *s = connect(ns, &hr);
        if (!s) return hr;
        ClassObject *in = nullptr, *outDefinition = nullptr, *args = nullptr, *result = nullptr;
        if (argument)
        {
            auto *c = definition(ns, className, &hr);
            if (!c) return hr;
            hr = c->GetMethod(method, 0, &in, &outDefinition);
            c->Release();
            release(outDefinition);
            if (FAILED(hr) || !in) { release(in); return FAILED(hr) ? hr : E_FAIL; }
            hr = in->SpawnInstance(0, &args);
            in->Release();
            if (FAILED(hr) || !args) return FAILED(hr) ? hr : E_FAIL;
            VARIANT v;
            VariantInit(&v);
            // An unsigned argument is passed as VT_I4, the type CIM uses for uint8/16/32 values.
            v.vt = VT_I4;
            v.lVal = LONG(argumentValue);
            hr = args->Put(argument, 0, &v, 0);
            if (FAILED(hr)) { args->Release(); return hr; }
        }
        Bstr path(instancePath.c_str()), name(method);
        hr = s->ExecMethod(path, name, 0, nullptr, args, &result, nullptr);
        release(args);
        if (SUCCEEDED(hr) && result) value = number(result, output);
        release(result);
        return hr;
    }
};
} // namespace wmi

// ---- Graphics drivers --------------------------------------------------------------------------
// Loads a driver library from System32 only (never the current directory or PATH).
inline HMODULE systemLibrary(const wchar_t *name)
{
    return LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
}
class Nvml
{
    using Status = int;
    using Device = void *;
    struct SpeedInfo
    {
        unsigned version, fan, speed;
    };
    HMODULE module = nullptr;
    bool ready = false, tried = false;
    Status(__cdecl *init)() = nullptr;
    Status(__cdecl *shutdown)() = nullptr;
    Status(__cdecl *count)(unsigned *) = nullptr;
    Status(__cdecl *handle)(unsigned, Device *) = nullptr;
    Status(__cdecl *name)(Device, char *, unsigned) = nullptr;
    Status(__cdecl *fanCount)(Device, unsigned *) = nullptr;
    Status(__cdecl *speedOf)(Device, unsigned, unsigned *) = nullptr;
    Status(__cdecl *speedFirst)(Device, unsigned *) = nullptr;
    Status(__cdecl *rpmOf)(Device, SpeedInfo *) = nullptr;
    template <class F> void bind(F &f, const char *symbol) { f = reinterpret_cast<F>(GetProcAddress(module, symbol)); }

  public:
    ~Nvml() { close(); }
    void close()
    {
        if (ready && shutdown) shutdown();
        ready = false;
        if (module) FreeLibrary(module);
        module = nullptr;
        tried = false;
    }
    void poll(std::vector<Fan> &out, Provider &status)
    {
        status.name = "nvml";
        if (!tried)
        {
            tried = true;
            module = systemLibrary(L"nvml.dll");
            if (!module)
            {
                wchar_t folder[MAX_PATH]{};
                if (ExpandEnvironmentStringsW(L"%ProgramW6432%\\NVIDIA Corporation\\NVSMI\\nvml.dll", folder, MAX_PATH))
                    module = LoadLibraryExW(folder, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
            }
            if (module)
            {
                bind(init, "nvmlInit_v2");
                bind(shutdown, "nvmlShutdown");
                bind(count, "nvmlDeviceGetCount_v2");
                bind(handle, "nvmlDeviceGetHandleByIndex_v2");
                bind(name, "nvmlDeviceGetName");
                bind(fanCount, "nvmlDeviceGetNumFans");
                bind(speedOf, "nvmlDeviceGetFanSpeed_v2");
                bind(speedFirst, "nvmlDeviceGetFanSpeed");
                bind(rpmOf, "nvmlDeviceGetFanSpeedRPM");
                ready = init && count && handle && init() == 0;
            }
        }
        if (!module) { status.state = "absent"; status.detail = L"No NVIDIA driver"; return; }
        if (!ready) { status.state = "error"; status.detail = L"NVML did not start"; return; }
        unsigned devices = 0;
        if (count(&devices) != 0) { status.state = "error"; status.detail = L"NVML lists no devices"; return; }
        bool unsupported = false;
        for (unsigned d = 0; d < devices && d < 8; d++)
        {
            Device device = nullptr;
            if (handle(d, &device) != 0) continue;
            char model[96]{};
            if (name) name(device, model, sizeof model);
            unsigned fansHere = 1;
            if (fanCount && fanCount(device, &fansHere) != 0) fansHere = 1;
            if (fansHere == 0) unsupported = true;
            for (unsigned i = 0; i < fansHere && i < 4; i++)
            {
                unsigned percent = 0;
                Status got = speedOf ? speedOf(device, i, &percent) : (i == 0 && speedFirst ? speedFirst(device, &percent) : 3);
                Fan f;
                f.source = "nvml";
                f.role = "gpu";
                f.id = "nvml:" + std::to_string(d) + ":" + std::to_string(i);
                f.name = wide(model);
                if (got == 0 && percent <= 100) f.percent = percent;
                if (rpmOf)
                {
                    SpeedInfo info{unsigned(sizeof(SpeedInfo)) | (1u << 24), i, 0};
                    if (rpmOf(device, &info) == 0 && info.speed < 50000) f.rpm = info.speed;
                }
                if (std::isfinite(f.percent) || std::isfinite(f.rpm)) out.push_back(f);
                else unsupported = true;
            }
        }
        status.fans = int(out.size());
        status.state = out.empty() ? "none" : "ok";
        if (out.empty())
            status.detail = unsupported ? L"The NVIDIA driver does not report this GPU's fans (laptop fans belong to the embedded controller)"
                                        : L"No NVIDIA fans";
    }
};
class Adl
{
    struct AdapterInfo
    {
        int size, index;
        char udid[256];
        int bus, device, function, vendor;
        char name[256], display[256];
        int present, exists;
        char driverPath[256], driverPathExt[256], pnp[256];
        int osDisplay;
    };
    struct Sensor
    {
        int supported, value;
    };
    struct Log
    {
        int size;
        Sensor sensors[256];
    };
    struct FanControl
    {
        int mode, fanControlMode, currentSpeedMode, currentSpeed, targetSpeed, targetTemperature, minClock, minFanLimit;
    };
    static constexpr int FanRpm = 14, FanPercent = 15; // ADLSensorType PMLOG_FAN_RPM / PMLOG_FAN_PERCENTAGE
    HMODULE module = nullptr;
    void *context = nullptr;
    bool tried = false;
    std::vector<std::pair<int, std::string>> adapters; // ADL index, name: one per physical GPU
    using Alloc = void *(__stdcall *)(int);
    static void *__stdcall allocate(int size) { return malloc(size_t(std::max(0, size))); }
    int(__cdecl *destroy)(void *) = nullptr;
    int(__cdecl *caps)(void *, int, int *, int *, int *) = nullptr;
    int(__cdecl *log)(void *, int, Log *) = nullptr;
    int(__cdecl *fan)(void *, int, FanControl *) = nullptr;

  public:
    ~Adl() { close(); }
    void close()
    {
        if (context && destroy) destroy(context);
        context = nullptr;
        if (module) FreeLibrary(module);
        module = nullptr;
        tried = false;
        adapters.clear();
    }
    void poll(std::vector<Fan> &out, Provider &status)
    {
        status.name = "adl";
        if (!tried)
        {
            tried = true;
            module = systemLibrary(L"atiadlxx.dll");
            if (module)
            {
                auto create = reinterpret_cast<int(__cdecl *)(Alloc, int, void **)>(GetProcAddress(module, "ADL2_Main_Control_Create"));
                destroy = reinterpret_cast<decltype(destroy)>(GetProcAddress(module, "ADL2_Main_Control_Destroy"));
                auto number = reinterpret_cast<int(__cdecl *)(void *, int *)>(GetProcAddress(module, "ADL2_Adapter_NumberOfAdapters_Get"));
                auto info = reinterpret_cast<int(__cdecl *)(void *, AdapterInfo *, int)>(GetProcAddress(module, "ADL2_Adapter_AdapterInfo_Get"));
                caps = reinterpret_cast<decltype(caps)>(GetProcAddress(module, "ADL2_Overdrive_Caps"));
                log = reinterpret_cast<decltype(log)>(GetProcAddress(module, "ADL2_New_QueryPMLogData_Get"));
                fan = reinterpret_cast<decltype(fan)>(GetProcAddress(module, "ADL2_OverdriveN_FanControl_Get"));
                int n = 0;
                if (create && number && info && create(allocate, 1, &context) == 0 && number(context, &n) == 0 && n > 0 && n < 256)
                {
                    std::vector<AdapterInfo> list(static_cast<size_t>(n));
                    for (auto &a : list) { memset(&a, 0, sizeof a); a.size = sizeof a; }
                    if (info(context, list.data(), int(sizeof(AdapterInfo) * list.size())) == 0)
                    {
                        std::set<int> buses;
                        for (auto &a : list)
                            if (a.vendor == 1002 && a.present && buses.insert(a.bus).second)
                                adapters.emplace_back(a.index, std::string(a.name, strnlen(a.name, sizeof a.name)));
                    }
                }
            }
        }
        if (!module) { status.state = "absent"; status.detail = L"No AMD driver"; return; }
        if (!context) { status.state = "error"; status.detail = L"ADL did not start"; return; }
        for (size_t i = 0; i < adapters.size(); i++)
        {
            int supported = 0, enabled = 0, version = 0;
            if (!caps || caps(context, adapters[i].first, &supported, &enabled, &version) != 0 || !supported) continue;
            Fan f;
            f.source = "adl";
            f.role = "gpu";
            f.id = "adl:" + std::to_string(i);
            f.name = wide(adapters[i].second);
            if (version >= 8 && log)
            {
                auto data = std::make_unique<Log>();
                memset(data.get(), 0, sizeof(Log));
                data->size = sizeof(Log);
                if (log(context, adapters[i].first, data.get()) == 0)
                {
                    if (data->sensors[FanRpm].supported && data->sensors[FanRpm].value >= 0) f.rpm = data->sensors[FanRpm].value;
                    if (data->sensors[FanPercent].supported && data->sensors[FanPercent].value >= 0 && data->sensors[FanPercent].value <= 100)
                        f.percent = data->sensors[FanPercent].value;
                }
            }
            else if (version == 7 && fan)
            {
                FanControl control{};
                if (fan(context, adapters[i].first, &control) == 0 && control.currentSpeed >= 0)
                {
                    if (control.currentSpeedMode == 2) f.rpm = control.currentSpeed; // RPM
                    else if (control.currentSpeed <= 100) f.percent = control.currentSpeed;
                }
            }
            if (std::isfinite(f.rpm) || std::isfinite(f.percent)) out.push_back(f);
        }
        status.fans = int(out.size());
        status.state = out.empty() ? "none" : "ok";
        if (out.empty()) status.detail = adapters.empty() ? L"No AMD graphics card" : L"The AMD driver reports no fan for this GPU";
    }
};

// ---- Sampling ----------------------------------------------------------------------------------
// Reads every source once. Lives on the monitor thread (or the --probe-fans command) with COM
// initialised; never on the UI thread.
class Reader
{
    wmi::Session session;
    Nvml nvml;
    Adl adl;
    struct Slot
    {
        Provider status;
        std::vector<Fan> fans;
        ULONGLONG next = 0;
        int failures = 0;
    };
    std::map<std::string, Slot> slots;
    bool identified = false;
    // Lenovo: which getter this firmware offers, found once.
    int lenovoPath = -1; // 0 GameZone GetFan1Speed/GetFan2Speed, 1 Fan_GetCurrentFanSpeed, 2 GetFeatureValue, 3 none
    std::wstring lenovoInstance;
    std::map<int, double> lenovoMaximum;
    std::wstring asusInstance;

    // Schedules a source's next read: every poll while it reads fans; slower while it has none;
    // doubling back-off after errors; rarely once refused.
    static void schedule(Slot &s, ULONGLONG now)
    {
        const auto &state = s.status.state;
        if (state == "ok") { s.failures = 0; s.next = 0; return; }
        if (state == "none") { s.failures = 0; s.next = now + 30000; return; }
        if (state == "absent") { s.next = now + 120000; return; }
        if (state == "denied") { s.next = now + 600000; return; }
        s.failures = std::min(s.failures + 1, 6);
        s.next = now + std::min<ULONGLONG>(300000, 5000ull << (s.failures - 1));
    }
    static std::wstring describe(HRESULT hr)
    {
        wchar_t text[64];
        swprintf(text, 64, L"WMI error 0x%08lX", (unsigned long)hr);
        return text;
    }

    void identify()
    {
        if (identified) return;
        identified = true;
        session.query(L"ROOT\\CIMV2", L"SELECT Manufacturer,Model FROM Win32_ComputerSystem", [&](wmi::ClassObject *o) {
            snapshot.manufacturer = wmi::text(o, L"Manufacturer");
            snapshot.model = wmi::text(o, L"Model");
        });
        std::vector<int> chassis;
        session.query(L"ROOT\\CIMV2", L"SELECT ChassisTypes FROM Win32_SystemEnclosure", [&](wmi::ClassObject *o) {
            auto types = wmi::integers(o, L"ChassisTypes");
            chassis.insert(chassis.end(), types.begin(), types.end());
        });
        SYSTEM_POWER_STATUS power{};
        bool battery = GetSystemPowerStatus(&power) && power.BatteryFlag != 128 && power.BatteryFlag != 255;
        snapshot.laptop = isLaptop(chassis, battery);
    }
    bool vendor(const wchar_t *name) const { return contains(snapshot.manufacturer, name); }

    void readWin32(Slot &s)
    {
        s.status.name = "wmi";
        int present = 0;
        HRESULT hr = session.query(L"ROOT\\CIMV2", L"SELECT DeviceID,Name,DesiredSpeed FROM Win32_Fan", [&](wmi::ClassObject *o) {
            present++;
            double speed = wmi::number(o, L"DesiredSpeed");
            if (!(speed > 0) || speed > 50000) return;
            Fan f;
            f.source = "wmi";
            f.name = wmi::text(o, L"Name");
            f.role = roleFor(f.name, false);
            f.id = "wmi:" + utf8(wmi::text(o, L"DeviceID"));
            f.rpm = speed;
            s.fans.push_back(f);
        });
        if (FAILED(hr) && !present) { s.status.state = wmi::denied(hr) ? "denied" : "error"; s.status.detail = describe(hr); return; }
        s.status.state = s.fans.empty() ? "none" : "ok";
        s.status.detail = s.fans.empty() ? (present ? std::to_wstring(present) + L" cooling device listed without a speed" : L"No fans listed")
                                         : L"";
    }

    void readLenovo(Slot &s)
    {
        s.status.name = "lenovo";
        if (!vendor(L"lenovo")) { s.status.state = "absent"; s.status.detail = L"Not a Lenovo PC"; return; }
        const std::wstring ns = L"ROOT\\WMI";
        if (lenovoPath < 0)
        {
            if (session.hasMethod(ns, L"LENOVO_GAMEZONE_DATA", L"GetFan1Speed")) lenovoPath = 0;
            else if (session.hasMethod(ns, L"LENOVO_FAN_METHOD", L"Fan_GetCurrentFanSpeed")) lenovoPath = 1;
            else if (session.hasMethod(ns, L"LENOVO_OTHER_METHOD", L"GetFeatureValue")) lenovoPath = 2;
            else lenovoPath = 3;
        }
        if (lenovoPath == 3) { s.status.state = "absent"; s.status.detail = L"No Lenovo fan interface"; return; }
        const wchar_t *className = lenovoPath == 0 ? L"LENOVO_GAMEZONE_DATA" : lenovoPath == 1 ? L"LENOVO_FAN_METHOD" : L"LENOVO_OTHER_METHOD";
        if (lenovoInstance.empty())
        {
            HRESULT hr = session.query(ns, std::wstring(L"SELECT InstanceName FROM ") + className, [&](wmi::ClassObject *o) {
                if (lenovoInstance.empty()) lenovoInstance = wmi::text(o, L"InstanceName");
            });
            if (lenovoInstance.empty())
            {
                s.status.state = wmi::denied(hr) ? "denied" : FAILED(hr) ? "error" : "none";
                s.status.detail = wmi::denied(hr) ? L"Lenovo's fan interface is open to administrators only" : describe(hr);
                return;
            }
            // Maximum speeds for a percentage, from the fan table (read-only data class).
            session.query(ns, L"SELECT * FROM LENOVO_FAN_TABLE_DATA", [&](wmi::ClassObject *o) {
                std::wstring idName, maxName;
                for (const auto &n : wmi::names(o))
                {
                    auto l = lower(n);
                    if (idName.empty() && l.find(L"fan") != std::wstring::npos && l.find(L"id") != std::wstring::npos) idName = n;
                    if (maxName.empty() && l.find(L"max") != std::wstring::npos && l.find(L"speed") != std::wstring::npos) maxName = n;
                }
                double id = idName.empty() ? NAN : wmi::number(o, idName.c_str()), top = maxName.empty() ? NAN : wmi::number(o, maxName.c_str());
                if (std::isfinite(id) && top > 500 && top < 20000) lenovoMaximum[int(id)] = std::max(lenovoMaximum[int(id)], top);
            });
        }
        std::wstring escaped;
        for (auto c : lenovoInstance) { if (c == L'\\' || c == L'\'') escaped += L'\\'; escaped += c; }
        const std::wstring path = std::wstring(className) + L".InstanceName='" + escaped + L"'";
        struct Query { const char *role; const wchar_t *method, *argument; unsigned value; const wchar_t *output; int fanId; };
        std::vector<Query> list;
        if (lenovoPath == 0) list = {{"cpu", L"GetFan1Speed", nullptr, 0, L"Data", 0}, {"gpu", L"GetFan2Speed", nullptr, 0, L"Data", 1}};
        else if (lenovoPath == 1) list = {{"cpu", L"Fan_GetCurrentFanSpeed", L"FanID", 0, L"CurrentFanSpeed", 0},
                                          {"gpu", L"Fan_GetCurrentFanSpeed", L"FanID", 1, L"CurrentFanSpeed", 1}};
        else list = {{"cpu", L"GetFeatureValue", L"IDs", 0x04030001, L"value", 0}, {"gpu", L"GetFeatureValue", L"IDs", 0x04030002, L"value", 1}};
        HRESULT last = S_OK;
        for (const auto &q : list)
        {
            double rpm = NAN;
            HRESULT hr = session.callGetter(ns, className, path, q.method, q.argument, q.value, q.output, rpm);
            if (FAILED(hr)) { last = hr; continue; }
            if (!(rpm >= 0) || rpm > 20000) continue;
            Fan f;
            f.source = "lenovo";
            f.role = q.role;
            f.id = std::string("lenovo:") + q.role;
            f.name = q.role == std::string("cpu") ? L"CPU fan" : L"GPU fan";
            f.rpm = rpm;
            auto top = lenovoMaximum.find(q.fanId);
            if (top == lenovoMaximum.end()) top = lenovoMaximum.find(q.fanId + 1);
            if (top != lenovoMaximum.end()) f.percent = std::clamp(100 * rpm / top->second, 0., 100.);
            s.fans.push_back(f);
        }
        if (s.fans.empty())
        {
            s.status.state = wmi::denied(last) ? "denied" : FAILED(last) ? "error" : "none";
            s.status.detail = wmi::denied(last) ? L"Lenovo's fan interface is open to administrators only" : describe(last);
            if (FAILED(last)) lenovoInstance.clear();
            return;
        }
        s.status.state = "ok";
    }

    void readAsus(Slot &s)
    {
        s.status.name = "asus";
        if (!vendor(L"asus")) { s.status.state = "absent"; s.status.detail = L"Not an ASUS PC"; return; }
        const std::wstring ns = L"ROOT\\WMI";
        if (asusInstance.empty())
        {
            HRESULT hr = session.query(ns, L"SELECT InstanceName FROM AsusAtkWmi_WMNB", [&](wmi::ClassObject *o) {
                if (asusInstance.empty()) asusInstance = wmi::text(o, L"InstanceName");
            });
            if (asusInstance.empty())
            {
                s.status.state = wmi::denied(hr) ? "denied" : wmi::missing(hr) || SUCCEEDED(hr) ? "absent" : "error";
                s.status.detail = wmi::denied(hr) ? L"ASUS's ATK interface is open to administrators only" : L"No ASUS ATK interface";
                return;
            }
        }
        std::wstring escaped;
        for (auto c : asusInstance) { if (c == L'\\' || c == L'\'') escaped += L'\\'; escaped += c; }
        const std::wstring path = L"AsusAtkWmi_WMNB.InstanceName='" + escaped + L"'";
        // DSTS device IDs of the CPU, GPU and middle fans; the low 16 bits are hundreds of RPM.
        struct Device { const char *role, *id; unsigned code; };
        const Device devices[] = {{"cpu", "asus:cpu", 0x00110013}, {"gpu", "asus:gpu", 0x00110014}, {"system", "asus:mid", 0x00110031}};
        HRESULT last = S_OK;
        for (const auto &d : devices)
        {
            double status = NAN;
            HRESULT hr = session.callGetter(ns, L"AsusAtkWmi_WMNB", path, L"DSTS", L"Device_ID", d.code, L"device_status", status);
            if (FAILED(hr)) { last = hr; continue; }
            if (!std::isfinite(status)) continue;
            auto raw = unsigned((long long)status);
            if (raw == 0xFFFFFFFEu || !(raw & 0x00010000u)) continue; // unsupported, or no presence bit
            Fan f;
            f.source = "asus";
            f.role = d.role;
            f.id = d.id;
            f.name = d.role == std::string("cpu") ? L"CPU fan" : d.role == std::string("gpu") ? L"GPU fan" : L"Middle fan";
            f.rpm = double(raw & 0xFFFFu) * 100;
            s.fans.push_back(f);
        }
        if (s.fans.empty())
        {
            s.status.state = wmi::denied(last) ? "denied" : FAILED(last) ? "error" : "none";
            s.status.detail = FAILED(last) ? describe(last) : L"No ASUS fan devices";
            return;
        }
        s.status.state = "ok";
    }

    void readMonitor(Slot &s, const char *name, const wchar_t *ns)
    {
        s.status.name = name;
        std::vector<MonitorRow> rows;
        HRESULT hr = session.query(ns, L"SELECT Identifier,Name,SensorType,Parent,Value,Index FROM Sensor WHERE SensorType='Fan' OR SensorType='Control'",
                                   [&](wmi::ClassObject *o) {
                                       MonitorRow row;
                                       row.identifier = wmi::text(o, L"Identifier");
                                       row.name = wmi::text(o, L"Name");
                                       row.type = wmi::text(o, L"SensorType");
                                       row.parent = wmi::text(o, L"Parent");
                                       row.value = wmi::number(o, L"Value");
                                       double index = wmi::number(o, L"Index");
                                       row.index = std::isfinite(index) ? int(index) : 0;
                                       rows.push_back(row);
                                   });
        if (FAILED(hr) && rows.empty())
        {
            session.drop(ns);
            s.status.state = wmi::missing(hr) ? "absent" : wmi::denied(hr) ? "denied" : "error";
            s.status.detail = wmi::missing(hr) ? L"Not running" : describe(hr);
            return;
        }
        s.fans = fansFromMonitorRows(rows, name);
        s.status.state = s.fans.empty() ? "none" : "ok";
        if (s.fans.empty()) s.status.detail = L"Running without fan sensors";
    }

    void readHwinfo(Slot &s)
    {
        s.status.name = "hwinfo";
        HANDLE map = OpenFileMappingW(FILE_MAP_READ, FALSE, L"Global\\HWiNFO_SENS_SM2");
        if (!map) { s.status.state = "absent"; s.status.detail = L"Not running, or shared memory is off"; return; }
        const void *view = MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0);
        MEMORY_BASIC_INFORMATION info{};
        std::wstring problem;
        if (view && VirtualQuery(view, &info, sizeof info))
        {
            // Copy first: HWiNFO rewrites the block while it runs.
            std::vector<unsigned char> copy(static_cast<const unsigned char *>(view),
                                            static_cast<const unsigned char *>(view) + std::min<size_t>(info.RegionSize, 16u << 20));
            s.fans = hwinfo::parse(copy.data(), copy.size(), &problem);
        }
        else problem = L"Shared memory unreadable";
        if (view) UnmapViewOfFile(view);
        CloseHandle(map);
        s.status.state = s.fans.empty() ? "none" : "ok";
        s.status.detail = problem;
    }

  public:
    Snapshot snapshot;
    // One round: each source whose time has come is read again; others keep their last list.
    void read()
    {
        identify();
        const ULONGLONG now = GetTickCount64();
        auto run = [&](const char *key, const std::function<void(Slot &)> &body) {
            auto &slot = slots[key];
            if (slot.next > now) return;
            slot.fans.clear();
            slot.status = Provider{};
            slot.status.name = key;
            body(slot);
            slot.status.fans = int(slot.fans.size());
            schedule(slot, now);
        };
        run("lenovo", [&](Slot &s) { readLenovo(s); });
        run("asus", [&](Slot &s) { readAsus(s); });
        run("nvml", [&](Slot &s) { nvml.poll(s.fans, s.status); });
        run("adl", [&](Slot &s) { adl.poll(s.fans, s.status); });
        run("wmi", [&](Slot &s) { readWin32(s); });
        // Win32_Fan rarely changes: list it once every few minutes even when it reads.
        if (slots["wmi"].status.state == "ok") slots["wmi"].next = now + 300000;
        run("lhm", [&](Slot &s) { readMonitor(s, "lhm", L"ROOT\\LibreHardwareMonitor"); });
        run("ohm", [&](Slot &s) { readMonitor(s, "ohm", L"ROOT\\OpenHardwareMonitor"); });
        run("hwinfo", [&](Slot &s) { readHwinfo(s); });
        const char *directOrder[] = {"lenovo", "asus", "nvml", "adl", "wmi"};
        const char *monitorOrder[] = {"lhm", "ohm", "hwinfo"};
        std::vector<std::vector<Fan>> direct, monitors;
        for (auto key : directOrder) direct.push_back(slots[key].fans);
        for (auto key : monitorOrder) monitors.push_back(slots[key].fans);
        auto fans = merge(direct, monitors);
        snapshot.providers.clear();
        for (auto key : directOrder) snapshot.providers.push_back(slots[key].status);
        for (auto key : monitorOrder) snapshot.providers.push_back(slots[key].status);
        if (fans != snapshot.fans || !snapshot.ready)
        {
            snapshot.fans = std::move(fans);
            snapshot.sequence++;
        }
        snapshot.ready = true;
    }
    void close()
    {
        nvml.close();
        adl.close();
        session.close();
    }
};

// Samples on its own thread every 1.5 s while started and posts `message` to `window` whenever a
// reading changes. stop() returns within a quarter second; a sample stuck in a driver or WMI call
// finishes on its own and only then releases its state (the thread owns a reference to it).
class Monitor
{
    struct State
    {
        std::mutex lock;
        HANDLE wake = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        std::atomic<bool> active{true}, finished{false};
        Snapshot latest;
        HWND window = nullptr;
        UINT message = 0;
        ~State() { if (wake) CloseHandle(wake); }
    };
    struct Start
    {
        std::shared_ptr<State> state;
    };
    std::shared_ptr<State> state;
    HANDLE thread = nullptr;
    Snapshot previous;

    static DWORD WINAPI loop(void *raw)
    {
        std::shared_ptr<State> s = std::unique_ptr<Start>(static_cast<Start *>(raw))->state;
        HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        {
            Reader reader;
            {
                std::lock_guard<std::mutex> hold(s->lock);
                reader.snapshot.sequence = s->latest.sequence;
            }
            uint64_t posted = reader.snapshot.sequence;
            while (s->active)
            {
                reader.read();
                if (!s->active) break;
                {
                    std::lock_guard<std::mutex> hold(s->lock);
                    s->latest = reader.snapshot;
                }
                if (reader.snapshot.sequence != posted || posted == 0)
                {
                    posted = reader.snapshot.sequence;
                    if (s->window) PostMessageW(s->window, s->message, 0, 0);
                }
                WaitForSingleObject(s->wake, 1500);
            }
            reader.close();
        }
        if (SUCCEEDED(com)) CoUninitialize();
        s->finished = true;
        return 0;
    }

  public:
    ~Monitor() { stop(); }
    bool running() const { return state != nullptr; }
    void start(HWND window, UINT message)
    {
        if (state) return;
        state = std::make_shared<State>();
        state->window = window;
        state->message = message;
        state->latest = previous; // the last readings stay shown while it restarts
        auto *start = new Start{state};
        thread = CreateThread(nullptr, 0, loop, start, 0, nullptr);
        if (!thread) { delete start; state.reset(); return; }
        SetThreadPriority(thread, THREAD_PRIORITY_BELOW_NORMAL);
    }
    void stop()
    {
        if (!state) return;
        state->active = false;
        if (state->wake) SetEvent(state->wake);
        if (thread)
        {
            WaitForSingleObject(thread, 250);
            CloseHandle(thread);
            thread = nullptr;
        }
        {
            std::lock_guard<std::mutex> hold(state->lock);
            previous = state->latest;
        }
        state.reset();
    }
    Snapshot latest()
    {
        if (!state) return previous;
        std::lock_guard<std::mutex> hold(state->lock);
        return state->latest;
    }
};

// The --probe-fans report Studio reads to list the fans in its inspector.
inline std::string probeJson(const Snapshot &s)
{
    json::Value r;
    r["laptop"] = s.laptop;
    r["manufacturer"] = utf8(s.manufacturer);
    r["model"] = utf8(s.model);
    r["fans"].kind = json::Value::Array;
    for (const auto &f : s.fans)
    {
        json::Value a;
        a["id"] = f.id;
        a["label"] = utf8(f.label);
        a["name"] = utf8(f.name);
        a["role"] = f.role;
        a["source"] = f.source;
        if (std::isfinite(f.rpm)) a["rpm"] = f.rpm;
        if (std::isfinite(f.percent)) a["percent"] = f.percent;
        r["fans"].array.push_back(a);
    }
    r["defaults"].kind = json::Value::Array;
    for (const auto &id : defaultSelection(s.fans, s.laptop)) r["defaults"].array.push_back(json::Value(id));
    r["providers"].kind = json::Value::Array;
    for (const auto &p : s.providers)
    {
        json::Value a;
        a["name"] = p.name;
        a["state"] = p.state;
        a["detail"] = utf8(p.detail);
        a["fans"] = p.fans;
        r["providers"].array.push_back(a);
    }
    if (s.fans.empty()) r["hint"] = utf8(monitorHint());
    return json::dump(r);
}
// One complete read for the probe command (runs on the calling thread with COM initialised).
inline Snapshot probe()
{
    Reader reader;
    reader.read();
    auto s = reader.snapshot;
    reader.close();
    return s;
}
} // namespace fans
