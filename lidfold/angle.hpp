#pragma once
// Lid angle detection without knowing the laptop in advance.
//
// Every sensor Windows exposes is enumerated and turned into candidate formulas ("this field is the hinge
// angle", "this accelerometer sits in the lid and its Y axis points up the screen", "these two accelerometers
// are lid and base", ...). Typed, well-understood candidates may drive the effect straight away; everything
// else only learns in the background. Each time the lid switch reports "closed", the candidates whose
// readings had just swept down to a small angle are confirmed and the winner is saved, so the next start
// uses what actually worked on this machine. Candidates that keep missing are rejected and skipped.
#include <windows.h>
#include <initguid.h>
#include <propkeydef.h>
#include <portabledevicetypes.h>
#include <sensors.h>
#include <sensorsapi.h>
#include <wrl/client.h>
#include <cmath>
#include <cstdio>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include "../runtime/json.hpp"

namespace lidfold
{
using Microsoft::WRL::ComPtr;

// Not in older SDK headers; values from sensorsdef.h.
DEFINE_GUID(LF_SensorType_HingeAngle, 0x82358065, 0xf4c4, 0x4da1, 0xb2, 0x72, 0x13, 0xc2, 0x33, 0x32, 0xa2, 0x07);
DEFINE_GUID(LF_SensorType_GravityVector, 0x03b52c73, 0xbb76, 0x463f, 0x95, 0x24, 0x38, 0xde, 0x76, 0xeb, 0x70, 0x0b);

inline std::string narrow(const std::wstring &w)
{
    if (w.empty())
        return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}
inline std::string guidText(const GUID &g)
{
    wchar_t buf[64]{};
    StringFromGUID2(g, buf, 64);
    return narrow(buf);
}
inline bool numeric(const PROPVARIANT &v, double &out)
{
    switch (v.vt)
    {
    case VT_R4: out = v.fltVal; return std::isfinite(out);
    case VT_R8: out = v.dblVal; return std::isfinite(out);
    case VT_I1: out = v.cVal; return true;
    case VT_UI1: out = v.bVal; return true;
    case VT_I2: out = v.iVal; return true;
    case VT_UI2: out = v.uiVal; return true;
    case VT_I4: case VT_INT: out = v.lVal; return true;
    case VT_UI4: case VT_UINT: out = v.ulVal; return true;
    default: return false;
    }
}
inline double wrap360(double d)
{
    d = std::fmod(d, 360.0);
    return d < 0 ? d + 360.0 : d;
}
constexpr double Deg = 57.29577951308232;

enum class SensorKind
{
    Hinge,
    Accelerometer,
    Gravity,
    Inclinometer,
    Other
};

struct Field
{
    PROPERTYKEY key{};
    std::string name; // "{fmtid} pid" — stable across runs
    double value = 0;
    bool valid = false;
};

struct Sensor
{
    ComPtr<ISensor> com; // null for simulated sensors
    std::string id, name, type;
    SensorKind kind = SensorKind::Other;
    unsigned connection = 0; // 0 integrated, 1 attached (detachable keyboard), 2 external
    std::vector<Field> fields;
    double x = 0, y = 0, z = 0; // acceleration (g) or tilt (degrees) when the sensor has them
    bool hasVector = false, vectorValid = false;

