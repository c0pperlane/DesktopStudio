// nmcli(1) subset answered from the Quickshell.Networking backend (WLAN API / NLM), and
// warp-cli (reported as not installed unless the real Cloudflare WARP CLI is present).
//
// nmcli: [-t] [-f FIELDS] [-g FIELDS] device status | device wifi [list] [--rescan yes] |
//        connection show [--active] | general [status] | radio wifi [on|off] | networking |
//        monitor (stream) | device wifi connect <ssid> [password <psk>] | connection down|up <name>
#include <qcryptographichash.h>
#include <qfileinfo.h>
#include <qhash.h>
#include <qprocess.h>
#include <qtimer.h>
#include <quuid.h>

#include <algorithm>

#include "commands.hpp"
#include "modules/networking/networking.hpp"

namespace qmlhost::commands {

namespace {

using networking::NetworkingService;

struct Row {
	QHash<QString, QString> f;
};

QList<QObject*> devices() { return NetworkingService::instance()->devices()->values(); }

QString deviceType(QObject* d) {
	switch (d->property("type").toInt()) {
	case 1: return "wifi";
	case 2: return "ethernet";
	default: return "loopback";
	}
}

QString stateName(int s, bool radioOff) {
	if (radioOff) return "unavailable";
	switch (s) {
	case 1: return "connecting";
	case 2: return "connected";
	case 3: return "deactivating";
	default: return "disconnected";
	}
}

QString securityName(int s) {
	switch (s) {
	case 0: return "WPA3";
	case 1: return "WPA3";
	case 2: return "WPA2 802.1X";
	case 3: return "WPA2";
	case 4: return "WPA1 802.1X";
	case 5: return "WPA1";
	case 6:
	case 7: return "WEP";
	case 9: return "OWE";
	case 10: return "";
	default: return "";
	}
}

QString fakeBssid(const QString& ssid) {
	auto h = QCryptographicHash::hash(ssid.toUtf8(), QCryptographicHash::Md5).toHex().toUpper();
	QStringList parts;
	for (int i = 0; i < 12; i += 2) parts << QString::fromLatin1(h.mid(i, 2));
	return parts.join(':');
}

int signalPercent(QObject* n) {
	auto v = n->property("signalStrength").toDouble();
	return qBound(0, static_cast<int>(v <= 1.0 ? v * 100 + 0.5 : v), 100);
}

QString bars(int signal) {
	if (signal >= 80) return "▂▄▆█";
	if (signal >= 55) return "▂▄▆_";
	if (signal >= 30) return "▂▄__";
	return "▂___";
}

QList<Row> deviceRows() {
	auto* svc = NetworkingService::instance();
	QList<Row> rows;
	for (auto* d: devices()) {
		Row r;
		auto type = deviceType(d);
		QString connection = "--";
		if (type == "wifi") {
			for (auto* n: d->property("networks").value<UntypedObjectModel*>()->values())
				if (n->property("connected").toBool()) connection = n->property("name").toString();
		} else if (d->property("connected").toBool()) connection = "Wired connection 1";
		r.f = {{"DEVICE", d->property("name").toString()}, {"TYPE", type},
		       {"STATE", stateName(d->property("state").toInt(), type == "wifi" && !svc->wifiEnabled())},
		       {"CONNECTION", connection}, {"CON-PATH", "--"}, {"IP4-CONNECTIVITY", "full"}};
		rows.append(r);
	}
	Row lo;
	lo.f = {{"DEVICE", "lo"}, {"TYPE", "loopback"}, {"STATE", "connected (externally)"}, {"CONNECTION", "lo"}};
	rows.append(lo);
	return rows;
}

QList<Row> wifiRows() {
	QList<Row> rows;
	for (auto* d: devices()) {
		if (deviceType(d) != "wifi") continue;
		for (auto* n: d->property("networks").value<UntypedObjectModel*>()->values()) {
			auto ssid = n->property("name").toString();
			auto sig = signalPercent(n);
			auto active = n->property("connected").toBool();
			// The backend has no BSSID/frequency per network: stable stand-ins.
			auto freq = (qHash(ssid) % 2) ? 5180 : 2437;
			Row r;
			r.f = {{"IN-USE", active ? "*" : " "}, {"BSSID", fakeBssid(ssid)}, {"SSID", ssid}, {"MODE", "Infra"},
			       {"CHAN", freq == 5180 ? "36" : "6"}, {"FREQ", QString("%1 MHz").arg(freq)}, {"RATE", "270 Mbit/s"},
			       {"SIGNAL", QString::number(sig)}, {"BARS", bars(sig)}, {"SECURITY", securityName(n->property("security").toInt())},
			       {"ACTIVE", active ? "yes" : "no"}, {"DEVICE", d->property("name").toString()},
			       {"KNOWN", n->property("known").toBool() ? "yes" : "no"}};
			rows.append(r);
		}
	}
	std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
		if (a.f["ACTIVE"] != b.f["ACTIVE"]) return a.f["ACTIVE"] == "yes";
		return a.f["SIGNAL"].toInt() > b.f["SIGNAL"].toInt();
	});
	return rows;
}

