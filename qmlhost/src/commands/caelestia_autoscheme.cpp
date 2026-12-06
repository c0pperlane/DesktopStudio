// caelestia: dynamic colours from the wallpaper by default, following the Windows wallpaper.
// Behaviour and precedence: caelestia_auto.hpp.
#include <algorithm>

#include <qcoreapplication.h>
#include <qcryptographichash.h>
#include <qdatetime.h>
#include <qdir.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qfilesystemwatcher.h>
#include <qimagereader.h>
#include <qjsondocument.h>
#include <qjsonobject.h>
#include <qloggingcategory.h>
#include <qpointer.h>
#include <qtimer.h>
#include <qwineventnotifier.h>

#include <windows.h>
// windows.h first
#include <shlobj.h>
#include <shobjidl.h>

#include "caelestia_auto.hpp"
#include "commands.hpp"

Q_LOGGING_CATEGORY(logAutoScheme, "qmlhost.caelestia.autoscheme", QtInfoMsg)

namespace qmlhost::commands::caelestia_auto {

namespace {

QJsonObject readJsonFile(const QString& path) {
	QFile f(path);
	if (!f.open(QFile::ReadOnly)) return {};
	return QJsonDocument::fromJson(f.readAll()).object();
}

bool writeJsonFile(const QString& path, const QJsonObject& o) {
	QDir().mkpath(QFileInfo(path).absolutePath());
	QFile f(path);
	if (!f.open(QFile::WriteOnly | QFile::Truncate)) return false;
	f.write(QJsonDocument(o).toJson(QJsonDocument::Indented));
	return true;
}

QStringList imageSuffixes() { return {"jpg", "jpeg", "png", "webp", "bmp", "tif", "tiff", "gif"}; }

QString knownFolderPath(REFKNOWNFOLDERID id) {
	PWSTR path = nullptr;
	QString out;
	if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &path))) out = QDir::fromNativeSeparators(QString::fromWCharArray(path));
	CoTaskMemFree(path);
	return out;
}

QString transcodedPath() {
	auto appData = knownFolderPath(FOLDERID_RoamingAppData);
	return appData.isEmpty() ? QString() : appData + "/Microsoft/Windows/Themes/TranscodedWallpaper";
}

QString fileStamp(const QString& path) {
	QFileInfo fi(path);
	if (!fi.exists()) return {};
	return QString("%1:%2").arg(fi.size()).arg(fi.lastModified().toMSecsSinceEpoch());
}

// ---- watcher ---------------------------------------------------------------------------------
class Watcher;
Watcher* gWatcher = nullptr; // NOLINT (GUI thread)

LRESULT CALLBACK watcherProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

class Watcher: public QObject {
public:
	explicit Watcher(Options o): QObject(QCoreApplication::instance()), opts(std::move(o)) {
		this->debounce.setSingleShot(true);
		this->debounce.setInterval(1500);
		QObject::connect(&this->debounce, &QTimer::timeout, this, [this] { this->check(); });
		auto initial = this->source();
		this->lastSignature = initial.signature;
		if (!this->opts.watch) return;

		// WM_SETTINGCHANGE is broadcast to top-level windows only (not message-only ones).
		WNDCLASSW wc {};
		wc.lpfnWndProc = watcherProc;
		wc.hInstance = GetModuleHandleW(nullptr);
		wc.lpszClassName = L"QmlHostWallpaperWatch";
		RegisterClassW(&wc);
		this->hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, wc.hInstance, nullptr);

