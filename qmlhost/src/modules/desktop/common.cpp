#include "common.hpp"

#include <qcoreapplication.h>
#include <qdir.h>
#include <qfileinfo.h>
#include <qlist.h>
#include <qpointer.h>
#include <qmutex.h>
#include <qset.h>

#include <windows.h>

#include "modules/support/stubhost.hpp"

Q_LOGGING_CATEGORY(logDesktop, "qmlhost.desktop", QtInfoMsg);

namespace qmlhost::desktop {

namespace {
QMutex gMutex;         // NOLINT
QSet<QString> gOnce;   // NOLINT

bool first(const QString& key) {
	QMutexLocker lock(&gMutex);
	if (gOnce.contains(key)) return false;
	gOnce.insert(key);
	return true;
}
} // namespace

void logOnce(const QString& key, const QString& message) {
	if (first(key)) qCInfo(logDesktop).noquote() << message;
}

void warnOnce(const QString& key, const QString& message) {
	if (first(key)) qCWarning(logDesktop).noquote() << message;
}

bool fakeData() { return stubConfig().fakeData; }
bool renderMode() { return stubConfig().renderMode; }

QString homeDir() {
	auto home = qEnvironmentVariable("HOME");
	if (home.isEmpty()) home = QDir::homePath();
	return QDir::fromNativeSeparators(home);
}

unsigned long windowsBuild() {
	static unsigned long build = [] {
		using RtlGetVersionFn = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
		RTL_OSVERSIONINFOW info {};
		info.dwOSVersionInfoSize = sizeof(info);
		auto* ntdll = GetModuleHandleW(L"ntdll.dll");
		auto fn = ntdll ? reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion")) : nullptr;
		if (fn && fn(&info) == 0) return static_cast<unsigned long>(info.dwBuildNumber);
		return 0UL;
	}();
	return build;
}

QString hwndAddress(quintptr hwnd) { return QString::number(static_cast<qulonglong>(hwnd), 16); }

quintptr parseAddress(QString text) {
	text = text.trimmed();
	if (text.startsWith("address:")) text = text.mid(8);
	if (text.startsWith("0x", Qt::CaseInsensitive)) text = text.mid(2);
	bool ok = false;
	auto v = text.toULongLong(&ok, 16);
	return ok ? static_cast<quintptr>(v) : 0;
}

bool isDesktopStudioExe(const QString& exePathIn, const QString& hostDir) {
	if (exePathIn.isEmpty()) return false;
	auto exePath = QDir::fromNativeSeparators(exePathIn);
	auto dir = QFileInfo(exePath).absolutePath();
	auto base = QFileInfo(exePath).completeBaseName().toLower();
	if (!hostDir.isEmpty()) {
		auto host = QDir::cleanPath(QDir::fromNativeSeparators(hostDir));
		auto bin = QFileInfo(host).absolutePath();
		if (dir.compare(host, Qt::CaseInsensitive) == 0) return true;
		if (dir.compare(bin, Qt::CaseInsensitive) == 0) return true;
	}
	static const QStringList names {
	    "studio", "runtime", "panels", "media", "addons", "lidfold",
	    "safestart", "shellsettings", "qmlhost", "qmlhostcore", "ds-shim"
	};
	return names.contains(base) && exePath.contains("DesktopStudio", Qt::CaseInsensitive);
}

std::function<QObject*(quintptr)>& waylandToplevelLookup() {
	static std::function<QObject*(quintptr)> fn; // NOLINT
	return fn;
}

std::function<QObject*(quintptr)>& hyprlandToplevelLookup() {
	static std::function<QObject*(quintptr)> fn; // NOLINT
	return fn;
}

std::function<bool(quintptr, TilingWindowState&)>& tilingState() {
	static std::function<bool(quintptr, TilingWindowState&)> fn; // NOLINT
	return fn;
}

std::function<int(const QString&, const QString&)>& tilingDispatch() {
	static std::function<int(const QString&, const QString&)> fn; // NOLINT
	return fn;
}

namespace {
struct ShutdownEntry {
	QPointer<QObject> context;
	std::function<void()> fn;
};
QList<ShutdownEntry>& shutdownList() {
	static QList<ShutdownEntry> list;
	return list;
}
void runShutdown() {
	auto list = std::move(shutdownList());
	shutdownList().clear();
	for (auto& e: list)
		if (e.context && e.fn) e.fn();
}
} // namespace

void onShutdown(QObject* context, std::function<void()> fn) {
	static bool hooked = false;
	if (!hooked && QCoreApplication::instance()) {
		hooked = true;
		QObject::connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, &runShutdown);
		qAddPostRoutine(&runShutdown);
	}
	shutdownList().append({context, std::move(fn)});
}

} // namespace qmlhost::desktop