QList<Row> connectionRows(bool activeOnly) {
	QList<Row> rows;
	for (auto* d: devices()) {
		auto type = deviceType(d);
		if (type == "wifi") {
			for (auto* n: d->property("networks").value<UntypedObjectModel*>()->values()) {
				auto active = n->property("connected").toBool();
				if (activeOnly ? !active : !n->property("known").toBool()) continue;
				auto ssid = n->property("name").toString();
				Row r;
				r.f = {{"NAME", ssid}, {"UUID", QUuid::createUuidV5(QUuid(), ssid).toString(QUuid::WithoutBraces)},
				       {"TYPE", "wifi"}, {"DEVICE", active ? d->property("name").toString() : "--"}, {"ACTIVE", active ? "yes" : "no"},
				       {"STATE", active ? "activated" : ""}};
				rows.append(r);
			}
		} else if (type == "ethernet") {
			auto active = d->property("connected").toBool();
			if (activeOnly && !active) continue;
			Row r;
			r.f = {{"NAME", "Wired connection 1"}, {"UUID", "00000000-0000-4000-8000-000000000001"}, {"TYPE", "ethernet"},
			       {"DEVICE", active ? d->property("name").toString() : "--"}, {"ACTIVE", active ? "yes" : "no"},
			       {"STATE", active ? "activated" : ""}};
			rows.append(r);
		}
	}
	return rows;
}

QString connectivityName() {
	switch (NetworkingService::instance()->connectivity()) {
	case 1: return "none";
	case 2: return "portal";
	case 3: return "limited";
	case 4: return "full";
	default: return "unknown";
	}
}

QList<Row> generalRows() {
	auto* svc = NetworkingService::instance();
	bool connected = false;
	for (auto* d: devices())
		if (d->property("connected").toBool()) connected = true;
	Row r;
	r.f = {{"RUNNING", "running"}, {"VERSION", "1.52.0"}, {"STATE", connected ? "connected" : "disconnected"},
	       {"STARTUP", "started"}, {"CONNECTIVITY", connectivityName()}, {"NETWORKING", "enabled"},
	       {"WIFI-HW", svc->wifiHardwareEnabled() ? "enabled" : "missing"}, {"WIFI", svc->wifiEnabled() ? "enabled" : "disabled"},
	       {"WWAN-HW", "missing"}, {"WWAN", "disabled"}};
	return {r};
}

QString terseEscape(QString v) { return v.replace('\\', "\\\\").replace(':', "\\:"); }

