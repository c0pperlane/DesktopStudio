// Windows applications for Quickshell's DesktopEntries and the icon provider.
//
// Apps come from the shell's AppsFolder (FOLDERID_AppsFolder, enumerated through IShellItem),
// which lists both Start menu shortcuts (.lnk) and packaged (UWP/MSIX) apps, i.e. what the Start
// menu's "All apps" shows. Each becomes a DesktopEntry:
//   id / icon / startupClass: lower-case exe base name for desktop apps ("firefox", "code"), which
//     is also the Hyprland toplevel `class` QmlHost reports, so DesktopEntries.byId(class),
//     heuristicLookup(class) and Quickshell.iconPath(class) find the app of a window;
//     packaged apps use the package family name without the publisher hash
//     ("microsoft.windowscalculator").
//   command: ["xdg-open", "shell:AppsFolder\<parsing name>"]: the xdg-open shim ShellExecutes it
//     (never executed under --render / tests: dryRun()).
// Icons: Quickshell.iconPath(<id or exe name>) -> image://icon/<name> -> IShellItemImageFactory on
// the app, or the file's shell icon when the name is an existing path.
#include <qcache.h>
#include <qcolor.h>
#include <qdir.h>
#include <qelapsedtimer.h>
#include <qfileinfo.h>
#include <qhash.h>
#include <qimage.h>
#include <qloggingcategory.h>
#include <qmutex.h>
#include <qpainter.h>
#include <qpainterpath.h>
#include <qregularexpression.h>
#include <qset.h>
#include <qurl.h>

#include <windows.h>
// windows.h first
#include <knownfolders.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>

#include "core/desktopentry.hpp"
#include "core/dshooks.hpp"
#include "modules/desktop/launchfollow.hpp"

Q_LOGGING_CATEGORY(logApps, "qmlhost.apps", QtInfoMsg);

namespace qmlhost::apps {

namespace {

struct App {
	QString id;
	QString name;
	QString parsing; // AppsFolder parsing name: AUMID or (known-folder) path
	QString exe;     // lower-case exe base name ("" for packaged apps)
	QString target;  // full target path when known
	QString description;
	QStringList categories;
};

struct ComScope {
	ComScope() { this->ok = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE)); }
	~ComScope() {
		if (this->ok) CoUninitialize();
	}
	ComScope(const ComScope&) = delete;
	ComScope& operator=(const ComScope&) = delete;
	bool ok = false;
};

// PKEY_Link_TargetParsingPath & PKEY_Link_Arguments (propkey.h).
constexpr PROPERTYKEY kLinkTargetParsingPath {{0xB9B4B3FC, 0x2B51, 0x4A42, {0xB5, 0xD8, 0x32, 0x41, 0x46, 0xAF, 0xCF, 0x25}}, 2};
constexpr PROPERTYKEY kLinkArguments {{0x436F2667, 0x14E2, 0x4FEB, {0xB3, 0x0A, 0x14, 0x6C, 0x53, 0xB5, 0xB6, 0x74}}, 100};

QString propString(IShellItem2* item, const PROPERTYKEY& key) {
	LPWSTR value = nullptr;
	QString out;
	if (SUCCEEDED(item->GetString(key, &value)) && value) {
		out = QString::fromWCharArray(value);
		CoTaskMemFree(value);
	}
	return out;
}

// The exe's FileDescription (version resource) when it adds something to the display name.
QString fileDescription(const QString& exe, const QString& name) {
	auto w = QDir::toNativeSeparators(exe).toStdWString();
	DWORD handle = 0;
	auto size = GetFileVersionInfoSizeW(w.c_str(), &handle);
	if (size == 0) return {};
	QByteArray data(static_cast<int>(size), 0);
	if (!GetFileVersionInfoW(w.c_str(), 0, size, data.data())) return {};
	struct Lang {
		WORD lang;
		WORD codepage;
	}* langs = nullptr;
	UINT len = 0;
	if (!VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&langs), &len) || len < sizeof(Lang)) return {};
	wchar_t key[64];
	swprintf_s(key, L"\\StringFileInfo\\%04x%04x\\FileDescription", langs[0].lang, langs[0].codepage);
	wchar_t* value = nullptr;
	if (!VerQueryValueW(data.data(), key, reinterpret_cast<void**>(&value), &len) || len == 0) return {};
	auto desc = QString::fromWCharArray(value).trimmed();
	if (desc.compare(name, Qt::CaseInsensitive) == 0 || desc.endsWith(".exe", Qt::CaseInsensitive)) return {};
	return desc;
}