		// HKCU\Control Panel\Desktop (WallPaper, slideshow and Spotlight update it).
		if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", 0, KEY_NOTIFY | KEY_READ, &this->key) == ERROR_SUCCESS) {
			this->regEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
			this->armRegistry();
			this->notifier = new QWinEventNotifier(this->regEvent, this);
			QObject::connect(this->notifier, &QWinEventNotifier::activated, this, [this] {
				this->armRegistry();
				this->kick();
			});
		}

		// TranscodedWallpaper is rewritten in place for every new picture.
		auto themes = QFileInfo(transcodedPath()).absolutePath();
		if (QFileInfo(themes).isDir()) this->fs.addPath(themes);
		QObject::connect(&this->fs, &QFileSystemWatcher::directoryChanged, this, [this] { this->kick(); });

		this->poll.setInterval(60000);
		QObject::connect(&this->poll, &QTimer::timeout, this, [this] { this->check(); });
		this->poll.start();
	}

	~Watcher() override {
		if (this->hwnd) DestroyWindow(this->hwnd);
		if (this->key) RegCloseKey(this->key);
		delete this->notifier;
		this->notifier = nullptr;
		if (this->regEvent) CloseHandle(this->regEvent);
		if (gWatcher == this) gWatcher = nullptr;
	}

	void kick() { this->debounce.start(); }

	// Adopts the Windows wallpaper when it changed (and caelestia follows Windows).
	bool check() {
		auto w = this->source();
		if (w.signature == this->lastSignature) return false;
		this->lastSignature = w.signature;
		if (!followsWindowsWallpaper()) {
			qCInfo(logAutoScheme) << "Windows wallpaper changed; caelestia does not follow it (setWindowsWallpaper/syncWindowsWallpaper off)";
			return false;
		}
		auto file = usableWallpaperFile(w, this->cacheDir());
		if (file.isEmpty()) return false; // solid colour
		auto current = wallpaperPath();
		if (!current.isEmpty() && QFileInfo(current).absoluteFilePath().compare(QFileInfo(file).absoluteFilePath(), Qt::CaseInsensitive) == 0)
			return false; // our own push (caelestia's picker set it on Windows)
		QString err;
		if (!adoptWallpaper(file, &err)) {
			qCInfo(logAutoScheme) << "could not adopt the Windows wallpaper:" << err;
			return false;
		}
		this->adopted++;
		qCInfo(logAutoScheme).noquote() << "adopted the Windows wallpaper" << QDir::toNativeSeparators(file) << "scheme" << schemeName();
		return true;
	}

	WindowsWallpaper source() const { return this->opts.source ? this->opts.source() : windowsWallpaper(); }
	QString cacheDir() const { return this->opts.home + "/.cache/qmlhost/windows-wallpaper"; }

	Options opts;
	HWND hwnd = nullptr;
	int adopted = 0;

private:
	void armRegistry() {
		if (this->key && this->regEvent) RegNotifyChangeKeyValue(this->key, FALSE, REG_NOTIFY_CHANGE_LAST_SET, this->regEvent, TRUE);
	}

	QString lastSignature;
	QTimer debounce;
	QTimer poll;
	QFileSystemWatcher fs;
	HKEY key = nullptr;
	HANDLE regEvent = nullptr;
	QWinEventNotifier* notifier = nullptr;
};

LRESULT CALLBACK watcherProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
	if (msg == WM_SETTINGCHANGE && wp == SPI_SETDESKWALLPAPER && gWatcher) gWatcher->kick();
	return DefWindowProcW(hwnd, msg, wp, lp);
}

bool optedOut(const Options& o) {
	if (qEnvironmentVariable("QMLHOST_AUTO_SCHEME") == "0") return true;
	if (o.shellDir.isEmpty()) return false;
	auto manifest = readJsonFile(o.shellDir + "/shell.json");
	return manifest.value("autoScheme").isBool() && !manifest.value("autoScheme").toBool();
}

} // namespace

bool isCaelestiaConfig(const QString& configDir) {
	if (!QFileInfo::exists(configDir + "/services/Hypr.qml") || !QFileInfo::exists(configDir + "/modules/drawers/Drawers.qml")) return false;
	QFile f(configDir + "/shell.qml");
	return f.open(QFile::ReadOnly) && f.readAll().contains("import Caelestia.Config");
}

WindowsWallpaper windowsWallpaper() {
	WindowsWallpaper w;
	auto hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
	IDesktopWallpaper* dw = nullptr;
	if (SUCCEEDED(CoCreateInstance(CLSID_DesktopWallpaper, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&dw))) && dw) {
		LPWSTR path = nullptr;
		// All monitors share one picture in the common case; else the first monitor's.
		if (FAILED(dw->GetWallpaper(nullptr, &path)) || !path || !*path) {
			if (path) CoTaskMemFree(path);
			path = nullptr;
			LPWSTR monitor = nullptr;
			if (SUCCEEDED(dw->GetMonitorDevicePathAt(0, &monitor)) && monitor) {
				dw->GetWallpaper(monitor, &path);
				CoTaskMemFree(monitor);
			}
		}
		if (path) {
			w.path = QDir::fromNativeSeparators(QString::fromWCharArray(path));
			CoTaskMemFree(path);
		}
		dw->Release();
	}
	if (SUCCEEDED(hrInit)) CoUninitialize();
	if (w.path.isEmpty()) {
		wchar_t buf[MAX_PATH * 2] = {};
		if (SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH * 2, buf, 0)) w.path = QDir::fromNativeSeparators(QString::fromWCharArray(buf));
	}
	auto t = transcodedPath();
	if (QFileInfo::exists(t)) w.transcoded = t;
	w.signature = w.path + "|" + fileStamp(w.path) + "|" + fileStamp(w.transcoded);
	return w;
}

