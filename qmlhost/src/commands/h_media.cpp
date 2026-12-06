// Audio, media and brightness CLIs:
//   wpctl, pactl           -> Quickshell.Services.Pipewire backend (WASAPI endpoints / sessions)
//   playerctl              -> Quickshell.Services.Mpris backend (SMTC sessions)
//   brightnessctl          -> WMI WmiMonitorBrightness (internal panels); `brightnessctl watch`
//                             (QmlHost only) streams "<cur> <max>" on every change Windows makes
//                             (Fn keys, quick settings), from WmiMonitorBrightnessEvent
//   ddcutil                -> DDC/CI through dxva2 (external monitors), buses = monitor order
// Setters are skipped (logged) under dryRun(); --fake-data gives fixed brightness values.
#include <atomic>
#include <cmath>
#include <thread>

#include <qhash.h>
#include <qregularexpression.h>
#include <qtimer.h>

#include <windows.h>
// windows.h first
#include <comdef.h>
#include <highlevelmonitorconfigurationapi.h>
#include <physicalmonitorenumerationapi.h>
#include <wbemidl.h>

#include "commands.hpp"
#include "modules/hyprland/hyprland.hpp"
#include "modules/mpris/mpris.hpp"
#include "modules/pipewire/pipewire.hpp"
#include "modules/support/stubhost.hpp"