QStringList guessCategories(const QString& id, const QString& name) {
	auto s = (id + " " + name).toLower();
	auto has = [&](std::initializer_list<const char*> words) {
		for (const auto* w: words)
			if (s.contains(QLatin1String(w))) return true;
		return false;
	};
	if (has({"firefox", "chrome", "msedge", "edge", "brave", "opera", "vivaldi", "zen", "browser", "librewolf"})) return {"Network", "WebBrowser"};
	if (has({"terminal", "wezterm", "alacritty", "kitty", "powershell", "cmd", "windowsterminal", "wt"})) return {"System", "TerminalEmulator"};
	if (has({"code", "visual studio", "devenv", "zed", "idea", "pycharm", "rider", "clion", "sublime", "notepad++", "vim"})) return {"Development", "IDE"};
	if (has({"spotify", "music", "vlc", "mpv", "media player", "foobar", "itunes", "audacity"})) return {"AudioVideo", "Audio", "Player"};
	if (has({"discord", "telegram", "signal", "slack", "teams", "whatsapp", "thunderbird", "outlook", "mail"})) return {"Network", "Chat", "InstantMessaging"};
	if (has({"steam", "epic", "gog", "battle.net", "xbox", "game"})) return {"Game"};
	if (has({"explorer", "files", "file manager"})) return {"System", "FileManager"};
	if (has({"photoshop", "gimp", "krita", "paint", "inkscape", "blender", "figma", "photos"})) return {"Graphics"};
	if (has({"word", "excel", "powerpoint", "onenote", "libreoffice", "office", "obsidian", "notion"})) return {"Office"};
	if (has({"settings", "control panel", "task manager", "taskmgr"})) return {"Settings", "System"};
	return {"Utility"};
}

QList<App> enumerate() {
	QList<App> out;
	ComScope com;
	IShellItem* folder = nullptr;
	if (FAILED(SHGetKnownFolderItem(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&folder)))) return out;
	IEnumShellItems* items = nullptr;
	if (FAILED(folder->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&items)))) {
		folder->Release();
		return out;
	}
	QSet<QString> ids;
	IShellItem* item = nullptr;
	while (items->Next(1, &item, nullptr) == S_OK) {
		App app;
		LPWSTR str = nullptr;
		if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &str))) {
			app.name = QString::fromWCharArray(str);
			CoTaskMemFree(str);
		}
		if (SUCCEEDED(item->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &str))) {
			app.parsing = QString::fromWCharArray(str);
			CoTaskMemFree(str);
		}
		QString linkArgs;
		IShellItem2* item2 = nullptr;
		if (SUCCEEDED(item->QueryInterface(IID_PPV_ARGS(&item2)))) {
			app.target = propString(item2, kLinkTargetParsingPath);
			linkArgs = propString(item2, kLinkArguments);
			item2->Release();
		}
		item->Release();

		auto lowerName = app.name.toLower();
		if (app.name.isEmpty() || app.parsing.isEmpty()) continue;
		if (app.parsing.startsWith("http", Qt::CaseInsensitive) || lowerName.contains("uninstall")
		    || lowerName.startsWith("readme") || lowerName.contains("help and support"))
			continue;

		QString base;
		if (app.parsing.compare("Microsoft.Windows.Explorer", Qt::CaseInsensitive) == 0) {
			app.exe = "explorer";
			base = "explorer";
		} else if (app.target.endsWith(".exe", Qt::CaseInsensitive)) {
			app.exe = QFileInfo(app.target).completeBaseName().toLower();
			// Electron Squirrel shortcuts point at Update.exe --processStart RealApp.exe.
			if (app.exe == "update") {
				static const QRegularExpression procStartRe(R"(--processStart\s+\"?([^\s\"]+?)(?:\.exe)?\"?(?:\s|$))", QRegularExpression::CaseInsensitiveOption);
				if (auto m = procStartRe.match(linkArgs); m.hasMatch()) {
					app.exe = QFileInfo(m.captured(1)).completeBaseName().toLower();
				}
			}
			base = app.exe;
		} else if (app.target.endsWith(".cmd", Qt::CaseInsensitive) || app.target.endsWith(".bat", Qt::CaseInsensitive)) {
			app.exe = QFileInfo(app.target).completeBaseName().toLower();
			base = app.exe;
		} else if (app.parsing.endsWith(".exe", Qt::CaseInsensitive)) {
			app.exe = QFileInfo(QString(app.parsing).replace('\\', '/')).completeBaseName().toLower();
			base = app.exe;
		} else if (auto bang = app.parsing.indexOf('!'); bang > 0) {
			// Packaged: Family_hash!App -> family (lower-case). Same family, several apps: + app id.
			auto family = app.parsing.left(bang);
			if (auto us = family.lastIndexOf('_'); us > 0) family = family.left(us);
			base = family.toLower();
		} else {
			base = lowerName;
			base.replace(QRegularExpression("[^a-z0-9.+-]+"), "-");
		}
		auto id = base;
		for (int n = 2; ids.contains(id); n++) id = base + "-" + QString::number(n);
		ids.insert(id);
		app.id = id;
		app.categories = guessCategories(id, app.name);
		if (app.target.endsWith(".exe", Qt::CaseInsensitive)) app.description = fileDescription(app.target, app.name);
		out << app;
	}
	items->Release();
	folder->Release();
	return out;
}