    bool read()
    {
        if (!com)
            return vectorValid;
        ComPtr<ISensorDataReport> report;
        if (FAILED(com->GetData(&report)) || !report)
            return false;
        for (auto &f : fields)
        {
            PROPVARIANT v;
            PropVariantInit(&v);
            f.valid = SUCCEEDED(report->GetSensorValue(f.key, &v)) && numeric(v, f.value);
            PropVariantClear(&v);
        }
        if (hasVector)
        {
            static const PROPERTYKEY tilt[3] = {SENSOR_DATA_TYPE_TILT_X_DEGREES, SENSOR_DATA_TYPE_TILT_Y_DEGREES,
                                                SENSOR_DATA_TYPE_TILT_Z_DEGREES};
            static const PROPERTYKEY accel[3] = {SENSOR_DATA_TYPE_ACCELERATION_X_G,
                                                 SENSOR_DATA_TYPE_ACCELERATION_Y_G,
                                                 SENSOR_DATA_TYPE_ACCELERATION_Z_G};
            const PROPERTYKEY *keys = kind == SensorKind::Inclinometer ? tilt : accel;
            double *out[3] = {&x, &y, &z};
            vectorValid = true;
            for (int i = 0; i < 3; i++)
            {
                PROPVARIANT v;
                PropVariantInit(&v);
                vectorValid &= SUCCEEDED(report->GetSensorValue(keys[i], &v)) && numeric(v, *out[i]);
                PropVariantClear(&v);
            }
        }
        return true;
    }
    // Fast poll rate while the lid is moving; ignored by sensors that don't support it.
    void setInterval(ULONG ms)
    {
        if (!com)
            return;
        ComPtr<IPortableDeviceValues> in, out;
        if (FAILED(CoCreateInstance(CLSID_PortableDeviceValues, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&in))))
            return;
        in->SetUnsignedIntegerValue(SENSOR_PROPERTY_CURRENT_REPORT_INTERVAL, ms);
        com->SetProperties(in.Get(), &out);
    }
};

// One way of turning sensor readings into a hinge angle (0 = closed, ~110 = normally open, 180 = flat).
struct Candidate
{
    std::string key, label;
    int prior = 0;        // higher wins before anything is confirmed
    bool trusted = false; // a typed, well-understood formula: may drive the effect before confirmation
    int sensorA = -1, sensorB = -1, field = -1;
    enum Formula
    {
        Scalar,
        Inclination,
        Gravity,
        GravityPair
    } formula = Scalar;
    int up = 1; // 0 = X axis points up the screen, 1 = Y
    double sUp = 1, sOut = 1;
    std::deque<std::pair<double, double>> history; // (seconds, degrees), last few seconds

    static double phi(const Sensor &s, int up, double sUp, double sOut, bool &ok)
    {
        double u = up ? s.y : s.x, o = s.z;
        double m = std::sqrt(s.x * s.x + s.y * s.y + s.z * s.z);
        // Reject readings while the laptop is being carried around, or turned so the hinge points at the floor.
        ok = m > 0.7 && m < 1.3 && std::sqrt(u * u + o * o) > 0.45;
        return std::atan2(-sUp * u, sOut * o) * Deg;
    }
    bool evaluate(const std::vector<Sensor> &sensors, double &deg) const
    {
        const Sensor &a = sensors[size_t(sensorA)];
        switch (formula)
        {
        case Scalar:
            if (!a.fields[size_t(field)].valid)
                return false;
            deg = a.fields[size_t(field)].value;
            return deg >= 0 && deg <= 360;
        case Inclination:
            if (!a.vectorValid)
                return false;
            deg = wrap360(90 + sUp * (up ? a.y : a.x));
            return true;
        case Gravity: {
            bool ok;
            if (!a.vectorValid)
                return false;
            deg = wrap360(phi(a, up, sUp, sOut, ok));
            return ok;
        }
        case GravityPair: {
            const Sensor &b = sensors[size_t(sensorB)];
            bool okA, okB;
            if (!a.vectorValid || !b.vectorValid)
                return false;
            deg = wrap360(phi(a, up, sUp, sOut, okA) - phi(b, up, sUp, sOut, okB) + 180);
            return okA && okB;
        }
        }
        return false;
    }
};

inline std::string fieldName(const PROPERTYKEY &k)
{
    return guidText(k.fmtid) + " " + std::to_string(k.pid);
}