QString usableWallpaperFile(const WindowsWallpaper& w, const QString& cacheDir) {
	if (!w.path.isEmpty() && QFileInfo(w.path).isFile() && imageSuffixes().contains(QFileInfo(w.path).suffix().toLower()) &&
	    !QImageReader(w.path).format().isEmpty())
		return QDir::fromNativeSeparators(QFileInfo(w.path).absoluteFilePath());
	// Spotlight / slideshow / a picture Windows only kept transcoded: copy it under its hash.
	auto src = w.transcoded;
	if (src.isEmpty() && !w.path.isEmpty() && QFileInfo(w.path).isFile()) src = w.path; // extensionless file
	if (src.isEmpty()) return {};
	QFile f(src);
	if (!f.open(QFile::ReadOnly)) return {};
	auto data = f.readAll();
	f.close();
	auto format = QImageReader(src).format();
	if (format.isEmpty() || data.isEmpty()) return {};
	auto hash = QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex().left(16));
	auto ext = QString::fromLatin1(format).toLower();
	if (ext == "jpeg") ext = "jpg";
	QDir().mkpath(cacheDir);
	auto out = cacheDir + "/" + hash + "." + ext;
	if (!QFileInfo::exists(out)) {
		QFile o(out);
		if (!o.open(QFile::WriteOnly)) return {};
		o.write(data);
	}
	// Keep the newest three copies.
	auto old = QDir(cacheDir).entryInfoList(QDir::Files, QDir::Time);
	for (int i = 3; i < old.size(); i++)
		if (old[i].absoluteFilePath() != QFileInfo(out).absoluteFilePath()) QFile::remove(old[i].absoluteFilePath());
	return QDir::fromNativeSeparators(QFileInfo(out).absoluteFilePath());
}

bool install(const Options& o) {
	if (!isCaelestiaConfig(o.configDir) || optedOut(o)) return false;
	if (gWatcher) return true;

	// 1. A wallpaper to show: the Windows one when caelestia has none of its own yet.
	if (!wallpaperChosen(o.configDir)) {
		auto w = o.source ? o.source() : windowsWallpaper();
		auto file = usableWallpaperFile(w, o.home + "/.cache/qmlhost/windows-wallpaper");
		QString err;
		if (file.isEmpty()) qCInfo(logAutoScheme) << "no Windows wallpaper image (solid colour?); caelestia keeps its own";
		else if (!adoptWallpaper(file, &err)) qCInfo(logAutoScheme) << "could not adopt the Windows wallpaper:" << err;
		else qCInfo(logAutoScheme).noquote() << "showing the Windows wallpaper" << QDir::toNativeSeparators(file);
	}

	// 2. Dynamic scheme by default (once per home), unless the Desktop Studio palette owns it.
	if (!o.usePalette) {
		auto marker = o.home + "/.local/state/qmlhost/auto-scheme.json";
		auto m = readJsonFile(marker);
		bool first = !m.value("dynamicDefaultApplied").toBool();
		bool switched = false;
		QString err;
		if (makeDynamic(first, &switched, &err)) {
			if (first) {
				m["dynamicDefaultApplied"] = true;
				m["appliedAt"] = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
				writeJsonFile(marker, m);
			}
			if (switched) qCInfo(logAutoScheme) << "caelestia scheme switched to dynamic (mode and variant kept)";
		} else {
			qCInfo(logAutoScheme) << "dynamic scheme not applied:" << err;
		}
	}

	// 3. Follow the Windows wallpaper.
	gWatcher = new Watcher(o);
	return true;
}

bool checkNowForTest() { return gWatcher && gWatcher->check(); }

bool pokeSettingChangeForTest() {
	if (!gWatcher || !gWatcher->hwnd) return false;
	SendMessageW(gWatcher->hwnd, WM_SETTINGCHANGE, SPI_SETDESKWALLPAPER, 0);
	return true;
}

int adoptedCountForTest() { return gWatcher ? gWatcher->adopted : -1; }

void uninstallForTest() {
	delete gWatcher;
	gWatcher = nullptr;
}

} // namespace qmlhost::commands::caelestia_auto