QMutex gMutex;           // NOLINT
QList<App> gApps;        // NOLINT
QElapsedTimer gScanned;  // NOLINT
QHash<QString, int> gByName; // lower-case id / exe / name -> index

const QList<App>& apps() {
	// Called with gMutex held. AppsFolder enumeration takes ~0.1-0.5 s: cache for a minute.
	if (!gScanned.isValid() || gScanned.elapsed() > 60000) {
		QElapsedTimer t;
		t.start();
		gApps = enumerate();
		gByName.clear();
		for (int i = 0; i < gApps.size(); i++) {
			const auto& a = gApps[i];
			gByName.insert(a.id, i);
			if (!a.exe.isEmpty() && !gByName.contains(a.exe)) gByName.insert(a.exe, i);
			if (!gByName.contains(a.name.toLower())) gByName.insert(a.name.toLower(), i);
			// Packaged "microsoft.windowsterminal" is also found as "windowsterminal" (its exe name).
			if (auto dot = a.id.lastIndexOf('.'); a.exe.isEmpty() && dot > 0 && !gByName.contains(a.id.mid(dot + 1)))
				gByName.insert(a.id.mid(dot + 1), i);
		}
		// Generic names (sample data, Linux configs' fallbacks) -> the usual Windows app.
		static const QList<QPair<QString, QStringList>> aliases {
		    {"terminal", {"windowsterminal", "wt", "powershell", "cmd"}},
		    {"browser", {"msedge", "firefox", "chrome", "brave", "zen", "vivaldi", "opera", "librewolf", "floorp"}},
		    {"editor", {"code", "notepad++", "notepad"}},
		    {"text-editor", {"code", "notepad++", "notepad"}},
		    {"files", {"explorer", "file explorer"}},
		    {"file-manager", {"explorer", "file explorer"}},
		    {"org.gnome.nautilus", {"explorer", "file explorer"}},
		    {"nautilus", {"explorer", "file explorer"}},
		    {"thunar", {"explorer", "file explorer"}},
		    {"dolphin", {"explorer", "file explorer"}},
		    {"kitty", {"windowsterminal", "wt"}},
		    {"foot", {"windowsterminal", "wt"}},
		    {"settings", {"systemsettings", "windows.immersivecontrolpanel", "settings"}},
		};
		// "browser": the default http handler first.
		{
			wchar_t exe[MAX_PATH] = {};
			DWORD n = MAX_PATH;
			if (SUCCEEDED(AssocQueryStringW(ASSOCF_NONE, ASSOCSTR_EXECUTABLE, L"http", L"open", exe, &n))) {
				auto base = QFileInfo(QString::fromWCharArray(exe)).completeBaseName().toLower();
				if (auto it = gByName.constFind(base); it != gByName.constEnd() && !gByName.contains("browser"))
					gByName.insert("browser", it.value());
			}
		}
		for (const auto& [alias, targets]: aliases) {
			if (gByName.contains(alias)) continue;
			for (const auto& t: targets)
				if (auto it = gByName.constFind(t); it != gByName.constEnd()) {
					gByName.insert(alias, it.value());
					break;
				}
		}
		gScanned.start();
		qCInfo(logApps).noquote() << "indexed" << gApps.size() << "Windows apps (AppsFolder) in" << t.elapsed() << "ms";
	}
	return gApps;
}