namespace qmlhost::commands {

namespace {

using pipewire::PipewireService;
using pipewire::PwNode;

// ---- audio ----------------------------------------------------------------------------------
PwNode* nodeFor(const QString& spec, bool* isSink = nullptr) {
	auto* svc = PipewireService::instance();
	auto s = spec.toUpper();
	if (s == "@DEFAULT_AUDIO_SINK@" || s == "@DEFAULT_SINK@") {
		if (isSink) *isSink = true;
		return svc->defaultSink();
	}
	if (s == "@DEFAULT_AUDIO_SOURCE@" || s == "@DEFAULT_SOURCE@") {
		if (isSink) *isSink = false;
		return svc->defaultSource();
	}
	for (auto* n: svc->nodes()->valueList()) {
		if (QString::number(n->id()) == spec || n->name() == spec) {
			if (isSink) *isSink = n->isSink();
			return n;
		}
	}
	return nullptr;
}

// "5%+", "5%-", "0.5", "50%", "+5%", "-5%" relative to `cur` (0..1)
bool parseVolume(const QString& v, float cur, float* out) {
	static const QRegularExpression re(R"(^([+-]?)(\d+(?:\.\d+)?)(%?)([+-]?)$)");
	auto m = re.match(v.trimmed());
	if (!m.hasMatch()) return false;
	auto num = m.captured(2).toFloat();
	if (!m.captured(3).isEmpty()) num /= 100.0F;
	auto sign = !m.captured(1).isEmpty() ? m.captured(1) : m.captured(4);
	if (sign == "+") *out = cur + num;
	else if (sign == "-") *out = cur - num;
	else *out = num;
	*out = std::max(0.0F, *out);
	return true;
}

int setVolume(Ctx& c, PwNode* n, const QString& value, float limit) {
	if (!n || !n->audio()) {
		c.eprintln("Object not found");
		return 1;
	}
	float v = 0;
	if (!parseVolume(value, n->audio()->volume(), &v)) {
		c.eprintln("Invalid volume: " + value);
		return 1;
	}
	if (limit > 0) v = std::min(v, limit);
	if (dryRun()) note("vol-dry", "volume change (dry run, not executed)");
	else n->audio()->setVolume(v);
	return 0;
}

int setMute(Ctx& c, PwNode* n, const QString& value) {
	if (!n || !n->audio()) {
		c.eprintln("Object not found");
		return 1;
	}
	bool m = value == "toggle" ? !n->audio()->isMuted() : (value == "1" || value == "true" || value == "yes");
	if (dryRun()) note("mute-dry", "mute change (dry run, not executed)");
	else n->audio()->setMuted(m);
	return 0;
}

int wpctl(Ctx& c) {
	auto verb = c.args.value(0);
	auto target = c.args.value(1);
	if (verb == "get-volume") {
		auto* n = nodeFor(target);
		if (!n || !n->audio()) {
			c.eprintln("Translate ID error: node not found");
			return 1;
		}
		c.println(QString("Volume: %1%2").arg(n->audio()->volume(), 0, 'f', 2).arg(n->audio()->isMuted() ? " [MUTED]" : ""));
		return 0;
	}
	if (verb == "set-volume") {
		float limit = 0;
		QStringList rest;
		for (int i = 1; i < c.args.size(); i++) {
			if (c.args[i] == "-l" || c.args[i] == "--limit") limit = c.args.value(++i).toFloat();
			else rest << c.args[i];
		}
		return setVolume(c, nodeFor(rest.value(0)), rest.value(1), limit);
	}
	if (verb == "set-mute") return setMute(c, nodeFor(target), c.args.value(2));
	if (verb == "set-default") {
		bool sink = true;
		auto* n = nodeFor(target, &sink);
		if (!n) return 1;
		if (dryRun()) note("default-dry", "set-default (dry run)");
		else PipewireService::instance()->setPreferredDefault(n, n->isSink());
		return 0;
	}
	if (verb == "status" || verb.isEmpty()) {
		auto* svc = PipewireService::instance();
		c.println("PipeWire 'pipewire-0' [1.2.0, Desktop Studio QmlHost (WASAPI)]");
		c.println("Audio");
		for (auto [label, sink]: {std::pair {"Sinks", true}, std::pair {"Sources", false}}) {
			c.println(QString(" ├─ %1:").arg(label));
			for (auto* n: svc->nodes()->valueList()) {
				if (n->isStream() || n->isSink() != sink) continue;
				auto def = n == (sink ? svc->defaultSink() : svc->defaultSource());
				auto vol = n->audio() ? n->audio()->volume() : 1.0F;
				c.println(QString(" │  %1 %2. %3 [vol: %4%5]").arg(def ? "*" : " ").arg(n->id(), 3).arg(n->description())
				              .arg(vol, 0, 'f', 2).arg(n->audio() && n->audio()->isMuted() ? " MUTED" : ""));
			}
			c.println(" │");
		}
		return 0;
	}
	if (verb == "inspect") {
		auto* n = nodeFor(target);
		if (!n) return 1;
		c.println(QString("id %1, type PipeWire:Interface:Node").arg(n->id()));
		const auto props = n->properties();
		for (auto it = props.begin(); it != props.end(); ++it)
			c.println(QString("    %1 = \"%2\"").arg(it.key(), it.value().toString()));
		return 0;
	}
	c.eprintln("wpctl: '" + verb + "' is not emulated");
	return 1;
}

QString pactlVolumeLine(PwNode* n) {
	auto v = n->audio() ? n->audio()->volume() : 1.0F;
	auto raw = static_cast<int>(std::lround(v * 65536));
	auto pct = static_cast<int>(std::lround(v * 100));
	auto db = v > 0 ? 60.0 * std::log10(v) : -INFINITY;
	auto ch = QString("%1 / %2% / %3 dB").arg(raw).arg(pct, 3).arg(db, 0, 'f', 2);
	return QString("Volume: front-left: %1,   front-right: %1\n        balance 0.00").arg(ch);
}

int pactlSubscribe(Ctx& c) {
	if (!c.sink) return 0;
	auto sink = c.sink;
	auto snap = [] {
		QString s;
		auto* svc = PipewireService::instance();
		for (auto* n: svc->nodes()->valueList())
			if (n->audio()) s += QString("%1:%2:%3;").arg(n->id()).arg(n->audio()->volume()).arg(n->audio()->isMuted());
		s += QString::number(svc->defaultSink() ? svc->defaultSink()->id() : 0);
		return s;
	};
	auto last = std::make_shared<QString>(snap());
	auto* timer = new QTimer(sink->context());
	timer->setInterval(400);
	QObject::connect(timer, &QTimer::timeout, timer, [sink, last, timer, snap] {
		if (sink->closed()) {
			timer->stop();
			return;
		}
		auto now = snap();
		if (now == *last) return;
		*last = now;
		auto* d = PipewireService::instance()->defaultSink();
		sink->out(QString("Event 'change' on sink #%1\n").arg(d ? d->id() : 0).toUtf8());
	});
	timer->start();
	return kStreaming;
}

int pactl(Ctx& c) {
	auto verb = c.args.value(0);
	auto* svc = PipewireService::instance();
	auto kindOf = [](const QString& v) { return v.contains("source") ? QString("@DEFAULT_SOURCE@") : QString("@DEFAULT_SINK@"); };
	if (verb == "subscribe") return pactlSubscribe(c);
	if (verb == "info") {
		c.println("Server String: qmlhost\nServer Name: PulseAudio (on PipeWire 1.2.0)\nServer Version: 15.0.0");
		c.println("Default Sink: " + (svc->defaultSink() ? svc->defaultSink()->name() : QString()));
		c.println("Default Source: " + (svc->defaultSource() ? svc->defaultSource()->name() : QString()));
		return 0;
	}
	if (verb == "get-default-sink" || verb == "get-default-source") {
		auto* n = verb.endsWith("sink") ? svc->defaultSink() : svc->defaultSource();
		c.println(n ? n->name() : QString());
		return 0;
	}
	if (verb == "get-sink-volume" || verb == "get-source-volume") {
		auto* n = nodeFor(c.args.value(1) == "0" ? kindOf(verb) : c.args.value(1, kindOf(verb)));
		if (!n) n = nodeFor(kindOf(verb));
		if (!n) return 1;
		c.println(pactlVolumeLine(n));
		return 0;
	}
	if (verb == "get-sink-mute" || verb == "get-source-mute") {
		auto* n = nodeFor(c.args.value(1, kindOf(verb)));
		if (!n) n = nodeFor(kindOf(verb));
		if (!n || !n->audio()) return 1;
		c.println(QString("Mute: %1").arg(n->audio()->isMuted() ? "yes" : "no"));
		return 0;
	}
	if (verb == "set-sink-volume" || verb == "set-source-volume") {
		auto* n = nodeFor(c.args.value(1));
		if (!n) n = nodeFor(kindOf(verb));
		return setVolume(c, n, c.args.value(2), 0);
	}
	if (verb == "set-sink-mute" || verb == "set-source-mute") {
		auto* n = nodeFor(c.args.value(1));
		if (!n) n = nodeFor(kindOf(verb));
		return setMute(c, n, c.args.value(2));
	}
	if (verb == "set-default-sink" || verb == "set-default-source") {
		auto* n = nodeFor(c.args.value(1));
		if (!n) return 1;
		if (dryRun()) note("default-dry", "set-default (dry run)");
		else svc->setPreferredDefault(n, verb.endsWith("sink"));
		return 0;
	}
	if (verb == "list") {
		auto what = c.args.value(1);
		bool shortForm = c.args.contains("short");
		for (auto* n: svc->nodes()->valueList()) {
			bool want = (what.startsWith("sink-input") && n->isStream() && n->isSink()) || (what.startsWith("source-output") && n->isStream() && !n->isSink())
			            || (what == "sinks" && !n->isStream() && n->isSink()) || (what == "sources" && !n->isStream() && !n->isSink());
			if (!want) continue;
			if (shortForm) c.println(QString("%1\t%2\tmodule-wasapi\ts16le 2ch 48000Hz\t%3").arg(n->id()).arg(n->name()).arg("RUNNING"));
			else c.println(QString("Sink #%1\n\tName: %2\n\tDescription: %3\n\tMute: %4\n\t%5\n").arg(n->id()).arg(n->name(), n->description())
			                   .arg(n->audio() && n->audio()->isMuted() ? "yes" : "no").arg(pactlVolumeLine(n)));
		}
		return 0;
	}
	if (verb == "load-module" || verb == "unload-module") {
		note("pactl-module", "pactl " + verb + " is not supported on Windows (ignored)");
		c.println("536870912");
		return 0;
	}
	c.eprintln("pactl: '" + verb + "' is not emulated");
	return 1;
}

// ---- playerctl --------------------------------------------------------------------------------
QList<QObject*> players() {
	QList<QObject*> out;
	for (auto* p: mpris::MprisService::instance()->players()->valueList()) out << p;
	return out;
}

QString playerName(QObject* p) {
	auto id = p->property("desktopEntry").toString();
	if (id.isEmpty()) id = p->property("identity").toString();
	return id.toLower().remove(' ');
}

QString statusName(QObject* p) {
	switch (p->property("playbackState").toInt()) {
	case 1: return "Playing";
	case 2: return "Paused";
	default: return "Stopped";
	}
}

QString metaValue(QObject* p, const QString& key) {
	if (key == "title" || key == "xesam:title") return p->property("trackTitle").toString();
	if (key == "artist" || key == "xesam:artist") return p->property("trackArtist").toString();
	if (key == "album" || key == "xesam:album") return p->property("trackAlbum").toString();
	if (key == "mpris:artUrl") return p->property("trackArtUrl").toString();
	if (key == "mpris:length") return QString::number(static_cast<qint64>(p->property("length").toDouble() * 1e6));
	if (key == "position") return QString::number(static_cast<qint64>(p->property("position").toDouble() * 1e6));
	if (key == "status") return statusName(p);
	if (key == "playerName" || key == "playerInstance") return playerName(p);
	if (key == "volume") return "1.000000";
	return p->property("metadata").toMap().value(key).toString();
}

QString formatTemplate(QObject* p, QString fmt) {
	static const QRegularExpression re(R"(\{\{\s*([\w:]+)(?:\(([\w:]+)\))?\s*\}\})");
	QString out;
	qsizetype last = 0;
	auto it = re.globalMatch(fmt);
	while (it.hasNext()) {
		auto m = it.next();
		out += fmt.mid(last, m.capturedStart() - last);
		auto fn = m.captured(1);
		auto arg = m.captured(2);
		if (!arg.isEmpty()) {
			auto v = metaValue(p, arg);
			if (fn == "duration") {
				auto s = v.toLongLong() / 1000000;
				out += QString("%1:%2").arg(s / 60).arg(s % 60, 2, 10, QChar('0'));
			} else if (fn == "lc") out += v.toLower();
			else if (fn == "uc") out += v.toUpper();
			else out += v;
		} else out += metaValue(p, fn);
		last = m.capturedEnd();
	}
	return out + fmt.mid(last);
}

int playerctl(Ctx& c) {
	QString playerSel;
	QString format;
	bool all = false;
	bool follow = false;
	QStringList t;
	for (int i = 0; i < c.args.size(); i++) {
		const auto& a = c.args[i];
		if (a == "-p" || a == "--player") playerSel = c.args.value(++i);
		else if (a.startsWith("--player=")) playerSel = a.mid(9);
		else if (a == "-a" || a == "--all-players") all = true;
		else if (a == "-f" || a == "--format") format = c.args.value(++i);
		else if (a.startsWith("--format=")) format = a.mid(9);
		else if (a == "-F" || a == "--follow") follow = true;
		else if (a == "-i" || a == "--ignore-player") i++;
		else if (a == "-s" || a == "--no-messages") continue;
		else t << a;
	}
	auto verb = t.value(0);
	auto list = players();
	if (!playerSel.isEmpty()) {
		auto names = playerSel.split(',');
		list.erase(std::remove_if(list.begin(), list.end(), [&](QObject* p) {
			return std::none_of(names.begin(), names.end(), [&](const QString& n) { return n == "%any" || playerName(p).startsWith(n.toLower()); });
		}), list.end());
	}
	if (verb == "-l" || verb == "--list-all" || c.args.contains("-l") || c.args.contains("--list-all")) {
		for (auto* p: players()) c.println(playerName(p));
		return 0;
	}
	if (list.isEmpty()) {
		c.eprintln("No players found");
		return 1;
	}
	auto targets = all ? list : QList<QObject*> {list.first()};
	auto act = [&](const char* method) {
		for (auto* p: targets) {
			if (dryRun()) note(QString("playerctl-dry-") + method, QString("playerctl %1 (dry run)").arg(method));
			else QMetaObject::invokeMethod(p, method);
		}
		return 0;
	};
	if (verb == "play") return act("play");
	if (verb == "pause") return act("pause");
	if (verb == "play-pause") return act("togglePlaying");
	if (verb == "stop") return act("stop");
	if (verb == "next") return act("next");
	if (verb == "previous") return act("previous");
	if (verb == "status" || verb == "metadata" || verb == "position") {
		auto line = [&, verb](QObject* p) -> QString {
			if (!format.isEmpty()) return formatTemplate(p, format);
			if (verb == "status") return statusName(p);
			if (verb == "position") return QString::number(p->property("position").toDouble(), 'f', 6);
			if (t.size() > 1) return metaValue(p, t[1]);
			auto n = playerName(p);
			return QString("%1 xesam:title  %2\n%1 xesam:artist %3\n%1 xesam:album  %4\n%1 mpris:artUrl %5\n%1 mpris:length %6")
			    .arg(n, metaValue(p, "title"), metaValue(p, "artist"), metaValue(p, "album"), metaValue(p, "mpris:artUrl"), metaValue(p, "mpris:length"));
		};
		if (verb == "position" && t.size() > 1 && !follow) {
			for (auto* p: targets) {
				if (dryRun()) note("playerctl-dry-seek", "playerctl position (dry run)");
				else p->setProperty("position", t[1].toDouble());
			}
			return 0;
		}
		for (auto* p: targets) c.println(line(p));
		if (follow && c.sink) {
			auto sink = c.sink;
			auto* p = targets.first();
			auto last = std::make_shared<QString>(line(p));
			auto* timer = new QTimer(sink->context());
			timer->setInterval(500);
			QPointer<QObject> guard(p);
			QObject::connect(timer, &QTimer::timeout, timer, [sink, last, timer, guard, line] {
				if (sink->closed() || !guard) {
					timer->stop();
					return;
				}
				auto now = line(guard);
				if (now == *last) return;
				*last = now;
				sink->out((now + "\n").toUtf8());
			});
			timer->start();
			return kStreaming;
		}
		return 0;
	}
	if (verb == "volume") {
		c.println("1.000000");
		return 0;
	}
	c.eprintln("playerctl: '" + verb + "' is not emulated");
	return 1;
}

// ---- brightness -------------------------------------------------------------------------------
struct Wmi {
	IWbemServices* svc = nullptr;
	bool uninit = false;
	Wmi() {
		auto hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		this->uninit = SUCCEEDED(hr);
		IWbemLocator* loc = nullptr;
		if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_IWbemLocator, reinterpret_cast<void**>(&loc)))) return;
		if (FAILED(loc->ConnectServer(_bstr_t(L"ROOT\\WMI"), nullptr, nullptr, nullptr, 0, nullptr, nullptr, &this->svc))) this->svc = nullptr;
		loc->Release();
		if (this->svc)
			CoSetProxyBlanket(this->svc, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
	}
	~Wmi() {
		if (this->svc) this->svc->Release();
		if (this->uninit) CoUninitialize();
	}
	int current() {
		if (!this->svc) return -1;
		IEnumWbemClassObject* e = nullptr;
		if (FAILED(this->svc->ExecQuery(_bstr_t(L"WQL"), _bstr_t(L"SELECT CurrentBrightness FROM WmiMonitorBrightness"), WBEM_FLAG_FORWARD_ONLY, nullptr, &e))) return -1;
		int value = -1;
		IWbemClassObject* o = nullptr;
		ULONG n = 0;
		if (e->Next(2000, 1, &o, &n) == S_OK && n == 1) {
			VARIANT v;
			if (SUCCEEDED(o->Get(L"CurrentBrightness", 0, &v, nullptr, nullptr))) value = v.bVal;
			VariantClear(&v);
			o->Release();
		}
		e->Release();
		return value;
	}
	bool set(int percent) {
		if (!this->svc) return false;
		IEnumWbemClassObject* e = nullptr;
		if (FAILED(this->svc->ExecQuery(_bstr_t(L"WQL"), _bstr_t(L"SELECT * FROM WmiMonitorBrightnessMethods"), WBEM_FLAG_FORWARD_ONLY, nullptr, &e))) return false;
		bool ok = false;
		IWbemClassObject* inst = nullptr;
		ULONG n = 0;
		if (e->Next(2000, 1, &inst, &n) == S_OK && n == 1) {
			VARIANT path;
			inst->Get(L"__PATH", 0, &path, nullptr, nullptr);
			IWbemClassObject* cls = nullptr;
			IWbemClassObject* inDef = nullptr;
			IWbemClassObject* in = nullptr;
			if (SUCCEEDED(this->svc->GetObject(_bstr_t(L"WmiMonitorBrightnessMethods"), 0, nullptr, &cls, nullptr))
			    && SUCCEEDED(cls->GetMethod(L"WmiSetBrightness", 0, &inDef, nullptr)) && SUCCEEDED(inDef->SpawnInstance(0, &in)))
			{
				VARIANT t;
				t.vt = VT_I4;
				t.lVal = 0;
				in->Put(L"Timeout", 0, &t, 0);
				VARIANT b;
				b.vt = VT_UI1;
				b.bVal = static_cast<BYTE>(qBound(0, percent, 100));
				in->Put(L"Brightness", 0, &b, 0);
				ok = SUCCEEDED(this->svc->ExecMethod(path.bstrVal, _bstr_t(L"WmiSetBrightness"), 0, nullptr, in, nullptr, nullptr));
			}
			if (in) in->Release();
			if (inDef) inDef->Release();
			if (cls) cls->Release();
			VariantClear(&path);
			inst->Release();
		}
		e->Release();
		return ok;
	}
};

