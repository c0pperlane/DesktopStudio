// --self-test checks for caelestia round 3:
//  - window previews: HyprlandToplevel.wayland resolves without ToplevelManager (the cause of
//    the empty window info preview), Graphics Capture of a window, and ScreencopyView in a real
//    QQuickWindow (live GPU stream and single frame) showing a test window this test creates.
//    Only that test window is ever captured; nothing captured is written to disk.
//  - temperatures: every reading is plausible (5..125 C) or unavailable; zone picking.
//  - dynamic scheme: Windows wallpaper adoption, dynamic by default (mode and variant kept),
//    regeneration on wallpaper changes, user choice and Desktop Studio palette precedence.
//    Synthetic wallpapers in a temp home; the real Windows wallpaper is only located (read only).
#include <cstdio>
#include <atomic>
#include <cmath>
#include <mutex>
#include <optional>
#include <functional>

#include <windows.h>

#include <qcolor.h>
#include <qcoreapplication.h>
#include <qdir.h>
#include <qelapsedtimer.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qimage.h>
#include <qjsondocument.h>
#include <qjsonobject.h>
#include <qpainter.h>
#include <qprocess.h>
#include <qtemporarydir.h>

#include "commands/caelestia_auto.hpp"
#include "compat/caelestia/win/services/sensorswin.hpp"
#include "modules/desktop/common.hpp"
#include "modules/desktop/desktopmodel.hpp"
#include "modules/hyprland/hyprland.hpp"
#include "modules/wayland/capture_win.hpp"
#include "modules/wayland/toplevel.hpp"

// third_party/caelestia-plugin/src/Caelestia/Services/sensorslib.hpp (not on this include path).
namespace caelestia::shell::services::sensorslib {
void ensureInit();
std::optional<double> cpuPackageTemp();
std::optional<double> gpuPciAverageTemp();
} // namespace caelestia::shell::services::sensorslib

namespace qmlhost {

using CheckFn = std::function<void(const QString&, bool, const QString&)>;

namespace {

bool spinFor(const std::function<bool()>& cond, int timeoutMs) {
	QElapsedTimer t;
	t.start();
	while (!cond()) {
		if (t.elapsed() > timeoutMs) return false;
		QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
		Sleep(2);
	}
	return true;
}

// ---- the test window: four GDI-painted quadrants (GDI leaves alpha 0, like most Win32 apps) ----
const COLORREF kQuad[4] = {RGB(230, 40, 40), RGB(40, 200, 60), RGB(40, 80, 230), RGB(250, 250, 250)};

LRESULT CALLBACK testWindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
	if (msg == WM_PAINT) {
		PAINTSTRUCT ps;
		auto* dc = BeginPaint(hwnd, &ps);
		RECT rc;
		GetClientRect(hwnd, &rc);
		int w = rc.right / 2;
		int h = rc.bottom / 2;
		RECT q[4] = {{0, 0, w, h}, {w, 0, rc.right, h}, {0, h, w, rc.bottom}, {w, h, rc.right, rc.bottom}};
		for (int i = 0; i < 4; i++) {
			auto* b = CreateSolidBrush(kQuad[i]);
			FillRect(dc, &q[i], b);
			DeleteObject(b);
		}
		EndPaint(hwnd, &ps);
		return 0;
	}
	if (msg == WM_ERASEBKGND) return 1;
	return DefWindowProcW(hwnd, msg, wp, lp);
}

HWND createTestWindow(int x, int y, int w, int h) {
	WNDCLASSW wc {};
	wc.lpfnWndProc = testWindowProc;
	wc.hInstance = GetModuleHandleW(nullptr);
	wc.lpszClassName = L"QmlHostCaptureTestWindow";
	wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
	RegisterClassW(&wc);
	// WS_POPUP: no frame, so the client area is the whole capture. No activation.
	auto* hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"QmlHost capture test", WS_POPUP, x, y, w, h,
	                             nullptr, nullptr, wc.hInstance, nullptr);
	if (!hwnd) return nullptr;
	ShowWindow(hwnd, SW_SHOWNOACTIVATE);
	UpdateWindow(hwnd);
	return hwnd;
}