QList<ParsedDesktopEntryData> desktopEntries() {
	QMutexLocker lock(&gMutex);
	QList<ParsedDesktopEntryData> out;
	QSet<QString> emittedIds;
	const auto& list = apps();
	for (const auto& a: list) {
		ParsedDesktopEntryData d;
		d.id = a.id;
		d.name = a.name;
		d.icon = a.id;
		d.startupClass = a.exe.isEmpty() ? a.id : a.exe;
		d.command = {"xdg-open", "shell:AppsFolder\\" + a.parsing};
		d.execString = "xdg-open \"shell:AppsFolder\\" + a.parsing + "\"";
		d.categories = a.categories;
		d.keywords = {a.exe.isEmpty() ? a.id : a.exe};
		d.comment = a.description;
		d.entries.insert("Type", "Application");
		emittedIds.insert(d.id.toLower());
		out << d;
	}
	// Hidden Linux desktop ID aliases (`noDisplay = true`) so `DesktopEntries.byId("org.kde.dolphin")`
	// and pinned dock/start-menu entries resolve cleanly without duplicating apps in launcher search.
	static const QStringList linuxPinnedAliases {
	    "org.kde.dolphin", "dolphin", "org.gnome.Nautilus", "nautilus", "thunar",
	    "kitty", "foot", "firefox",
	};
	for (const auto& aliasId: linuxPinnedAliases) {
		if (emittedIds.contains(aliasId.toLower())) continue;
		auto idx = gByName.value(aliasId.toLower(), -1);
		if (idx < 0 && aliasId.compare("firefox", Qt::CaseInsensitive) == 0) idx = gByName.value("browser", -1);
		if (idx < 0 || idx >= list.size()) continue;
		const auto& a = list[idx];
		ParsedDesktopEntryData d;
		d.id = aliasId;
		d.name = a.name;
		d.icon = a.id;
		d.startupClass = a.exe.isEmpty() ? a.id : a.exe;
		d.noDisplay = true;
		d.command = {"xdg-open", "shell:AppsFolder\\" + a.parsing};
		d.execString = "xdg-open \"shell:AppsFolder\\" + a.parsing + "\"";
		d.categories = a.categories;
		d.entries.insert("Type", "Application");
		d.entries.insert("NoDisplay", "true");
		emittedIds.insert(aliasId.toLower());
		out << d;
	}
	return out;
}

QImage shellItemImage(const std::wstring& parsing, int size, bool appsFolder) {
	ComScope com;
	IShellItemImageFactory* factory = nullptr;
	HRESULT hr;
	if (appsFolder) {
		auto path = L"shell:AppsFolder\\" + parsing;
		hr = SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&factory));
	} else {
		hr = SHCreateItemFromParsingName(parsing.c_str(), nullptr, IID_PPV_ARGS(&factory));
	}
	if (FAILED(hr) || !factory) return {};
	HBITMAP bmp = nullptr;
	auto px = std::max(16, std::min(size, 256));
	QImage image;
	if (SUCCEEDED(factory->GetImage(SIZE {px, px}, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &bmp)) && bmp) {
		// The shell hands back a DIB section whose row order varies per item (legacy .exe /
		// .msc icons are often bottom-up); read the bits ourselves and honour biHeight's sign
		// instead of trusting fromHBITMAP, which drew those icons upside down.
		DIBSECTION ds {};
		if (GetObjectW(bmp, sizeof(ds), &ds) == sizeof(ds) && ds.dsBm.bmBits && ds.dsBm.bmBitsPixel == 32) {
			int w = ds.dsBm.bmWidth;
			int h = std::abs(ds.dsBm.bmHeight);
			QImage raw(static_cast<const uchar*>(ds.dsBm.bmBits), w, h, ds.dsBm.bmWidthBytes, QImage::Format_ARGB32_Premultiplied);
			bool bottomUp = ds.dsBmih.biHeight > 0;
			image = bottomUp ? raw.flipped(Qt::Vertical) : raw.copy();
		} else {
			image = QImage::fromHBITMAP(bmp);
		}
		DeleteObject(bmp);
	}
	factory->Release();
	return image;
}

QCache<QString, QImage> gIcons(64 * 1024 * 1024 / 1024); // cost = KiB  NOLINT