// `brightnessctl watch` (QmlHost extension, used by the caelestia overlay's Brightness.qml):
// prints "<cur> <max>" whenever the internal panel's brightness changes. A worker thread waits
// on WmiMonitorBrightnessEvent (root\wmi; no polling, no cost while idle), falling back to a
// 2 s WMI poll when the event class is unavailable. The GUI thread only reads an atomic, so the
// worker never touches Qt objects. --fake-data: 60, then 70 after 300 ms (a simulated Fn key).
struct BrightnessWatch {
	std::atomic<int> value {-1};
	std::atomic<bool> stop {false};
};

void brightnessWatchThread(std::shared_ptr<BrightnessWatch> w) {
	Wmi wmi;
	if (!wmi.svc) return;
	w->value = wmi.current();
	IEnumWbemClassObject* events = nullptr;
	auto hr = wmi.svc->ExecNotificationQuery(_bstr_t(L"WQL"), _bstr_t(L"SELECT * FROM WmiMonitorBrightnessEvent"),
	                                         WBEM_FLAG_RETURN_IMMEDIATELY | WBEM_FLAG_FORWARD_ONLY, nullptr, &events);
	if (FAILED(hr) || events == nullptr) {
		while (!w->stop) {
			for (int i = 0; i < 20 && !w->stop; i++) Sleep(100);
			if (!w->stop) w->value = wmi.current();
		}
		return;
	}
	CoSetProxyBlanket(events, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
	while (!w->stop) {
		IWbemClassObject* o = nullptr;
		ULONG n = 0;
		hr = events->Next(500, 1, &o, &n);
		if (hr == WBEM_S_TIMEDOUT) continue;
		if (FAILED(hr)) break;
		if (n == 1 && o != nullptr) {
			VARIANT v;
			VariantInit(&v);
			if (SUCCEEDED(o->Get(L"Brightness", 0, &v, nullptr, nullptr)) && (v.vt == VT_UI1 || v.vt == VT_I4))
				w->value = v.vt == VT_UI1 ? int(v.bVal) : int(v.lVal);
			VariantClear(&v);
			o->Release();
		}
	}
	events->Release();
}

int brightnessWatch(Ctx& c) {
	if (!c.sink) {
		c.eprintln("brightnessctl watch: needs a stream (run it from a Process)");
		return 1;
	}
	auto sink = c.sink;
	auto w = std::make_shared<BrightnessWatch>();
	auto fake = stubConfig().fakeData;
	if (fake) {
		w->value = 60;
		QTimer::singleShot(300, sink->context(), [w] { w->value = 70; });
	} else {
		std::thread(brightnessWatchThread, w).detach();
	}
	// Changes only: the first value is the baseline (caelestia reads the start value itself).
	auto last = std::make_shared<int>(-2);
	auto* timer = new QTimer(sink->context());
	timer->setInterval(100);
	QObject::connect(sink->context(), &QObject::destroyed, [w] { w->stop = true; });
	QObject::connect(timer, &QTimer::timeout, timer, [sink, w, last, timer, fake] {
		if (sink->closed()) {
			w->stop = true;
			timer->stop();
			return;
		}
		int v = w->value;
		if (v < 0 || v == *last) return;
		bool first = *last == -2;
		*last = v;
		if (first && !fake) return;
		sink->out(QString("%1 100\n").arg(v).toUtf8());
	});
	timer->start();
	return kStreaming;
}

int brightnessctl(Ctx& c) {
	QStringList t;
	bool machine = false;
	for (int i = 0; i < c.args.size(); i++) {
		const auto& a = c.args[i];
		if (a == "-c" || a == "--class" || a == "-d" || a == "--device") i++;
		else if (a.startsWith("--class=") || a.startsWith("--device=") || a == "-q" || a == "--quiet" || a == "-n" || a == "-e") continue;
		else if (a == "-m" || a == "--machine-readable") machine = true;
		else t << a;
	}
	if (t.value(0) == "watch") return brightnessWatch(c);
	auto fake = stubConfig().fakeData;
	Wmi wmi;
	auto cur = fake ? 60 : wmi.current();
	if (cur < 0) {
		c.eprintln("Failed to find a backlight device (no WMI monitor brightness on this machine)");
		return 1;
	}
	auto verb = t.value(0, "info");
	if (verb == "g" || verb == "get") {
		c.println(QString::number(cur));
		return 0;
	}
	if (verb == "m" || verb == "max") {
		c.println("100");
		return 0;
	}
	if (verb == "s" || verb == "set") {
		float v = 0;
		if (!parseVolume(t.value(1), cur / 100.0F, &v) && !parseVolume(t.value(1) + "%", cur / 100.0F, &v)) {
			c.eprintln("Invalid value " + t.value(1));
			return 1;
		}
		// Plain numbers without % are raw values (max 100 here, so the same as percent).
		if (!t.value(1).contains('%')) v = t.value(1).remove('+').remove('-').toFloat() / 100.0F;
		auto pct = qBound(0, static_cast<int>(std::lround(v * 100)), 100);
		if (dryRun() || fake) note("brightness-dry", "brightnessctl set (dry run, not executed)");
		else wmi.set(pct);
		return 0;
	}
	if (machine || verb == "i" || verb == "info") {
		if (machine) c.println(QString("wmi_backlight,backlight,%1,%1%,100").arg(cur));
		else c.println(QString("Device 'wmi_backlight' of class 'backlight':\n\tCurrent brightness: %1 (%1%)\n\tMax brightness: 100").arg(cur));
		return 0;
	}
	c.eprintln("brightnessctl: '" + verb + "' is not emulated");
	return 1;
}

struct DdcMonitor {
	QString connector; // DP-1 alias
	QString model;
	HANDLE physical = nullptr;
};

QList<DdcMonitor> ddcMonitors(Ctx& c) {
	QList<DdcMonitor> out;
	if (stubConfig().fakeData) {
		out.append({"DP-1", "QmlHost:Fake Monitor", nullptr});
		return out;
	}
	if (!c.hosted) return out;
	for (auto* m: hyprland::HyprState::instance()->monitors.valueList()) {
		auto hmon = MonitorFromPoint(POINT {m->x() + m->width() / 2, m->y() + m->height() / 2}, MONITOR_DEFAULTTONULL);
		DWORD count = 0;
		if (!hmon || !GetNumberOfPhysicalMonitorsFromHMONITOR(hmon, &count) || count == 0) continue;
		std::vector<PHYSICAL_MONITOR> pm(count);
		if (!GetPhysicalMonitorsFromHMONITOR(hmon, count, pm.data())) continue;
		DWORD minB = 0, curB = 0, maxB = 0;
		if (GetMonitorBrightness(pm[0].hPhysicalMonitor, &minB, &curB, &maxB)) {
			out.append({m->name(), QString::fromWCharArray(pm[0].szPhysicalMonitorDescription), pm[0].hPhysicalMonitor});
			for (DWORD i = 1; i < count; i++) DestroyPhysicalMonitor(pm[i].hPhysicalMonitor);
		} else DestroyPhysicalMonitors(count, pm.data());
	}
	return out;
}

int ddcutil(Ctx& c) {
	int bus = -1;
	QStringList t;
	for (int i = 0; i < c.args.size(); i++) {
		const auto& a = c.args[i];
		if (a == "-b" || a == "--bus") bus = c.args.value(++i).toInt();
		else if (a.startsWith("--bus=")) bus = a.mid(6).toInt();
		else if (a == "-d" || a == "--display") bus = c.args.value(++i).toInt();
		else if (a == "--brief" || a == "-t" || a == "--terse" || a.startsWith("--sleep") || a == "--noverify") continue;
		else t << a;
	}
	auto mons = ddcMonitors(c);
	auto release = qScopeGuard([&] {
		for (auto& m: mons)
			if (m.physical) DestroyPhysicalMonitor(m.physical);
	});
	auto verb = t.value(0);
	if (verb == "detect") {
		for (int i = 0; i < mons.size(); i++) {
			c.println(QString("Display %1\n   I2C bus:  /dev/i2c-%1\n   DRM connector:           card1-%2\n   Monitor:                 %3\n")
			              .arg(i + 1).arg(mons[i].connector, mons[i].model));
		}
		if (mons.isEmpty()) c.println("No displays found.");
		return 0;
	}
	auto idx = bus - 1;
	if (idx < 0 || idx >= mons.size()) {
		c.eprintln(QString("Display not found (bus %1)").arg(bus));
		return 1;
	}
	if (verb == "getvcp" && t.value(1) == "10") {
		DWORD minB = 0, curB = 50, maxB = 100;
		if (mons[idx].physical) GetMonitorBrightness(mons[idx].physical, &minB, &curB, &maxB);
		c.println(QString("VCP 10 C %1 %2").arg(curB).arg(maxB));
		return 0;
	}
	if (verb == "setvcp" && t.value(1) == "10") {
		auto v = t.value(2).toInt();
		if (dryRun() || !mons[idx].physical) note("ddc-dry", "ddcutil setvcp (dry run, not executed)");
		else SetMonitorBrightness(mons[idx].physical, static_cast<DWORD>(v));
		return 0;
	}
	c.eprintln("ddcutil: only detect and getvcp/setvcp 10 (brightness) are emulated");
	return 1;
}

} // namespace

void registerMedia() {
	add("wpctl", &wpctl, Kind::Linux, "WirePlumber CLI subset over the WASAPI backend");
	add("pactl", &pactl, Kind::Linux, "PulseAudio CLI subset over the WASAPI backend");
	add("playerctl", &playerctl, Kind::Linux, "MPRIS CLI over Windows media sessions (SMTC)");
	add("brightnessctl", &brightnessctl, Kind::Linux, "internal panel brightness via WMI");
	add("ddcutil", &ddcutil, Kind::Linux, "external monitor brightness via DDC/CI (dxva2)");
}

} // namespace qmlhost::commands
