#include "notifysend.hpp"

#include <qfileinfo.h>
#include <qurl.h>

#include <windows.h>

#include "host/hostcommon.hpp"
#include "winrt_bridge.hpp"

namespace qmlhost::desktop {

namespace {
QString xmlEscape(QString s) {
	s.replace('&', "&amp;").replace('<', "&lt;").replace('>', "&gt;").replace('"', "&quot;").replace('\'', "&apos;");
	return s;
}

bool registeredAumid(const QString& aumid) {
	HKEY key = nullptr;
	auto sub = ("Software\\Classes\\AppUserModelId\\" + aumid).toStdWString();
	if (RegOpenKeyExW(HKEY_CURRENT_USER, sub.c_str(), 0, KEY_READ, &key) != ERROR_SUCCESS) return false;
	RegCloseKey(key);
	return true;
}
} // namespace

bool parseNotifySend(const QStringList& args, NotifySendArgs& out, QString* error) {
	QStringList positional;
	for (qsizetype i = 0; i < args.size(); i++) {
		auto a = args[i];
		QString inlineValue;
		bool hasInline = false;
		if (a.startsWith("--") && a.contains('=')) {
			inlineValue = a.section('=', 1);
			a = a.section('=', 0, 0);
			hasInline = true;
		}
		auto value = [&](QString* v) {
			if (hasInline) {
				*v = inlineValue;
				return true;
			}
			if (i + 1 >= args.size()) {
				if (error) *error = "missing value for " + a;
				return false;
			}
			*v = args[++i];
			return true;
		};
		QString v;
		if (a == "-u" || a == "--urgency") {
			if (!value(&v)) return false;
			v = v.toLower();
			if (v != "low" && v != "normal" && v != "critical") {
				if (error) *error = "unknown urgency " + v;
				return false;
			}
			out.urgency = v;
		} else if (a == "-t" || a == "--expire-time") {
			if (!value(&v)) return false;
			out.expireMs = v.toInt();
		} else if (a == "-a" || a == "--app-name") {
			if (!value(&out.appName)) return false;
		} else if (a == "-i" || a == "--icon") {
			if (!value(&out.icon)) return false;
		} else if (a == "-c" || a == "--category") {
			if (!value(&out.category)) return false;
		} else if (a == "-h" || a == "--hint") {
			if (!value(&v)) return false;
			out.hints.append(v);
		} else if (a == "-A" || a == "--action") {
			if (!value(&v)) return false;
			out.actions.append(v);
		} else if (a == "-r" || a == "--replace-id") {
			if (!value(&v)) return false;
			out.replaceId = v.toUInt();
		} else if (a == "-p" || a == "--print-id") {
			out.printId = true;
		} else if (a == "-e" || a == "--transient") {
			out.transient = true;
		} else if (a == "-w" || a == "--wait") {
			// Waiting for a close/action needs a COM activator; ignored.
		} else if (a == "-?" || a == "--help") {
			out.help = true;
		} else if (a == "--") {
			positional.append(args.mid(i + 1));
			break;
		} else if (a.startsWith('-') && a.size() > 1) {
			if (error) *error = "unknown option " + a;
			return false;
		} else {
			positional.append(args[i]);
		}
	}
	if (out.help) return true;
	if (positional.isEmpty()) {
		if (error) *error = "no summary specified";
		return false;
	}
	out.summary = positional.value(0);
	out.body = positional.mid(1).join(' ');
	return true;
}

QString notifySendToastXml(const NotifySendArgs& a) {
	QString attrs;
	if (a.urgency == "critical") attrs += " scenario=\"reminder\"";
	if (a.expireMs > 10000 || a.expireMs == 0 || a.urgency == "critical") attrs += " duration=\"long\"";
	QString xml = "<toast" + attrs + "><visual><binding template=\"ToastGeneric\">";
	xml += "<text>" + xmlEscape(a.summary) + "</text>";
	if (!a.body.isEmpty()) xml += "<text>" + xmlEscape(a.body) + "</text>";
	if (!a.appName.isEmpty()) xml += "<text placement=\"attribution\">" + xmlEscape(a.appName) + "</text>";
	if (!a.icon.isEmpty() && QFileInfo(a.icon).isFile())
		xml += "<image placement=\"appLogoOverride\" src=\"" + xmlEscape(QUrl::fromLocalFile(QFileInfo(a.icon).absoluteFilePath()).toString()) + "\"/>";
	xml += "</binding></visual>";
	if (!a.actions.isEmpty()) {
		xml += "<actions>";
		for (const auto& act: a.actions) {
			auto name = act.contains('=') ? act.section('=', 0, 0) : act;
			auto text = act.contains('=') ? act.section('=', 1) : act;
			xml += "<action content=\"" + xmlEscape(text) + "\" arguments=\"" + xmlEscape(name) + "\"/>";
		}
		xml += "</actions>";
	}
	if (a.urgency == "low") xml += "<audio silent=\"true\"/>";
	xml += "</toast>";
	return xml;
}

QString toastAumid() {
	auto env = qEnvironmentVariable("QMLHOST_TOAST_AUMID");
	if (!env.isEmpty()) return env;
	if (registeredAumid("DesktopStudio.QmlHost")) return "DesktopStudio.QmlHost";
	return {};
}

int notifySendMain(const QStringList& args) {
	NotifySendArgs a;
	QString error;
	if (!parseNotifySend(args, a, &error)) {
		printErr("notify-send: " + error);
		return 1;
	}
	if (a.help) {
		printOut("usage: notify-send [-u low|normal|critical] [-t ms] [-a app] [-i icon] [-p] [-r id] [-A action] <summary> [body]");
		return 0;
	}
	auto id = a.replaceId ? a.replaceId : static_cast<quint32>(GetTickCount64() & 0x7FFFFFFF);
	auto aumid = toastAumid();
	if (aumid.isEmpty()) {
		printErr("notify-send: no toast AppUserModelID is registered (set QMLHOST_TOAST_AUMID or register "
		         "HKCU\\Software\\Classes\\AppUserModelId\\DesktopStudio.QmlHost); not shown: " +
		         a.summary + (a.body.isEmpty() ? QString() : " - " + a.body));
	} else {
		std::wstring why;
		if (!winrt_bridge::showToast(aumid.toStdWString(), notifySendToastXml(a).toStdWString(), QString::number(id).toStdWString(), why))
			printErr("notify-send: toast failed for " + aumid + ": " + QString::fromStdWString(why));
	}
	if (a.printId) printOut(QString::number(id));
	return 0;
}

} // namespace qmlhost::desktop