int lookup(const QString& name) {
	auto key = name.toLower();
	if (key.endsWith(".desktop")) key.chop(8);
	if (key.endsWith(".exe")) key.chop(4);
	apps();
	if (auto it = gByName.constFind(key); it != gByName.constEnd()) return it.value();
	// Reverse-DNS app ids ("org.mozilla.firefox", "com.mitchellh.ghostty"): last component.
	if (auto dot = key.lastIndexOf('.'); dot > 0) {
		if (auto it = gByName.constFind(key.mid(dot + 1)); it != gByName.constEnd()) return it.value();
	}
	return -1;
}

QString normalizeIconRequest(const QString& raw) {
	auto s = raw.trimmed();
	if (auto q = s.indexOf('?'); q >= 0) s = s.left(q);
	if (s.startsWith("file:", Qt::CaseInsensitive)) {
		auto local = QUrl(s).toLocalFile();
		if (!local.isEmpty()) return local;
	}
	if (s.size() > 3 && s[0] == '/' && s[2] == ':') s = s.mid(1);
	return s;
}

bool isSynthesizedIconName(const QString& keyIn) {
	auto key = keyIn.toLower();
	if (key.endsWith("-symbolic")) return true;
	static const QSet<QString> builtins {
	    "image-missing", "image-x-generic", "dialog-information", "dialog-warning", "dialog-error",
	    "application-x-executable", "application-default-icon", "system-search", "edit-find",
	    "settings-configure", "preferences-system", "folder", "inode-directory", "utilities-terminal",
	    "audio-volume-high", "audio-volume-muted", "network-wireless", "start-here", "start-here-pressed",
	    "avatar-default", "user-info", "cmake-gui",
	};
	return builtins.contains(key);
}