bool colourNear(QColor a, COLORREF b, int tol = 40) {
	return std::abs(a.red() - GetRValue(b)) <= tol && std::abs(a.green() - GetGValue(b)) <= tol && std::abs(a.blue() - GetBValue(b)) <= tol;
}

// Checks the four quadrants of `img` inside `r` (relative sample points). Returns a summary.
bool quadrantsMatch(const QImage& img, QRectF r, QString* detail) {
	if (img.isNull() || r.isEmpty()) {
		*detail = "no image";
		return false;
	}
	const QPointF pts[4] = {{0.25, 0.25}, {0.75, 0.25}, {0.25, 0.75}, {0.75, 0.75}};
	bool ok = true;
	QStringList got;
	for (int i = 0; i < 4; i++) {
		QPoint p(int(r.x() + r.width() * pts[i].x()), int(r.y() + r.height() * pts[i].y()));
		if (!img.rect().contains(p)) {
			ok = false;
			got << "out";
			continue;
		}
		auto c = img.pixelColor(p);
		got << c.name(QColor::HexArgb);
		ok = ok && colourNear(c, kQuad[i]) && c.alpha() == 255;
	}
	*detail = got.join(' ');
	return ok;
}

QImage synthetic(QColor a, QColor b) {
	QImage img(320, 200, QImage::Format_RGB32);
	QPainter p(&img);
	QLinearGradient g(0, 0, 320, 200);
	g.setColorAt(0, a);
	g.setColorAt(1, b);
	p.fillRect(img.rect(), g);
	p.setBrush(b.lighter(130));
	p.setPen(Qt::NoPen);
	p.drawEllipse(QPointF(220, 90), 60, 60);
	return img;
}

QJsonObject readJson(const QString& path) {
	QFile f(path);
	return f.open(QFile::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
}

QString readText(const QString& path) {
	QFile f(path);
	return f.open(QFile::ReadOnly) ? QString::fromUtf8(f.readAll()).trimmed() : QString();
}

void writeText(const QString& path, const QByteArray& data) {
	QDir().mkpath(QFileInfo(path).absolutePath());
	QFile f(path);
	if (f.open(QFile::WriteOnly | QFile::Truncate)) f.write(data);
}

struct EnvGuard {
	QList<QPair<QByteArray, QByteArray>> saved;
	QList<QByteArray> unset;
	void set(const char* k, const QString& v) {
		if (qEnvironmentVariableIsSet(k)) saved.append({k, qgetenv(k)});
		else unset.append(k);
		qputenv(k, QDir::fromNativeSeparators(v).toUtf8());
	}
	~EnvGuard() {
		for (const auto& [k, v]: saved) qputenv(k.constData(), v);
		for (const auto& k: unset) qunsetenv(k.constData());
	}
};

} // namespace