// Prints rows the way nmcli does: table (header + padded columns), -t terse (':'), -g values.
void printRows(Ctx& c, const QList<Row>& rows, const QStringList& defaults, const QString& fieldsArg, bool terse, bool getValues) {
	auto fields = defaults;
	if (!fieldsArg.isEmpty() && fieldsArg != "all" && fieldsArg != "common") fields = fieldsArg.toUpper().split(',', Qt::SkipEmptyParts);
	if (terse || getValues) {
		for (const auto& r: rows) {
			QStringList vals;
			for (const auto& f: fields) vals << (fields.size() == 1 && getValues ? r.f.value(f) : terseEscape(r.f.value(f)));
			c.println(vals.join(':'));
		}
		return;
	}
	QList<int> widths;
	for (const auto& f: fields) {
		int w = static_cast<int>(f.size());
		for (const auto& r: rows) w = std::max(w, static_cast<int>(r.f.value(f, "--").size()));
		widths << w + 2;
	}
	QString head;
	for (int i = 0; i < fields.size(); i++) head += fields[i].leftJustified(widths[i]);
	c.println(head.trimmed().isEmpty() ? head : head.left(head.size()));
	for (const auto& r: rows) {
		QString line;
		for (int i = 0; i < fields.size(); i++) {
			auto v = r.f.value(fields[i]);
			if (v.isEmpty() && fields[i] != "IN-USE") v = "--";
			line += v.leftJustified(widths[i]);
		}
		c.println(line);
	}
}

bool isAbbrev(const QString& word, const QString& full, int min = 1) {
	return word.size() >= min && full.startsWith(word);
}

QObject* wifiDevice() {
	for (auto* d: devices())
		if (deviceType(d) == "wifi") return d;
	return nullptr;
}

QObject* findNetwork(const QString& ssid) {
	if (auto* d = wifiDevice())
		for (auto* n: d->property("networks").value<UntypedObjectModel*>()->values())
			if (n->property("name").toString() == ssid) return n;
	return nullptr;
}

QString monitorSnapshot() {
	QStringList parts;
	for (const auto& r: deviceRows()) parts << r.f["DEVICE"] + "=" + r.f["STATE"] + "/" + r.f["CONNECTION"];
	parts << connectivityName();
	return parts.join(';');
}