QImage synthesizeVectorIcon(const QString& keyIn, int size) {
	const int px = std::clamp(size > 0 ? size : 48, 16, 256);
	QImage img(px, px, QImage::Format_ARGB32_Premultiplied);
	img.fill(Qt::transparent);
	QPainter p(&img);
	p.setRenderHint(QPainter::Antialiasing, true);
	const auto key = keyIn.toLower();
	const qreal m = px * 0.14;
	const QRectF box(m, m, px - 2 * m, px - 2 * m);

	if (key.startsWith("start-here")) {
		const qreal gap = std::max<qreal>(1.5, px * 0.06);
		const qreal half = (box.width() - gap) / 2.0;
		const QColor winBlue = key.contains("pressed") ? QColor("#4ea3ff") : QColor("#60cdff");
		p.setPen(Qt::NoPen);
		p.setBrush(winBlue);
		const qreal rad = std::max<qreal>(1.5, px * 0.05);
		p.drawRoundedRect(QRectF(box.left(), box.top(), half, half), rad, rad);
		p.drawRoundedRect(QRectF(box.left() + half + gap, box.top(), half, half), rad, rad);
		p.drawRoundedRect(QRectF(box.left(), box.top() + half + gap, half, half), rad, rad);
		p.drawRoundedRect(QRectF(box.left() + half + gap, box.top() + half + gap, half, half), rad, rad);
		return img;
	}

	QPen stroke(QColor(220, 224, 236, 235), std::max<qreal>(1.5, px * 0.075), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
	if (key.contains("folder") || key == "inode-directory") {
		p.setPen(Qt::NoPen);
		p.setBrush(QColor("#eab308"));
		p.drawRoundedRect(QRectF(box.left(), box.top() + box.height() * 0.16, box.width(), box.height() * 0.76), px * 0.1, px * 0.1);
		p.drawRoundedRect(QRectF(box.left(), box.top() + box.height() * 0.06, box.width() * 0.45, box.height() * 0.22), px * 0.06, px * 0.06);
		return img;
	}
	if (key.contains("search") || key.contains("find")) {
		p.setPen(stroke);
		p.setBrush(Qt::NoBrush);
		const qreal r = box.width() * 0.32;
		const QPointF c(box.left() + r + px * 0.04, box.top() + r + px * 0.04);
		p.drawEllipse(c, r, r);
		p.drawLine(QPointF(c.x() + r * 0.72, c.y() + r * 0.72), QPointF(box.right() - px * 0.04, box.bottom() - px * 0.04));
		return img;
	}
	if (key.contains("dialog-information") || key.contains("info")) {
		p.setPen(stroke);
		p.setBrush(QColor(96, 165, 250, 48));
		p.drawEllipse(box);
		p.drawLine(QPointF(px * 0.5, px * 0.46), QPointF(px * 0.5, px * 0.70));
		p.setPen(Qt::NoPen);
		p.setBrush(stroke.color());
		p.drawEllipse(QPointF(px * 0.5, px * 0.32), std::max<qreal>(1.5, px * 0.045), std::max<qreal>(1.5, px * 0.045));
		return img;
	}
	// Clean rounded app/image glyph (never Qt's magenta/black missing checkerboard).
	p.setPen(Qt::NoPen);
	p.setBrush(QColor(148, 163, 184, 52));
	p.drawRoundedRect(box, px * 0.18, px * 0.18);
	p.setPen(stroke);
	p.setBrush(Qt::NoBrush);
	p.drawRoundedRect(box.adjusted(px * 0.04, px * 0.04, -px * 0.04, -px * 0.04), px * 0.14, px * 0.14);
	return img;
}

bool iconExists(const QString& nameIn) {
	auto name = normalizeIconRequest(nameIn);
	if (name.isEmpty()) return false;
	if (QFileInfo(name).isAbsolute() && QFileInfo::exists(name)) return true;
	{
		QMutexLocker lock(&gMutex);
		if (lookup(name) >= 0) return true;
	}
	return isSynthesizedIconName(name);
}

bool iconImage(const QString& nameIn, int w, int h, QImage* out) {
	auto name = normalizeIconRequest(nameIn);
	if (name.isEmpty()) return false;
	auto size = std::max({w, h, 16});
	auto cacheKey = name.toLower() + "@" + QString::number(size);
	{
		QMutexLocker lock(&gMutex);
		if (auto* hit = gIcons.object(cacheKey)) {
			*out = *hit;
			return true;
		}
	}
	QImage image;
	QFileInfo fi(name);
	if (fi.isAbsolute() && fi.exists()) {
		static const QStringList images {"png", "jpg", "jpeg", "svg", "ico", "bmp", "webp", "gif"};
		if (images.contains(fi.suffix().toLower())) image.load(name);
		if (image.isNull()) image = shellItemImage(QDir::toNativeSeparators(name).toStdWString(), size, false);
	} else {
		QString parsing;
		{
			QMutexLocker lock(&gMutex);
			auto i = lookup(name);
			if (i >= 0) parsing = gApps[i].parsing;
		}
		if (!parsing.isEmpty()) image = shellItemImage(parsing.toStdWString(), size, true);
		if (image.isNull() && isSynthesizedIconName(name)) image = synthesizeVectorIcon(name, size);
	}
	if (image.isNull()) return false;
	if (w > 0 && h > 0 && (image.width() != w || image.height() != h))
		image = image.scaled(w, h, Qt::KeepAspectRatio, Qt::SmoothTransformation);
	*out = image;
	QMutexLocker lock(&gMutex);
	gIcons.insert(cacheKey, new QImage(image), std::max<int>(1, static_cast<int>(image.sizeInBytes() / 1024)));
	return true;
}

// LaunchFollow catalog: AppsFolder parsing name, entry id, exe or display name -> exe / AUMID.
// Uses the last scan (no rescan on the launch path unless nothing was scanned yet).
desktop::launchfollow::AppId launchIdentity(const QString& name) {
	QMutexLocker lock(&gMutex);
	if (!gScanned.isValid()) apps();
	const App* hit = nullptr;
	for (const auto& a: gApps)
		if (a.parsing.compare(name, Qt::CaseInsensitive) == 0) {
			hit = &a;
			break;
		}
	if (!hit) {
		if (auto it = gByName.constFind(name.toLower()); it != gByName.constEnd() && it.value() < gApps.size()) hit = &gApps[it.value()];
	}
	desktop::launchfollow::AppId out;
	if (!hit) return out;
	if (!hit->exe.isEmpty()) out.exes << hit->exe;
	if (!hit->parsing.contains(QChar(0x5C)) && !hit->parsing.contains('/')) out.aumid = hit->parsing;
	return out;
}

} // namespace

void install() {
	desktop::LaunchFollow::setCatalog(&launchIdentity);
	DesktopEntryManager::extraEntries = &desktopEntries;
	qs::ds::hooks().iconExists = &iconExists;
	qs::ds::hooks().iconImage = &iconImage;
}

// Self-test helpers.
int appCount() {
	QMutexLocker lock(&gMutex);
	return static_cast<int>(apps().size());
}

} // namespace qmlhost::apps
