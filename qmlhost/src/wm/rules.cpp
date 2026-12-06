#include "rules.hpp"

#include <qdir.h>
#include <qfileinfo.h>

namespace qmlhost::wm {

namespace {
// winuser.h values (kept here so this file stays Win32-free).
constexpr quint32 kWsPopup = 0x80000000u;
constexpr quint32 kWsCaption = 0x00C00000u;
constexpr quint32 kWsThickFrame = 0x00040000u;
constexpr quint32 kWsMaximizeBox = 0x00010000u;
constexpr quint32 kWsChild = 0x40000000u;
constexpr quint32 kExToolWindow = 0x00000080u;
constexpr quint32 kExNoActivate = 0x08000000u;
constexpr quint32 kExTopmost = 0x00000008u;
constexpr quint32 kExDlgModalFrame = 0x00000001u;
constexpr quint32 kExAppWindow = 0x00040000u;
constexpr quint32 kExLayered = 0x00080000u;
constexpr quint32 kExTransparent = 0x00000020u;
} // namespace

QList<WindowRule> defaultFloatRules() {
	QList<WindowRule> r;
	auto cls = [&](const char* re) {
		WindowRule w;
		w.classRe = re;
		w.source = "built-in popup";
		r.append(w);
	};
	auto title = [&](const char* re) {
		WindowRule w;
		w.titleRe = re;
		w.source = "built-in popup";
		r.append(w);
	};
	// Genuine popups only; normal apps (Task Manager, Settings, Steam, ...) tile.
	cls("^consent$");                // UAC (normally on the secure desktop)
	cls("^credentialuibroker$");     // credential prompts
	cls("^pickerhost$");             // file pickers of packaged apps
	cls("^OperationStatusWindow$");  // Explorer copy/move progress
	title("Picture[- ]?in[- ]?[Pp]icture");
	return r;
}

bool smallWindow(const WindowTraits& t, double fraction) {
	if (!t.size.isValid() || t.size.isEmpty()) return false;
	QSize work = t.workArea.isValid() && !t.workArea.isEmpty() ? t.workArea : QSize(900 / fraction, 700 / fraction);
	return t.size.width() <= work.width() * fraction && t.size.height() <= work.height() * fraction;
}

bool isDesktopStudioExe(const QString& exePathIn, const QString& hostDir) {
	if (exePathIn.isEmpty()) return false;
	auto exePath = QDir::fromNativeSeparators(exePathIn);
	auto dir = QFileInfo(exePath).absolutePath();
	auto base = QFileInfo(exePath).completeBaseName().toLower();
	if (!hostDir.isEmpty()) {
		auto host = QDir::cleanPath(QDir::fromNativeSeparators(hostDir));
		auto bin = QFileInfo(host).absolutePath(); // ...\bin
		if (dir.compare(host, Qt::CaseInsensitive) == 0) return true;
		if (dir.compare(bin, Qt::CaseInsensitive) == 0) return true;
	}
	static const QStringList names {"studio", "runtime", "panels", "media", "addons", "lidfold", "safestart",
	                                "shellsettings", "qmlhost", "qmlhostcore", "ds-shim"};
	return names.contains(base) && exePath.contains("DesktopStudio", Qt::CaseInsensitive);
}

namespace {
// The Windows shell's own surfaces (taskbar, Start, search, Alt+Tab, IME): never managed.
bool shellSurface(const WindowTraits& t) {
	static const QStringList classes {"Shell_TrayWnd", "Shell_SecondaryTrayWnd", "Progman", "WorkerW", "NotifyIconOverflowWindow",
	                                  "TopLevelWindowForOverflowXamlIsland", "XamlExplorerHostIslandWindow", "MSCTFIME UI", "IME",
	                                  "ForegroundStaging", "MultitaskingViewFrame", "TaskListThumbnailWnd"};
	static const QStringList apps {"startmenuexperiencehost", "searchhost", "searchapp", "shellexperiencehost", "lockapp",
	                               "textinputhost", "screenclippinghost", "shellhost"};
	return classes.contains(t.winClass) || apps.contains(t.appClass);
}
} // namespace

Classification classifyWindow(const WindowTraits& t, const QList<WindowRule>& rules) {
	auto ignore = [](const QString& why) { return Classification {TileDecision::Ignore, why}; };
	auto floatIt = [](const QString& why) { return Classification {TileDecision::Float, why}; };
	if (t.ownProcess) return ignore("QmlHost window");
	if (t.desktopStudio) return ignore("Desktop Studio window");
	if (shellSurface(t)) return ignore("Windows shell");
	if (t.style & kWsChild) return ignore("child window");
	if (t.cloakedByApp) return ignore("cloaked");
	if (t.minimized) return ignore("minimized");
	if ((t.exStyle & kExToolWindow) && !(t.exStyle & kExAppWindow)) return ignore("tool window");
	if (t.exStyle & kExNoActivate) return ignore("no-activate window");
	if ((t.exStyle & kExLayered) && (t.exStyle & kExTransparent)) return ignore("click-through overlay");
	if (t.elevatedInaccessible) return ignore("elevated (needs the elevated helper)");
	if (t.exclusiveFullscreen) return ignore("exclusive full screen");
	bool thick = (t.style & kWsThickFrame) != 0;
	bool framed = (t.style & kWsCaption) == kWsCaption || thick;
	if (t.coversMonitor && !(t.style & kWsCaption) && !t.maximized) return ignore("borderless full screen");

	// Hyprland windowrule / tiling.json rules (later ones win): a float rule floats anything, a
	// tile rule tiles even a dialog-ish window.
	const WindowRule* hit = nullptr;
	for (const auto& r: rules)
		if (r.matches(t.appClass, t.winClass, t.title)) hit = &r;
	if (hit && hit->floatIt) return floatIt("rule " + hit->source);
	if (hit && !hit->floatIt) return {TileDecision::Tile, "tile rule " + hit->source};

	// Genuine popups and modals.
	if ((t.style & kWsPopup) && !framed) return floatIt("popup without a frame (splash screen)");
	for (const auto& r: defaultFloatRules())
		if (r.matches(t.appClass, t.winClass, t.title)) return floatIt("built-in popup list");
	if (t.owned) return floatIt("owned window (dialog)");
	bool modalFrame = (t.exStyle & kExDlgModalFrame) != 0;
	if (t.winClass == "#32770" && (modalFrame || !thick)) return floatIt("dialog");
	if (modalFrame && !thick) return floatIt("modal dialog frame");
	if (!thick && !(t.style & kWsMaximizeBox) && smallWindow(t, 0.7)) return floatIt("small fixed-size window");
	if ((t.exStyle & kExTopmost) && smallWindow(t, 0.5)) return floatIt("small always-on-top window (PiP)");
	return {TileDecision::Tile, "app window"};
}

} // namespace qmlhost::wm