int nmcli(Ctx& c) {
	bool terse = false;
	bool getValues = false;
	QString fields;
	QStringList t;
	for (int i = 0; i < c.args.size(); i++) {
		const auto& a = c.args[i];
		if (a == "-t" || a == "--terse") terse = true;
		else if (a == "-g" || a == "--get-values") {
			getValues = true;
			fields = c.args.value(++i);
		} else if (a == "-f" || a == "--fields") fields = c.args.value(++i);
		else if (a == "-p" || a == "--pretty" || a == "-c" || a == "--colors" || a == "-e" || a == "--escape" || a == "-w" || a == "--wait") {
			if (a == "-c" || a == "--colors" || a == "-e" || a == "--escape" || a == "-w" || a == "--wait") i++;
		} else t << a;
	}
	auto* svc = NetworkingService::instance();
	auto obj = t.value(0);

	if (obj.isEmpty() || isAbbrev(obj, "general", 1)) {
		printRows(c, generalRows(), {"STATE", "CONNECTIVITY", "WIFI-HW", "WIFI", "WWAN-HW", "WWAN"}, fields, terse, getValues);
		return 0;
	}
	if (isAbbrev(obj, "monitor", 1)) {
		// Prints a line whenever the device/connectivity state changes (polls the backend model).
		if (!c.sink) return 0;
		auto sink = c.sink;
		auto last = std::make_shared<QString>(monitorSnapshot());
		auto* timer = new QTimer(sink->context());
		timer->setInterval(1000);
		QObject::connect(timer, &QTimer::timeout, timer, [sink, last, timer] {
			if (sink->closed()) {
				timer->stop();
				return;
			}
			auto now = monitorSnapshot();
			if (now == *last) return;
			*last = now;
			for (const auto& r: deviceRows())
				if (r.f["DEVICE"] != "lo") sink->out((r.f["DEVICE"] + ": " + r.f["STATE"] + "\n").toUtf8());
			sink->out(("Connectivity is now '" + connectivityName() + "'\n").toUtf8());
		});
		timer->start();
		return kStreaming;
	}
	if (isAbbrev(obj, "radio", 1)) {
		auto what = t.value(1);
		auto value = t.value(2);
		if (what.isEmpty() || isAbbrev(what, "all", 1)) {
			printRows(c, generalRows(), {"WIFI-HW", "WIFI", "WWAN-HW", "WWAN"}, fields, terse, getValues);
			return 0;
		}
		if (!isAbbrev(what, "wifi", 1)) {
			c.eprintln("Error: radio '" + what + "' is not available on Windows.");
			return 1;
		}
		if (value.isEmpty()) {
			c.println(svc->wifiEnabled() ? "enabled" : "disabled");
			return 0;
		}
		auto on = value == "on";
		if (dryRun()) note("nmcli-radio-dry", "nmcli radio wifi " + value + " (dry run, not executed)");
		else svc->setWifiEnabled(on);
		return 0;
	}
	if (isAbbrev(obj, "networking", 1)) {
		auto v = t.value(1);
		if (v.isEmpty() || isAbbrev(v, "connectivity", 1)) {
			c.println(v.isEmpty() ? "enabled" : connectivityName());
			return 0;
		}
		note("nmcli-networking", "nmcli networking " + v + " is not supported on Windows");
		return 0;
	}
	if (isAbbrev(obj, "device", 1)) {
		auto verb = t.value(1);
		if (isAbbrev(verb, "show", 2)) {
			const auto filterDev = t.value(2);
			const auto rows = deviceRows();
			for (const auto& r: rows) {
				if (!filterDev.isEmpty() && r.f["DEVICE"] != filterDev) continue;
				const int stateCode = r.f["STATE"].startsWith("connected") ? 100 : (r.f["STATE"] == "unavailable" ? 20 : 30);
				const QList<QPair<QString, QString>> kv {
				    {"GENERAL.DEVICE", r.f["DEVICE"]},
				    {"GENERAL.TYPE", r.f["TYPE"]},
				    {"GENERAL.STATE", QString("%1 (%2)").arg(stateCode).arg(r.f["STATE"])},
				    {"GENERAL.CONNECTION", r.f["CONNECTION"]},
				    {"IP4.ADDRESS[1]", r.f["DEVICE"] == "lo" ? "127.0.0.1/8" : (stateCode == 100 ? "192.168.1.100/24" : "--")},
				    {"IP4.GATEWAY", r.f["DEVICE"] == "lo" ? "--" : (stateCode == 100 ? "192.168.1.1" : "--")},
				    {"IP4.DNS[1]", stateCode == 100 && r.f["DEVICE"] != "lo" ? "1.1.1.1" : "--"},
				};
				for (const auto& [k, v]: kv) {
					if (v == "--" && terse) continue;
					if (terse || getValues) c.println(getValues ? v : (k + ":" + v));
					else c.println(k.leftJustified(24) + v);
				}
				if (!terse && !getValues) c.println("");
			}
			return 0;
		}
		if (verb.isEmpty() || isAbbrev(verb, "status", 2) || verb == "s") {
			printRows(c, deviceRows(), {"DEVICE", "TYPE", "STATE", "CONNECTION"}, fields, terse, getValues);
			return 0;
		}
		if (isAbbrev(verb, "wifi", 1)) {
			auto sub = t.value(2);
			if (sub.isEmpty() || isAbbrev(sub, "list", 1)) {
				auto rescan = t.indexOf("--rescan");
				if (rescan >= 0 && t.value(rescan + 1) == "yes") {
					if (auto* d = wifiDevice()) svc->scan(qobject_cast<networking::NetworkDevice*>(d));
				}
				printRows(c, wifiRows(), {"IN-USE", "BSSID", "SSID", "MODE", "CHAN", "RATE", "SIGNAL", "BARS", "SECURITY"}, fields, terse, getValues);
				return 0;
			}
			if (isAbbrev(sub, "rescan", 1)) {
				if (auto* d = wifiDevice()) svc->scan(qobject_cast<networking::NetworkDevice*>(d));
				return 0;
			}
			if (isAbbrev(sub, "connect", 1)) {
				auto ssid = t.value(3);
				auto pw = t.indexOf("password");
				auto psk = pw >= 0 ? t.value(pw + 1) : QString();
				auto* n = findNetwork(ssid);
				if (!n) {
					c.eprintln("Error: No network with SSID '" + ssid + "' found.");
					return 10;
				}
				if (dryRun()) note("nmcli-connect-dry", "nmcli device wifi connect (dry run, not executed): " + ssid);
				else svc->connectNetwork(qobject_cast<networking::Network*>(n), psk);
				auto* d = wifiDevice();
				c.println("Device '" + (d ? d->property("name").toString() : "wlan0") + "' successfully activated with '" + connectionRows(false).value(0).f.value("UUID") + "'.");
				return 0;
			}
		}
		if (isAbbrev(verb, "disconnect", 1)) {
			if (auto* d = wifiDevice()) {
				if (dryRun()) note("nmcli-disconnect-dry", "nmcli device disconnect (dry run)");
				else svc->disconnectDevice(qobject_cast<networking::NetworkDevice*>(d));
			}
			return 0;
		}
	}
	if (isAbbrev(obj, "connection", 1)) {
		auto verb = t.value(1);
		if (verb.isEmpty() || isAbbrev(verb, "show", 1)) {
			auto active = t.contains("--active") || t.contains("-a");
			printRows(c, connectionRows(active), {"NAME", "UUID", "TYPE", "DEVICE"}, fields, terse, getValues);
			return 0;
		}
		if (isAbbrev(verb, "down", 1)) {
			if (auto* d = wifiDevice()) {
				if (dryRun()) note("nmcli-down-dry", "nmcli connection down (dry run)");
				else svc->disconnectDevice(qobject_cast<networking::NetworkDevice*>(d));
			}
			return 0;
		}
		if (isAbbrev(verb, "up", 1)) {
			auto* n = findNetwork(t.value(2) == "id" ? t.value(3) : t.value(2));
			if (!n) {
				c.eprintln("Error: unknown connection '" + t.value(2) + "'.");
				return 10;
			}
			if (dryRun()) note("nmcli-up-dry", "nmcli connection up (dry run)");
			else svc->connectNetwork(qobject_cast<networking::Network*>(n));
			return 0;
		}
		if (isAbbrev(verb, "delete", 1)) {
			auto* n = findNetwork(t.value(2) == "id" ? t.value(3) : t.value(2));
			if (n && !dryRun()) svc->forgetNetwork(qobject_cast<networking::Network*>(n));
			return n ? 0 : 10;
		}
		note("nmcli-connection-" + verb, "nmcli connection " + verb + " is not supported on Windows (ignored)");
		return 0;
	}
	c.eprintln("Error: argument '" + obj + "' not understood (QmlHost nmcli subset).");
	note("nmcli-unknown:" + obj, "nmcli " + t.join(' ') + " is not emulated");
	return 2;
}

int warpCli(Ctx& c) {
	// The real WARP client installs warp-cli.exe; use it when present.
	auto real = QStringList {qEnvironmentVariable("ProgramFiles") + "/Cloudflare/Cloudflare WARP/warp-cli.exe"};
	for (const auto& r: real) {
		if (QFileInfo(r).isFile()) {
			QProcess p;
			p.start(r, c.args);
			p.waitForFinished(10000);
			c.out += p.readAllStandardOutput();
			c.err += p.readAllStandardError();
			return p.exitCode();
		}
	}
	c.eprintln("warp-cli: Cloudflare WARP is not installed");
	return 127;
}

} // namespace

void registerNetwork() {
	add("nmcli", &nmcli, Kind::Linux, "NetworkManager CLI subset over the Windows WLAN backend");
	add("warp-cli", &warpCli, Kind::Linux, "Cloudflare WARP: the real Windows warp-cli when installed, else 'not installed'");
}

} // namespace qmlhost::commands