void caelestiaRound3SelfTest(const CheckFn& check, const QString& base) {
	// ---- 1. HyprlandToplevel.wayland without ToplevelManager ---------------------------------
	{
		bool installed = static_cast<bool>(desktop::waylandToplevelLookup());
		check("winfo preview: wayland toplevel lookup installed at startup", installed,
		      installed ? QString() : "HyprlandToplevel.wayland would be null (caelestia never uses ToplevelManager)");
		auto* model = desktop::DesktopModel::instance();
		spinFor([&] { return !model->windowOrder().isEmpty(); }, 3000);
		if (model->windowOrder().isEmpty()) {
			check("winfo preview: HyprlandToplevel.wayland -> Toplevel (SKIP: no desktop windows)", true, {});
		} else {
			auto h = model->windowOrder().first();
			auto* hypr = hyprland::HyprState::instance()->toplevel(h);
			auto* way = hypr ? qobject_cast<wayland::Toplevel*>(qvariant_cast<QObject*>(hypr->property("wayland"))) : nullptr;
			check("winfo preview: HyprlandToplevel.wayland -> Toplevel with the same HWND", way && way->dsHwnd() == h,
			      QString("%1 window(s); hypr %2, wayland %3").arg(model->windowOrder().size()).arg(hypr ? "ok" : "null", way ? "ok" : "null"));
		}
	}

	// ---- 2. capture of a test window -----------------------------------------------------------
	auto* testHwnd = createTestWindow(120, 140, 480, 320);
	spinFor([] { return false; }, 300); // let DWM compose it
	RECT wr {};
	GetWindowRect(testHwnd, &wr);
	QSize winSize(wr.right - wr.left, wr.bottom - wr.top);
	{
		wayland::capture::Target t;
		t.window = reinterpret_cast<quintptr>(testHwnd);
		QString via;
		auto img = wayland::capture::captureOnce(t, false, 2000, &via);
		QString d;
		bool ok = quadrantsMatch(img, QRectF(img.rect()), &d);
		check("ScreencopyView: single frame of a test window (opaque, right colours)", testHwnd && ok && img.size() == winSize,
		      QString("via %1, %2x%3 (window %4x%5): %6").arg(via).arg(img.width()).arg(img.height()).arg(winSize.width()).arg(winSize.height()).arg(d));

		std::atomic<int> frames {0};
		QImage last;
		std::mutex m;
		auto stream = wayland::capture::startStream(t, false, nullptr, [&](QImage f) {
			std::lock_guard lock(m);
			last = std::move(f);
			frames++;
		}, {});
		bool got = spinFor([&] { return frames.load() > 0; }, 3000);
		stream.reset();
		QImage frame;
		{
			std::lock_guard lock(m);
			frame = last;
		}
		ok = got && quadrantsMatch(frame, QRectF(frame.rect()), &d);
		check("ScreencopyView: live CPU stream of a test window", ok, QString("%1 frame(s): %2").arg(frames.load()).arg(d));
	}

	// ---- 3. ScreencopyView items in a real window (live GPU path + single frame) -----------------
	// The self-test has no GUI application, so a throwaway --run shell hosts the items: a small
	// FloatingWindow whose two views capture the test window (passed as a `dsHwnd` object); it
	// grabs its own content to a PNG in the test folder (only the test window's pixels).
	{
		auto dir = base + "/cae3-preview";
		QDir(dir).removeRecursively();
		auto png = dir + "/grab.png";
		writeText(dir + "/config/shell.qml", QByteArray(R"(import QtQuick
import Quickshell
import Quickshell.Wayland

ShellRoot {
	QtObject { id: src; property real dsHwnd: Number(Quickshell.env("CAE3_HWND")) }
	FloatingWindow {
		id: fw
		implicitWidth: 400; implicitHeight: 140; color: "#202020"
		// Set after the window is up, so the live view takes the D3D11 (GPU texture) path like
		// caelestia's popouts do.
		property bool ready: false
		Item { id: box; width: 400; height: 140
			ScreencopyView { id: live; x: 10; y: 10; width: 180; height: 120; captureSource: fw.ready ? src : null; live: true }
			ScreencopyView { id: once; x: 210; y: 10; width: 180; height: 120; captureSource: fw.ready ? src : null }
		}
		Timer { interval: 250; repeat: true; running: true
			property int n: 0
			onTriggered: {
				n++;
				if (n === 2) fw.ready = true;
				if (n > 4 && ((live.hasContent && once.hasContent) || n > 40)) {
					running = false;
					box.grabToImage(r => r.saveToFile(Quickshell.env("CAE3_OUT")));
				}
			}
		}
	}
}
)"));
		writeText(dir + "/shell.json", R"({"version":1,"id":"cae3-preview","name":"preview probe","entry":"shell.qml","acknowledged":true})");
		QProcess run;
		auto env = QProcessEnvironment::systemEnvironment();
		env.insert("CAE3_HWND", QString::number(reinterpret_cast<quintptr>(testHwnd)));
		env.insert("CAE3_OUT", QDir::fromNativeSeparators(png));
		run.setProcessEnvironment(env);
		run.start(QCoreApplication::applicationFilePath(), {"--run", dir, "--parent", QString::number(GetCurrentProcessId())});
		bool grabbed = spinFor([&] { return QFileInfo(png).size() > 0 && !QImage(png).isNull(); }, 30000);
		spinFor([] { return false; }, 200);
		run.kill();
		run.waitForFinished(5000);
		QImage grab(png);
		QString dl;
		QString d1;
		bool okLive = quadrantsMatch(grab, QRectF(10, 10, 180, 120), &dl);
		bool okOnce = quadrantsMatch(grab, QRectF(210, 10, 180, 120), &d1);
		QString log;
		QFile lf(dir + "/logs/qml.log");
		if (lf.open(QFile::ReadOnly)) {
			for (const auto& line: QString::fromUtf8(lf.readAll()).split('\n'))
				if (line.contains("screencopy", Qt::CaseInsensitive) || line.contains("ERROR")) log += line.trimmed().right(160) + " | ";
		}
		check("ScreencopyView item: live preview (GPU path) of a test window shows its pixels", grabbed && okLive,
		      QString("%1x%2: %3 %4").arg(grab.width()).arg(grab.height()).arg(dl, log.left(400)));
		check("ScreencopyView item: single-frame preview of a test window shows its pixels", grabbed && okOnce, d1);
		QFile::remove(png);
	}
	if (testHwnd) DestroyWindow(testHwnd);

	// ---- 4. temperatures -------------------------------------------------------------------
	{
		using caelestia::shell::services::sensorswin::pickThermalZone;
		std::vector<std::pair<QString, double>> zones {{"\\_TZ.TZ00", 41.0}, {"\\_TZ.CPUZ", 58.5}, {"\\_TZ.TZ01", 63.0}};
		std::vector<std::pair<QString, double>> plain {{"\\_TZ.TZ00", 41.0}, {"\\_TZ.TZ01", 63.0}, {"\\_TZ.BOGUS", -273.15}};
		std::vector<std::pair<QString, double>> none {{"\\_TZ.TZ00", 0.0}, {"\\_TZ.TZ01", 400.0}};
		check("temps: thermal zone choice (CPU-named, else hottest plausible, else none)",
		      pickThermalZone(zones) == 1 && pickThermalZone(plain) == 1 && pickThermalZone(none) == -1, {});

		auto snap = caelestia::shell::services::sensorswin::sampleNow();
		auto fmt = [](const std::optional<double>& v) { return v ? QString::number(*v, 'f', 1) + " C" : QString("unavailable"); };
		auto plausible = [](const std::optional<double>& v) { return !v || (std::isfinite(*v) && *v >= 5 && *v <= 125); };
		bool ok = plausible(snap.cpu);
		QStringList gpus;
		for (const auto& a: snap.adapters) {
			ok = ok && plausible(a.celsius);
			gpus << QString("%1%2%3: %4 (%5)").arg(a.name, a.integrated ? " [igpu]" : "", a.preferred ? " [shown]" : "", fmt(a.celsius), a.via);
		}
		check("temps: CPU reading plausible or unavailable", plausible(snap.cpu), fmt(snap.cpu) + " via " + snap.cpuSource);
		check("temps: every GPU adapter plausible or unavailable", ok, gpus.join("; "));
		check("temps: shown GPU reading plausible or unavailable", plausible(snap.gpu), fmt(snap.gpu));

		// The services' path: the worker thread answers within a few seconds.
		caelestia::shell::services::sensorslib::ensureInit();
		bool sampled = spinFor([] { return caelestia::shell::services::sensorswin::latest().sampled; }, 8000);
		auto viaLib = caelestia::shell::services::sensorslib::cpuPackageTemp();
		check("temps: sensorslib worker samples (what Cpu/Gpu.temperature read)", sampled && plausible(viaLib) && plausible(caelestia::shell::services::sensorslib::gpuPciAverageTemp()),
		      "cpu " + fmt(viaLib));
	}

	// ---- 5. dynamic scheme from the wallpaper ------------------------------------------------
	{
		namespace ca = commands::caelestia_auto;
		auto root = base + "/cae3-autoscheme";
		QDir(root).removeRecursively();
		auto home = root + "/home";
		auto cfg = root + "/config";
		writeText(cfg + "/shell.qml", "import Caelestia.Config\nShellRoot {}\n");
		writeText(cfg + "/services/Hypr.qml", "");
		writeText(cfg + "/modules/drawers/Drawers.qml", "");
		writeText(cfg + "/assets/wallpaper.webp", "x");
		auto wallA = root + "/walls/a.png";
		auto wallB = root + "/walls/b.png";
		QDir().mkpath(root + "/walls");
		synthetic(QColor(250, 140, 30), QColor(140, 40, 10)).save(wallA);
		synthetic(QColor(30, 110, 250), QColor(10, 30, 120)).save(wallB);

		EnvGuard env;
		env.set("HOME", home);
		env.set("XDG_STATE_HOME", home + "/.local/state");
		env.set("XDG_CACHE_HOME", home + "/.cache");
		env.set("XDG_CONFIG_HOME", home + "/.config");
		env.set("QMLHOST_CONFIG_DIR", cfg);
		qunsetenv("QMLHOST_AUTO_SCHEME");
		qunsetenv("QMLHOST_SYNC_WALLPAPER");
		auto state = home + "/.local/state/caelestia";
		// The user's current scheme: catppuccin mocha dark, variant vibrant; caelestia's fallback shown.
		writeText(state + "/scheme.json", R"({"name":"catppuccin","flavour":"mocha","mode":"dark","variant":"vibrant","colours":{"primary":"cba6f7"}})");
		writeText(state + "/wallpaper/path.txt", (cfg + "/assets/wallpaper.webp").toUtf8());

		ca::WindowsWallpaper current {wallA, {}, "sig-a"};
		ca::Options o;
		o.home = home;
		o.configDir = cfg;
		o.source = [&current] { return current; };
		check("autoscheme: caelestia config detected", ca::isCaelestiaConfig(cfg), {});
		check("autoscheme: bundled fallback counts as no wallpaper chosen", !ca::wallpaperChosen(cfg), {});
		bool installed = ca::install(o);
		auto s1 = readJson(state + "/scheme.json");
		auto p1 = s1.value("colours").toObject().value("primary").toString();
		check("autoscheme: start shows the Windows wallpaper when none is chosen", installed && readText(state + "/wallpaper/path.txt") == wallA,
		      readText(state + "/wallpaper/path.txt"));
		check("autoscheme: scheme switched to dynamic, mode and variant kept",
		      s1.value("name").toString() == "dynamic" && s1.value("mode").toString() == "dark" && s1.value("variant").toString() == "vibrant" &&
		          !p1.isEmpty() && p1 != "cba6f7",
		      QString("%1 %2 %3 %4 primary %5").arg(s1.value("name").toString(), s1.value("flavour").toString(), s1.value("mode").toString(),
		                                             s1.value("variant").toString(), p1));
		check("autoscheme: one-time marker written", readJson(home + "/.local/state/qmlhost/auto-scheme.json").value("dynamicDefaultApplied").toBool(), {});

		current = {wallB, {}, "sig-b"};
		bool adopted = ca::checkNowForTest();
		auto s2 = readJson(state + "/scheme.json");
		auto p2 = s2.value("colours").toObject().value("primary").toString();
		check("autoscheme: Windows wallpaper change regenerates the dynamic colours",
		      adopted && readText(state + "/wallpaper/path.txt") == wallB && p2 != p1 && s2.value("variant").toString() == "vibrant",
		      QString("primary %1 -> %2").arg(p1, p2));
		check("autoscheme: unchanged wallpaper is not re-applied", !ca::checkNowForTest(), {});

		// WM_SETTINGCHANGE to the watcher's own window -> debounced check.
		current = {wallA, {}, "sig-c"};
		int before = ca::adoptedCountForTest();
		bool poked = ca::pokeSettingChangeForTest();
		bool viaMsg = spinFor([&] { return ca::adoptedCountForTest() > before; }, 4000);
		check("autoscheme: WM_SETTINGCHANGE(SPI_SETDESKWALLPAPER) triggers the check", poked && viaMsg && readText(state + "/wallpaper/path.txt") == wallA, {});

		// The user's later choice is respected (no switch back to dynamic on the next start).
		ca::uninstallForTest();
		writeText(state + "/scheme.json", R"({"name":"catppuccin","flavour":"mocha","mode":"dark","variant":"vibrant","colours":{"primary":"cba6f7"}})");
		ca::install(o);
		current = {wallB, {}, "sig-d"};
		ca::checkNowForTest();
		auto s3 = readJson(state + "/scheme.json");
		check("autoscheme: a scheme chosen later in caelestia stays (wallpaper still follows)",
		      s3.value("name").toString() == "catppuccin" && readText(state + "/wallpaper/path.txt") == wallB, s3.value("name").toString());
		ca::uninstallForTest();

		// Desktop Studio palette wins: no dynamic switch with usePalette.
		auto home2 = root + "/home-palette";
		env.set("HOME", home2);
		env.set("XDG_STATE_HOME", home2 + "/.local/state");
		env.set("XDG_CACHE_HOME", home2 + "/.cache");
		env.set("XDG_CONFIG_HOME", home2 + "/.config");
		auto state2 = home2 + "/.local/state/caelestia";
		writeText(state2 + "/scheme.json", R"({"name":"desktopstudio","flavour":"default","mode":"dark","variant":"tonalspot","colours":{"primary":"112233"}})");
		auto o2 = o;
		o2.home = home2;
		o2.usePalette = true;
		current = {wallA, {}, "sig-e"};
		ca::install(o2);
		auto s4 = readJson(state2 + "/scheme.json");
		check("autoscheme: usePalette wins (scheme not switched, wallpaper still shown)",
		      s4.value("name").toString() == "desktopstudio" && readText(state2 + "/wallpaper/path.txt") == wallA &&
		          !QFileInfo::exists(home2 + "/.local/state/qmlhost/auto-scheme.json"),
		      s4.value("name").toString());
		ca::uninstallForTest();

		// Spotlight / slideshow: an extensionless transcoded image is copied under its hash.
		auto transcoded = root + "/Themes/TranscodedWallpaper";
		QDir().mkpath(root + "/Themes");
		QFile::copy(wallB, transcoded);
		auto cache = root + "/cache-copy";
		auto f1 = ca::usableWallpaperFile({{}, transcoded, "t"}, cache);
		auto f2 = ca::usableWallpaperFile({{}, transcoded, "t"}, cache);
		auto f3 = ca::usableWallpaperFile({wallA, transcoded, "t"}, cache);
		check("autoscheme: transcoded wallpaper copied once with an image extension, real files used as is",
		      !f1.isEmpty() && f1 == f2 && f1.endsWith(".png") && QImage(f1).size() == QImage(wallB).size() && f3 == wallA, f1);
		check("autoscheme: solid colour desktop gives no image", ca::usableWallpaperFile({}, cache).isEmpty(), {});

		// The real Windows wallpaper is only located (no copy, no content read).
		auto real = ca::windowsWallpaper();
		QString kind = real.path.isEmpty() ? QString("no file (solid colour or Spotlight)") : QString("file .%1").arg(QFileInfo(real.path).suffix());
		check("autoscheme: Windows wallpaper located (read only)", !real.signature.isEmpty(),
		      kind + (real.transcoded.isEmpty() ? "" : ", TranscodedWallpaper present"));
		QDir(root).removeRecursively();
	}
}

} // namespace qmlhost