inline SensorKind classify(const GUID &type, const std::vector<Field> &fields)
{
    if (IsEqualGUID(type, LF_SensorType_HingeAngle))
        return SensorKind::Hinge;
    if (IsEqualGUID(type, SENSOR_TYPE_ACCELEROMETER_3D))
        return SensorKind::Accelerometer;
    if (IsEqualGUID(type, LF_SensorType_GravityVector))
        return SensorKind::Gravity;
    if (IsEqualGUID(type, SENSOR_TYPE_INCLINOMETER_3D))
        return SensorKind::Inclinometer;
    // Pattern match an untyped (custom/vendor) sensor by the data fields it publishes.
    int accel = 0;
    for (auto &f : fields)
        if (IsEqualPropertyKey(f.key, SENSOR_DATA_TYPE_ACCELERATION_X_G) ||
            IsEqualPropertyKey(f.key, SENSOR_DATA_TYPE_ACCELERATION_Y_G) ||
            IsEqualPropertyKey(f.key, SENSOR_DATA_TYPE_ACCELERATION_Z_G))
            accel++;
    return accel == 3 ? SensorKind::Accelerometer : SensorKind::Other;
}

// Enumerate every sensor Windows knows about. External ones (Bluetooth controllers, phones) can't be in the lid.
inline std::vector<Sensor> probeSensors(std::vector<std::string> *log = nullptr)
{
    std::vector<Sensor> out;
    ComPtr<ISensorManager> manager;
    HRESULT hr = CoCreateInstance(CLSID_SensorManager, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&manager));
    if (FAILED(hr))
    {
        if (log)
            log->push_back("sensor manager unavailable (0x" + std::to_string(unsigned(hr)) + ")");
        return out;
    }
    ComPtr<ISensorCollection> all;
    if (FAILED(manager->GetSensorsByCategory(SENSOR_CATEGORY_ALL, &all)) || !all)
    {
        if (log)
            log->push_back("no sensors reported by Windows");
        return out;
    }
    ULONG count = 0;
    all->GetCount(&count);
    bool askedPermission = false;
    for (ULONG i = 0; i < count; i++)
    {
        Sensor s;
        if (FAILED(all->GetAt(i, &s.com)) || !s.com)
            continue;
        GUID id{}, type{};
        s.com->GetID(&id);
        s.com->GetType(&type);
        s.id = guidText(id);
        s.type = guidText(type);
        BSTR name = nullptr;
        if (SUCCEEDED(s.com->GetFriendlyName(&name)) && name)
        {
            s.name = narrow(name);
            SysFreeString(name);
        }
        PROPVARIANT v;
        PropVariantInit(&v);
        double connection = 0;
        if (SUCCEEDED(s.com->GetProperty(SENSOR_PROPERTY_CONNECTION_TYPE, &v)) && numeric(v, connection))
            s.connection = unsigned(connection);
        PropVariantClear(&v);
        SensorState state = SENSOR_STATE_ERROR;
        s.com->GetState(&state);
        if (state == SENSOR_STATE_ACCESS_DENIED && !askedPermission)
        {
            askedPermission = true;
            manager->RequestPermissions(nullptr, all.Get(), FALSE);
        }
        ComPtr<IPortableDeviceKeyCollection> keys;
        if (SUCCEEDED(s.com->GetSupportedDataFields(&keys)) && keys)
        {
            DWORD n = 0;
            keys->GetCount(&n);
            for (DWORD k = 0; k < n; k++)
            {
                Field f;
                if (SUCCEEDED(keys->GetAt(k, &f.key)) && !IsEqualPropertyKey(f.key, SENSOR_DATA_TYPE_TIMESTAMP))
                {
                    f.name = fieldName(f.key);
                    s.fields.push_back(f);
                }
            }
        }
        s.kind = classify(type, s.fields);
        s.hasVector = s.kind == SensorKind::Accelerometer || s.kind == SensorKind::Gravity ||
                      s.kind == SensorKind::Inclinometer;
        if (log)
        {
            char line[512];
            snprintf(line, sizeof line, "sensor \"%s\" type %s connection %u state %d fields %zu%s", s.name.c_str(),
                     s.type.c_str(), s.connection, int(state), s.fields.size(),
                     s.connection == 2 ? " (external, ignored)" : "");
            log->push_back(line);
        }
        if (s.connection != 2)
            out.push_back(std::move(s));
    }
    return out;
}

// Build every formula that could plausibly produce a hinge angle from these sensors.
inline std::vector<Candidate> buildCandidates(const std::vector<Sensor> &sensors)
{
    std::vector<Candidate> out;
    auto add = [&](Candidate c) { out.push_back(std::move(c)); };
    std::vector<int> gravity;
    for (int i = 0; i < int(sensors.size()); i++)
    {
        const Sensor &s = sensors[size_t(i)];
        if (s.kind == SensorKind::Hinge || s.kind == SensorKind::Other)
            for (int f = 0; f < int(s.fields.size()); f++)
            {
                Candidate c;
                c.formula = Candidate::Scalar;
                c.sensorA = i;
                c.field = f;
                c.key = "scalar|" + s.id + "|" + s.fields[size_t(f)].name;
                c.label = (s.kind == SensorKind::Hinge ? "hinge angle sensor \"" : "custom sensor field of \"") +
                          s.name + "\"";
                c.trusted = s.kind == SensorKind::Hinge;
                c.prior = c.trusted ? 100 : 5;
                add(c);
            }
        if (s.kind == SensorKind::Inclinometer)
            for (int up = 0; up < 2; up++)
                for (int sign = -1; sign <= 1; sign += 2)
                {
                    Candidate c;
                    c.formula = Candidate::Inclination;
                    c.sensorA = i;
                    c.up = up;
                    c.sUp = sign;
                    c.key = "tilt|" + s.id + "|" + (up ? "y" : "x") + (sign > 0 ? "+" : "-");
                    c.label = "inclinometer \"" + s.name + "\" (" + (up ? "pitch" : "roll") + ")";
                    c.trusted = up == 1 && sign < 0;
                    c.prior = c.trusted ? 40 : 10;
                    add(c);
                }
        if (s.kind == SensorKind::Accelerometer || s.kind == SensorKind::Gravity)
            gravity.push_back(i);
    }
    // Windows' convention: Y up the screen, Z out of it, gravity reads -1 g on the upward axis.
    auto variants = [&](auto make) {
        for (int up = 1; up >= 0; up--)
            for (int su = 1; su >= -1; su -= 2)
                for (int so = 1; so >= -1; so -= 2)
                    make(up, double(su), double(so), up == 1 && su == 1 && so == 1);
    };
    for (size_t a = 0; a < gravity.size(); a++)
    {
        const Sensor &s = sensors[size_t(gravity[a])];
        variants([&](int up, double su, double so, bool canonical) {
            Candidate c;
            c.formula = Candidate::Gravity;
            c.sensorA = gravity[a];
            c.up = up;
            c.sUp = su;
            c.sOut = so;
            c.key = "gravity|" + s.id + "|" + std::to_string(up) + (su > 0 ? "+" : "-") + (so > 0 ? "+" : "-");
            c.label = "lid accelerometer \"" + s.name + "\" (base assumed level)";
            // A single lid accelerometer is right whenever the laptop sits on a desk; trust it only with one
            // accelerometer, since with two the pair formula below is the better reading.
            c.trusted = canonical && gravity.size() == 1;
            c.prior = canonical ? (gravity.size() == 1 ? 50 : 20) : 8;
            add(c);
        });
        for (size_t b = 0; b < gravity.size(); b++)
        {
            if (a == b)
                continue;
            const Sensor &base = sensors[size_t(gravity[b])];
            variants([&](int up, double su, double so, bool canonical) {
                Candidate c;
                c.formula = Candidate::GravityPair;
                c.sensorA = gravity[a];
                c.sensorB = gravity[b];
                c.up = up;
                c.sUp = su;
                c.sOut = so;
                c.key = "pair|" + s.id + "|" + base.id + "|" + std::to_string(up) + (su > 0 ? "+" : "-") +
                        (so > 0 ? "+" : "-");
                c.label = "accelerometer pair, lid \"" + s.name + "\" / base \"" + base.name + "\"";
                // Windows lists the display's accelerometer first; prefer that order before anything is learned.
                c.trusted = canonical && a == 0;
                c.prior = canonical ? (a == 0 ? 80 : 30) : 9;
                add(c);
            });
        }
    }
    return out;
}

struct Settings
{
    double startAngle = 80; // effect begins below this
    double endAngle = 12;   // fully folded at this angle
    double blur = 1.0;
};

// Chooses, confirms and remembers the candidate that tracks the real lid.
class Learner
{
public:
    std::vector<Candidate> candidates;
    std::wstring path;
    std::string chosenKey;
    bool confirmed = false;
    int confirmations = 0, misses = 0;
    std::map<std::string, int> rejected; // key -> times it failed a lid close
    Settings settings;
    std::vector<std::string> events;

    void load()
    {
        FILE *f = _wfopen(path.c_str(), L"rb");
        if (!f)
            return;
        std::string text;
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, f)) > 0)
            text.append(buf, n);
        fclose(f);
        try
        {
            json::Value v = json::parse(text);
            chosenKey = v.get("chosen").str();
            confirmed = v.get("confirmed").flag();
            confirmations = v.get("confirmations").integer();
            misses = v.get("misses").integer();
            for (auto &r : v.get("rejected").object)
                rejected[r.first] = r.second.integer();
            const json::Value &s = v.get("settings");
            if (s.get("startAngle").kind == json::Value::Number)
                settings.startAngle = s.get("startAngle").number;
            if (s.get("endAngle").kind == json::Value::Number)
                settings.endAngle = s.get("endAngle").number;
            if (s.get("blur").kind == json::Value::Number)
                settings.blur = s.get("blur").number;
            if (settings.endAngle >= settings.startAngle - 5)
                settings.endAngle = settings.startAngle - 5;
        }
        catch (...)
        {
            chosenKey.clear();
        }
    }
    void save(const std::string &status = {}) const
    {
        json::Value v;
        v["version"] = 1;
        v["chosen"] = chosenKey;
        v["confirmed"] = confirmed;
        v["confirmations"] = confirmations;
        v["misses"] = misses;
        json::Value &r = v["rejected"];
        r.kind = json::Value::Object;
        for (auto &e : rejected)
            r[e.first] = e.second;
        json::Value &s = v["settings"];
        s["startAngle"] = settings.startAngle;
        s["endAngle"] = settings.endAngle;
        s["blur"] = settings.blur;
        if (!status.empty())
            v["status"] = status;
        for (auto &c : candidates)
            if (c.key == chosenKey)
                v["chosenLabel"] = c.label;
        std::string text = json::dump(v);
        std::wstring temp = path + L".tmp";
        FILE *f = _wfopen(temp.c_str(), L"wb");
        if (!f)
            return;
        fwrite(text.data(), 1, text.size(), f);
        fclose(f);
        MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
    }

    Candidate *chosen()
    {
        for (auto &c : candidates)
            if (c.key == chosenKey)
                return &c;
        return nullptr;
    }
    bool isRejected(const Candidate &c) const
    {
        auto it = rejected.find(c.key);
        return it != rejected.end() && it->second >= 2;
    }
    // May this candidate move the overlay? Unknown patterns only learn until a lid close confirms them.
    bool canDrive() const
    {
        for (auto &c : candidates)
            if (c.key == chosenKey)
                return confirmed || c.trusted;
        return false;
    }

    // Feed the latest readings. Picks a provisional source the first time one reads like an open lid.
    void observe(double t, const std::vector<Sensor> &sensors)
    {
        for (auto &c : candidates)
        {
            double d;
            if (c.evaluate(sensors, d))
                c.history.emplace_back(t, d);
            while (!c.history.empty() && c.history.front().first < t - 6)
                c.history.pop_front();
        }
        if (chosen() && !isRejected(*chosen()))
            return;
        Candidate *best = nullptr;
        int bestScore = -1;
        for (auto &c : candidates)
        {
            if (isRejected(c) || c.history.empty())
                continue;
            // Someone is using the laptop right now, so the real source reads like an open lid.
            double d = c.history.back().second;
            if (d < settings.startAngle + 5 || d > 200)
                continue;
            int score = c.prior * 10 - int(std::fabs(d - 115) / 10);
            if (score > bestScore)
                bestScore = score, best = &c;
        }
        if (best && best->key != chosenKey)
        {
            chosenKey = best->key;
            confirmed = false;
            events.push_back("provisional source: " + best->label + " [" + best->key + "]");
        }
    }

    // The lid switch fired. Whoever swept down to a small angle just before it is the real lid.
    void lidClosed(double t)
    {
        Candidate *winner = nullptr;
        double winnerLast = 1e9;
        std::string verdicts;
        for (auto &c : candidates)
        {
            if (c.history.empty())
                continue;
            double last = c.history.back().second, peak = last;
            for (auto &h : c.history)
                if (h.first >= t - 6)
                    peak = std::max(peak, h.second);
            bool swept = last < 35 && peak - last > 25 && c.history.back().first > t - 1.5;
            if (swept && (last < winnerLast - 3 || (std::fabs(last - winnerLast) <= 3 && winner &&
                                                    c.prior > winner->prior)))
                winner = &c, winnerLast = last;
        }
        Candidate *current = chosen();
        if (winner)
        {
            if (current && current != winner && confirmed)
            {
                // A confirmed source missed this close but another one caught it: count it against the old one.
                misses++;
                if (misses < 3)
                {
                    events.push_back("lid closed; confirmed source missed (" + std::to_string(misses) + "/3)");
                    save();
                    return;
                }
            }
            if (current && current != winner)
                rejected[current->key]++;
            if (chosenKey != winner->key)
                confirmations = 0;
            chosenKey = winner->key;
            confirmed = true;
            confirmations++;
            misses = 0;
            rejected.erase(winner->key);
            events.push_back("lid closed; confirmed " + winner->label + " [" + winner->key + "] at " +
                             std::to_string(int(winnerLast)) + " deg");
        }
        else
        {
            if (current)
            {
                if (confirmed)
                    misses++;
                else
                    rejected[current->key]++;
            }
            events.push_back("lid closed; no candidate swept down before the switch");
        }
        save();
    }
};

// Smooths the chosen angle and turns it into fold progress, arming only on an actual closing motion so a lid
// left at 75 degrees (or a wrong reading that never moves) can't leave the screen folded.
class Motion
{
public:
    double angle = -1, progress = 0;
    bool armed = false;
    double stillSince = 0, stillAngle = 0, armAngle = 0;

    double update(double t, double dt, bool have, double raw, const Settings &s)
    {
        if (!have)
        {
            armed = false;
            return progress = std::max(0.0, progress - dt * 3);
        }
        if (raw > 270) // tent / tablet mode or a sensor wrap: nothing to fold
            raw = 180;
        angle = angle < 0 ? raw : angle + (raw - angle) * std::min(1.0, dt * 18);
        if (std::fabs(angle - stillAngle) > 2.5)
            stillAngle = angle, stillSince = t;
        if (angle > s.startAngle + 4)
            armed = false, armAngle = angle;
        else if (!armed && armAngle - angle > 4)
            armed = true; // it moved down past the threshold: a closing gesture
        if (armed && t - stillSince > 2.5 && angle > s.endAngle + 15)
            armed = false, armAngle = angle; // parked at this angle: give the screen back
        double target = 0;
        if (armed)
        {
            double x = (s.startAngle - angle) / (s.startAngle - s.endAngle);
            x = std::min(1.0, std::max(0.0, x));
            target = x * x * (3 - 2 * x);
        }
        double rate = target > progress ? 14 : 6;
        progress += (target - progress) * std::min(1.0, dt * rate);
        if (std::fabs(progress - target) < 0.002)
            progress = target;
        return progress;
    }
};
} // namespace lidfold
