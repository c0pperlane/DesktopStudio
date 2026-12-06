// --self-test checks for the lock screen pieces: shell.json lockMode, the lock keyboard filter,
// the PamContext state machine (with a fake authenticator: no real password is ever tried, so
// nothing counts against the account lockout policy), and ScreencopyView capture (read-only,
// no window shown). Nothing here locks the session or installs a hook.
#include <atomic>
#include <functional>
#include <mutex>

#include <windows.h>

#include <qcoreapplication.h>
#include <qdir.h>
#include <qelapsedtimer.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qimage.h>
#include <qjsonobject.h>
#include <qprocess.h>
#include <qset.h>

#include "modules/desktop/hotkeys.hpp"
#include "modules/desktop/winkeys.hpp"
#include "modules/pam/pam.hpp"
#include "modules/pam/pamauth.hpp"
#include "modules/support/sessionlock.hpp"
#include "modules/wayland/capture_win.hpp"

namespace qmlhost {

using CheckFn = std::function<void(const QString&, bool, const QString&)>;

namespace {

bool spinUntil(const std::function<bool()>& cond, int timeoutMs) {
	QElapsedTimer t;
	t.start();
	while (!cond()) {
		if (t.elapsed() > timeoutMs) return false;
		QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
		Sleep(2);
	}
	return true;
}

class FakeBackend: public pam::Backend {
public:
	bool available = true;
	pam::HelloOutcome helloResult = pam::HelloOutcome::Success;
	std::atomic<int> passwordCalls {0};
	std::atomic<int> helloCalls {0};

	pam::PwResult checkPassword(const QString& /*user*/, const wchar_t* password) override {
		this->passwordCalls++;
		pam::PwResult r;
		r.outcome = wcscmp(password, L"correct horse") == 0 ? pam::PwOutcome::Success : pam::PwOutcome::Failed;
		return r;
	}
	bool helloAvailable() override { return this->available; }
	pam::HelloOutcome hello(quintptr, const QString&) override {
		this->helloCalls++;
		return this->helloResult;
	}
};

struct Recorder {
	QList<int> completed;
	QList<int> errors;
	int messages = 0;
	QString lastMessage;
	bool lastIsError = false;
	bool lastRequired = false;
	QObject guard;

	void attach(pam::PamContext* ctx) {
		QObject::connect(ctx, &pam::PamContext::completed, &this->guard, [this](pam::PamResult::Enum r) { this->completed.append(r); });
		QObject::connect(ctx, &pam::PamContext::error, &this->guard, [this](pam::PamError::Enum e) { this->errors.append(e); });
		QObject::connect(ctx, &pam::PamContext::pamMessage, &this->guard, [this, ctx] {
			this->messages++;
			this->lastMessage = ctx->message();
			this->lastIsError = ctx->messageIsError();
			this->lastRequired = ctx->isResponseRequired();
		});
	}
};

void writeFile(const QString& path, const QByteArray& data) {
	QDir().mkpath(QFileInfo(path).absolutePath());
	QFile f(path);
	if (f.open(QFile::WriteOnly | QFile::Truncate)) f.write(data);
}

} // namespace

void lockSelfTest(const CheckFn& check, const QString& base) {
	// ---- shell.json lockMode ----------------------------------------------------------------
	{
		QString w1;
		QString w2;
		auto missing = parseLockMode(QJsonObject {});
		auto windows = parseLockMode(QJsonObject {{"lockMode", "windows"}});
		auto shell = parseLockMode(QJsonObject {{"lockMode", " Shell "}}, &w1);
		auto bogus = parseLockMode(QJsonObject {{"lockMode", "kiosk"}}, &w2);
		auto number = parseLockMode(QJsonObject {{"lockMode", 3}});
		check("lockMode manifest parsing", missing == "shell" && windows == "windows" && shell == "shell" && w1.isEmpty()
		                                       && bogus == "shell" && w2.contains("kiosk") && number == "shell",
		      QString("%1 %2 %3 %4 %5").arg(missing, windows, shell, bogus, number));
	}

	// ---- lock keyboard filter -----------------------------------------------------------------
	{
		LockKeyFilter f;
		bool ok = true;
		QStringList bad;
		auto expect = [&](const char* what, bool got, bool want) {
			if (got != want) {
				ok = false;
				bad.append(what);
			}
		};
		expect("win down", f.feed(VK_LWIN, true, false), true);
		expect("win+d d", f.feed('D', true, false), false);
		expect("win up", f.feed(VK_LWIN, false, false), true);
		expect("d up", f.feed('D', false, false), false);
		expect("alt down", f.feed(VK_LMENU, true, true), false);
		expect("alt+tab", f.feed(VK_TAB, true, true), true);
		expect("alt+tab repeat", f.feed(VK_TAB, true, true), true);
		expect("tab up", f.feed(VK_TAB, false, true), true);
		expect("alt+f4", f.feed(VK_F4, true, true), true);
		expect("f4 up", f.feed(VK_F4, false, true), true);
		expect("alt up", f.feed(VK_LMENU, false, false), false);
		expect("plain tab", f.feed(VK_TAB, true, false), false);
		f.feed(VK_TAB, false, false);
		expect("ctrl", f.feed(VK_LCONTROL, true, false), false);
		expect("shift", f.feed(VK_LSHIFT, true, false), false);
		expect("ctrl+shift+esc", f.feed(VK_ESCAPE, true, false), true);
		f.feed(VK_ESCAPE, false, false);
		f.feed(VK_LSHIFT, false, false);
		f.feed(VK_LCONTROL, false, false);
		expect("letter", f.feed('A', true, false), false);
		expect("plain esc", f.feed(VK_ESCAPE, true, false), false);
		// A Win key held before the lock: its release passes so it cannot get stuck.
		LockKeyFilter g;
		expect("pre-lock win up", g.feed(VK_RWIN, false, false), false);
		check("lock keyboard filter (Win, Alt+Tab, Alt+F4, Ctrl+Shift+Esc swallowed; typing passes)", ok, bad.join(", "));
	}

	// ---- lock hook + GlobalShortcut hook (desktop/winkeys) together ---------------------------
	// Both are WH_KEYBOARD_LL hooks; Windows calls the newest first and an event a hook swallows
	// never reaches the other. Simulate both orders: while engaged no shortcut fires, the lock
	// still swallows Win / Alt+Tab, typing reaches the lock UI, and keys held across the lock
	// edges are released (nothing stuck, no tap fired by the unlock).
	{
		using namespace qmlhost::desktop;
		struct Out {
			bool reached = false; // passed both hooks (the focused lock surface sees it)
			WinKeyDecision d;
		};
		QStringList bad;
		auto scenario = [&](bool lockFirst) {
			LockKeyFilter lock;
			WinKeyStateMachine wk;
			wk.tapEnabled = true;
			wk.holdEnabled = true;
			wk.chords = {HookChord {KmWin, 'N', 7}, HookChord {KmCtrl | KmAlt, 'C', 8}};
			bool engaged = false;
			int fired = 0;
			auto feed = [&](unsigned vk, bool down) {
				Out o;
				auto lockStage = [&]() { return engaged && lock.feed(vk, down, false); };
				auto wkStage = [&]() {
					o.d = wk.feed(vk, down, false, engaged);
					if (engaged && (o.d.tap || o.d.chordDown || o.d.holdDown || o.d.injectMask)) fired++;
					if (HotkeyManager::suppressedByLock(InputHook::KindTap, engaged) != engaged) bad << "suppress rule";
					return o.d.swallow;
				};
				bool swallowed = lockFirst ? (lockStage() || wkStage()) : (wkStage() || lockStage());
				o.reached = !swallowed;
				return o;
			};
			auto tag = QString(lockFirst ? "lock-first " : "winkeys-first ");
			// Win held when the lock engages, released while locked: passes, no tap, hold released.
			feed(VK_LWIN, true);
			engaged = true;
			auto preUp = feed(VK_LWIN, false);
			if (!preUp.reached || preUp.d.tap || !preUp.d.holdUp) bad << tag + "pre-lock Win up";
			// Win tap while locked: swallowed by the lock, no launcher.
			auto wd = feed(VK_LWIN, true);
			auto wu = feed(VK_LWIN, false);
			if (wd.reached || wu.reached) bad << tag + "Win not swallowed by the lock";
			// Win+N (hooked chord) while locked.
			feed(VK_LWIN, true);
			feed('N', true);
			feed('N', false);
			feed(VK_LWIN, false);
			// Ctrl+Alt+C: neither hook takes it while locked (lock UI gets it), nothing fires.
			feed(VK_LCONTROL, true);
			feed(VK_LMENU, true);
			auto c = feed('C', true);
			feed('C', false);
			feed(VK_LMENU, false);
			feed(VK_LCONTROL, false);
			if (!c.reached) bad << tag + "Ctrl+Alt+C swallowed while locked";
			// Typing a password reaches the lock surface.
			for (unsigned k: {unsigned('P'), unsigned('W'), unsigned(VK_RETURN)}) {
				if (!feed(k, true).reached || !feed(k, false).reached) bad << tag + "typing blocked";
			}
			if (fired != 0) bad << tag + QString("%1 shortcut press(es) fired while locked").arg(fired);
			// Win held across the unlock: its release must not fire a tap.
			feed(VK_LWIN, true);
			engaged = false;
			auto postUp = feed(VK_LWIN, false);
			if (postUp.d.tap) bad << tag + "tap fired by a Win held across the unlock";
			// After the unlock everything works again.
			feed(VK_LWIN, true);
			auto tap = feed(VK_LWIN, false);
			feed(VK_LWIN, true);
			auto n = feed('N', true);
			feed('N', false);
			feed(VK_LWIN, false);
			if (!tap.d.tap || n.d.chordDown != 7 || n.reached) bad << tag + "shortcuts dead after unlock";
		};
		scenario(true);
		scenario(false);
		bool rule = HotkeyManager::suppressedByLock(InputHook::KindChordDown, true) && !HotkeyManager::suppressedByLock(InputHook::KindChordUp, true)
		         && !HotkeyManager::suppressedByLock(InputHook::KindHoldUp, true) && !HotkeyManager::suppressedByLock(InputHook::KindChordDown, false);
		if (!rule) bad << "dispatch rule";
		check("lock + GlobalShortcut hooks: no shortcut while locked, either hook order, nothing stuck", bad.isEmpty(), bad.join("; "));
	}

	// ---- PamContext with a fake authenticator ---------------------------------------------------
	auto fake = std::make_shared<FakeBackend>();
	pam::setBackendForTest(fake);
	auto savedPolicy = pam::policy();
	pam::policy().failDelayMs = 0;
	pam::policy().maxFailures = 3;
	pam::policy().lockoutMs = 600;
	pam::resetRateLimitForTest();

	writeFile(base + "/pam.d/passwd", "#%PAM-1.0\nauth required pam_faillock.so preauth\nauth [success=1 default=bad] pam_unix.so nullok\n");
	writeFile(base + "/pam.d/fprint", "#%PAM-1.0\n\nauth    required    pam_fprintd.so  max-tries=1\n");
	writeFile(base + "/pam.d/howdy", "auth required pam_howdy.so\n");
	check("pam method: passwd -> password, fprint/howdy -> Windows Hello, missing dir by name",
	      pam::PamConversation::methodFor(base + "/pam.d", "passwd") == pam::PamConversation::Method::Password
	          && pam::PamConversation::methodFor(base + "/pam.d", "fprint") == pam::PamConversation::Method::Hello
	          && pam::PamConversation::methodFor(base + "/pam.d", "howdy") == pam::PamConversation::Method::Hello
	          && pam::PamConversation::methodFor("/etc/pam.d", "login") == pam::PamConversation::Method::Password
	          && pam::PamConversation::methodFor("/etc/pam.d", "fprintd.conf") == pam::PamConversation::Method::Hello,
	      {});
	check("PamError/PamResult toString match upstream",
	      pam::PamError::toString(pam::PamError::StartFailed) == "Failed to start the PAM session"
	          && pam::PamResult::toString(pam::PamResult::MaxTries) == "The authentication method has no more attempts available",
	      {});

	auto makeCtx = [&](const QString& config) {
		auto* ctx = new pam::PamContext();
		ctx->setConfigDirectory(base + "/pam.d");
		ctx->setConfig(config);
		ctx->classBegin();
		ctx->componentComplete();
		return ctx;
	};

	{ // success
		auto* ctx = makeCtx("passwd");
		Recorder rec;
		rec.attach(ctx);
		bool started = ctx->start();
		bool prompted = spinUntil([&] { return ctx->isResponseRequired(); }, 2000);
		bool promptOk = prompted && rec.messages == 1 && ctx->message() == "Password: " && !ctx->isResponseVisible() && !ctx->messageIsError();
		ctx->respond("correct horse");
		bool done = spinUntil([&] { return !rec.completed.isEmpty(); }, 3000);
		check("PamContext: prompt, respond, completed(Success), inactive", started && promptOk && done && rec.completed == QList<int> {pam::PamResult::Success}
		                                                                      && !ctx->isActive() && !ctx->isResponseRequired() && ctx->message().isEmpty(),
		      QString("started %1 prompt %2 done %3 completed %4").arg(started).arg(promptOk).arg(done).arg(rec.completed.size()));
		// Setting config while inactive works again.
		ctx->setConfig("login");
		check("PamContext: config settable after completion", ctx->config() == "login", {});
		delete ctx;
	}
	{ // wrong password, setters refused while active, hint when Hello is available
		auto* ctx = makeCtx("passwd");
		Recorder rec;
		rec.attach(ctx);
		ctx->setActive(true);
		spinUntil([&] { return ctx->isResponseRequired(); }, 2000);
		ctx->setConfig("other");
		bool refused = ctx->config() == "passwd";
		ctx->respond("wrong");
		bool done = spinUntil([&] { return !rec.completed.isEmpty(); }, 3000);
		check("PamContext: wrong password -> completed(Failed), Hello hint", done && rec.completed == QList<int> {pam::PamResult::Failed} && refused
		                                                                        && rec.lastIsError && rec.lastMessage.contains("Windows Hello"),
		      QString("done %1 refused %2 msg '%3'").arg(done).arg(refused).arg(rec.lastMessage));
		delete ctx;
	}
	{ // empty response -> Windows Hello
		auto* ctx = makeCtx("passwd");
		Recorder rec;
		rec.attach(ctx);
		ctx->start();
		spinUntil([&] { return ctx->isResponseRequired(); }, 2000);
		int before = fake->helloCalls;
		ctx->respond("");
		bool done = spinUntil([&] { return !rec.completed.isEmpty(); }, 3000);
		check("PamContext: empty password uses Windows Hello", done && rec.completed == QList<int> {pam::PamResult::Success} && fake->helloCalls == before + 1, {});
		delete ctx;
	}
	{ // empty response, no Hello -> plain (failing) check
		fake->available = false;
		auto* ctx = makeCtx("passwd");
		Recorder rec;
		rec.attach(ctx);
		ctx->start();
		spinUntil([&] { return ctx->isResponseRequired(); }, 2000);
		int pw = fake->passwordCalls;
		ctx->respond("");
		bool done = spinUntil([&] { return !rec.completed.isEmpty(); }, 3000);
		check("PamContext: empty password without Hello checks the password", done && rec.completed == QList<int> {pam::PamResult::Failed} && fake->passwordCalls == pw + 1, {});
		delete ctx;
		fake->available = true;
	}
	{ // faillock: 3 failures (two above) -> refused without a prompt, then allowed again
		auto* ctx = makeCtx("passwd");
		Recorder rec;
		rec.attach(ctx);
		ctx->start();
		spinUntil([&] { return ctx->isResponseRequired(); }, 2000);
		ctx->respond("wrong again");
		spinUntil([&] { return !rec.completed.isEmpty(); }, 3000);
		bool lockMsg = rec.lastMessage.contains("Too many failed attempts");
		rec.completed.clear();
		rec.messages = 0;
		int pw = fake->passwordCalls;
		ctx->start();
		bool refused = spinUntil([&] { return !rec.completed.isEmpty(); }, 2000);
		bool refusedOk = refused && rec.completed.first() == pam::PamResult::Failed && rec.lastIsError && !rec.lastRequired && fake->passwordCalls == pw;
		Sleep(700);
		rec.completed.clear();
		ctx->start();
		bool again = spinUntil([&] { return ctx->isResponseRequired(); }, 2000);
		ctx->respond("correct horse");
		bool ok = spinUntil([&] { return !rec.completed.isEmpty(); }, 3000) && rec.completed.first() == pam::PamResult::Success;
		check("PamContext: faillock delay after repeated failures, then allowed", lockMsg && refusedOk && again && ok,
		      QString("lockMsg %1 refused %2 again %3 ok %4").arg(lockMsg).arg(refusedOk).arg(again).arg(ok));
		delete ctx;
	}
	{ // biometric config: Hello directly; unavailable -> error(StartFailed) + completed(Error)
		auto* ctx = makeCtx("fprint");
		Recorder rec;
		rec.attach(ctx);
		ctx->start();
		bool done = spinUntil([&] { return !rec.completed.isEmpty(); }, 3000);
		bool first = done && rec.completed.first() == pam::PamResult::Success && !rec.lastRequired;
		fake->available = false;
		rec.completed.clear();
		ctx->start();
		bool done2 = spinUntil([&] { return !rec.completed.isEmpty(); }, 3000);
		bool second = done2 && rec.errors == QList<int> {pam::PamError::StartFailed} && rec.completed.first() == pam::PamResult::Error;
		fake->available = true;
		fake->helloResult = pam::HelloOutcome::Canceled;
		rec.completed.clear();
		ctx->start();
		bool third = spinUntil([&] { return !rec.completed.isEmpty(); }, 3000) && rec.completed.first() == pam::PamResult::Failed;
		fake->helloResult = pam::HelloOutcome::Success;
		check("PamContext: fprint config -> Windows Hello (success, unavailable, canceled)", first && second && third,
		      QString("%1 %2 %3").arg(first).arg(second).arg(third));
		delete ctx;
	}
	{ // abort mid-conversation: no completed afterwards
		auto* ctx = makeCtx("passwd");
		Recorder rec;
		rec.attach(ctx);
		ctx->start();
		spinUntil([&] { return ctx->isResponseRequired(); }, 2000);
		ctx->respond("correct horse");
		ctx->abort();
		bool inactive = !ctx->isActive() && !ctx->isResponseRequired();
		spinUntil([] { return false; }, 300);
		check("PamContext: abort() ends the conversation without completed()", inactive && rec.completed.isEmpty(), {});
		ctx->respond("x"); // ignored with a warning
		delete ctx;
	}
	pam::setBackendForTest(nullptr);
	pam::policy() = savedPolicy;
	pam::resetRateLimitForTest();

	// ---- capture: one frame of the primary monitor (read-only, no window) ----------------------
	{
		wayland::capture::Target t;
		t.monitor = reinterpret_cast<quintptr>(MonitorFromPoint(POINT {0, 0}, MONITOR_DEFAULTTOPRIMARY));
		MONITORINFO mi {sizeof(mi)};
		GetMonitorInfoW(reinterpret_cast<HMONITOR>(t.monitor), &mi);
		QSize want(mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top);
		QString via;
		QElapsedTimer timer;
		timer.start();
		auto img = wayland::capture::captureOnce(t, false, 2000, &via);
		bool nonEmpty = !img.isNull() && img.width() > 0 && img.height() > 0;
		// Not a blank frame: a few distinct colours on a coarse grid.
		QSet<QRgb> colours;
		if (nonEmpty) {
			for (int y = 0; y < img.height(); y += img.height() / 16 + 1)
				for (int x = 0; x < img.width(); x += img.width() / 16 + 1) colours.insert(img.pixel(x, y));
		}
		check("ScreencopyView: single frame of the primary monitor", nonEmpty && img.size() == want && colours.size() > 1,
		      QString("via %1, %2x%3 (monitor %4x%5), %6 colours, %7 ms").arg(via).arg(img.width()).arg(img.height())
		          .arg(want.width()).arg(want.height()).arg(colours.size()).arg(timer.elapsed()));

		// Live CPU stream: the first frame arrives.
		std::atomic<int> frames {0};
		QSize streamSize;
		std::mutex m;
		auto stream = wayland::capture::startStream(t, false, nullptr, [&](QImage f) {
			std::lock_guard lock(m);
			streamSize = f.size();
			frames++;
		}, {});
		bool got = spinUntil([&] { return frames.load() > 0; }, 3000);
		stream.reset();
		check("ScreencopyView: live stream delivers frames", got && streamSize == want, QString("%1 frame(s)").arg(frames.load()));

		auto test = wayland::capture::testImage(QSize(640, 360), 0);
		auto test2 = wayland::capture::testImage(QSize(640, 360), 0);
		check("ScreencopyView: deterministic --fake-data test image", !test.isNull() && test == test2, {});
	}

	// ---- QML: types load, enums and toString through the engine, ScreencopyView fake frame -----
	{
		auto dir = base + "/lock-qml";
		writeFile(dir + "/shell.qml", R"(import QtQuick
import Quickshell
import Quickshell.Wayland
import Quickshell.Services.Pam
import DesktopStudio.QmlHost

ShellRoot {
	PamContext { id: ctx; config: "passwd"; configDirectory: "assets/pam.d" }
	WlSessionLock { id: lock; WlSessionLockSurface { color: "black" } }
	PanelWindow {
		anchors { top: true; left: true; right: true }
		implicitHeight: 12
		color: "black"
		ScreencopyView { id: sc; width: 64; height: 36; captureSource: Quickshell.screens[0]; visible: false }
		Row {
			spacing: 2
			Repeater {
				model: [
					PamError.toString(PamError.StartFailed) === "Failed to start the PAM session",
					PamResult.Success === 0 && PamResult.MaxTries === 3 && PamError.InternalError === 3,
					!ctx.active && !ctx.responseRequired && ctx.config === "passwd" && ctx.configDirectory.endsWith("assets/pam.d"),
					sc.hasContent && sc.sourceSize.width > 0 && sc.implicitWidth === sc.sourceSize.width,
					SessionLockHost.lockMode() === "shell" && !SessionLockHost.guardAllowed() && !lock.locked && !lock.secure,
				]
				Rectangle { width: 10; height: 10; color: modelData ? "#00ff00" : "#ff0000" }
			}
		}
	}
}
)");
		// The probe is a separate --render process; one render that is starved of CPU (parallel
		// builds, a busy desktop) can snapshot before every binding settled. Re-render up to three
		// times and only fail when no attempt shows all indicators green.
		const char* names[] = {"PamError.toString in QML", "PamResult/PamError enums in QML", "PamContext properties in QML",
		                       "ScreencopyView fake frame + implicit size", "SessionLockHost lockMode/guard under render"};
		bool finished = false;
		int exitCode = -1;
		QString err;
		QImage img;
		bool okAll[5] {};
		QString details[5];
		int attempts = 0;
		for (; attempts < 3; attempts++) {
			auto png = dir + QString("/probe%1.png").arg(attempts);
			QProcess p;
			p.start(QCoreApplication::applicationFilePath(), {"--render", dir, png, "--size", "400x60", "--fake-data", "--time", QString::number(1500 + attempts * 1500)});
			finished = p.waitForFinished(90000);
			if (!finished) p.kill();
			exitCode = p.exitCode();
			err = QString::fromUtf8(p.readAllStandardError());
			img = QImage(png);
			bool all = !img.isNull() && finished && exitCode == 0;
			for (int i = 0; i < 5; i++) {
				okAll[i] = false;
				details[i].clear();
				if (!img.isNull()) {
					auto px = img.pixelColor(i * 12 + 5, 5);
					okAll[i] = px.green() > 200 && px.red() < 60;
					details[i] = px.name();
				}
				all = all && okAll[i];
			}
			if (all) break;
		}
		auto tries = attempts >= 3 ? QString("3 attempts") : QString("attempt %1").arg(attempts + 1);
		check("lock QML probe renders", finished && exitCode == 0 && !img.isNull(),
		      QString("exit %1, %2 %3").arg(exitCode).arg(tries, err.trimmed().right(300)));
		for (int i = 0; i < 5; i++) check(QString("lock QML: ") + names[i], okAll[i], okAll[i] ? QString() : details[i] + ", " + tries);
	}

	// ---- unlock leaves nothing behind (live bug: a transparent full-screen surface stayed alive
	// after caelestia's unlock and ate every click) ------------------------------------------------
	{
		// QML path under --render: caelestia unlocks from a PropertyAction inside the surface.
		auto dir = base + "/lock-cycle";
		writeFile(dir + "/shell.qml", R"(import QtQuick
import Quickshell
import Quickshell.Wayland
import DesktopStudio.QmlHost

ShellRoot {
	id: shell
	property int destroyedSurfaces: 0
	property bool wasLocked: false
	WlSessionLock {
		id: lock
		WlSessionLockSurface {
			color: "transparent"
			Component.onDestruction: shell.destroyedSurfaces++
			SequentialAnimation { id: unlockAnim; PauseAnimation { duration: 50 } PropertyAction { target: lock; property: "locked"; value: false } }
			Timer { interval: 200; running: true; onTriggered: unlockAnim.start() }
		}
	}
	Timer { interval: 100; running: true; onTriggered: { lock.locked = true; shell.wasLocked = lock.secure } }
	PanelWindow {
		anchors { top: true; left: true; right: true }
		implicitHeight: 12
		color: "black"
		Row {
			spacing: 2
			Repeater {
				model: [
					shell.wasLocked && !lock.locked && shell.destroyedSurfaces === 1,
					lock.surfaces.length === 0 && SessionLockHost.visibleSurfaceWindows() === 0 && !SessionLockHost.engaged,
				]
				Rectangle { width: 10; height: 10; color: modelData ? "#00ff00" : "#ff0000" }
			}
		}
	}
}
)");
		const char* names[] = {"unlock from inside the surface destroys every surface", "after unlock: no surface left, visible or engaged"};
		bool ok[2] {};
		QString detail;
		for (int attempt = 0; attempt < 3 && !(ok[0] && ok[1]); attempt++) {
			auto png = dir + QString("/cycle%1.png").arg(attempt);
			QProcess p;
			p.start(QCoreApplication::applicationFilePath(), {"--render", dir, png, "--size", "200x40", "--fake-data", "--time", QString::number(1500 + attempt * 1500)});
			if (!p.waitForFinished(90000)) p.kill();
			QImage img(png);
			detail = QString("exit %1, attempt %2 %3").arg(p.exitCode()).arg(attempt + 1).arg(QString::fromUtf8(p.readAllStandardError()).trimmed().right(200));
			for (int i = 0; i < 2; i++) {
				auto px = img.isNull() ? QColor() : img.pixelColor(i * 12 + 5, 5);
				ok[i] = !img.isNull() && px.green() > 200 && px.red() < 60;
			}
		}
		for (int i = 0; i < 2; i++) check(QString("lock cycle: ") + names[i], ok[i], ok[i] ? QString() : detail);

		// Hook and timer teardown (the lock's keyboard hook thread is started and stopped; no
		// foreground is taken and no window is shown).
		{
			SessionLockHost host;
			QString d;
			auto cycled = host.selfTestHookCycle(&d);
			host.release();
			check("lock release: keyboard hook thread and foreground timer are gone", cycled && !host.guardsAlive() && !sessionLockEngaged(), d);
		}

		// Native windows, real --run path (guards off: no hook, no foreground, nothing locked): a
		// transparent full-screen lock surface appears, the shell unlocks itself, and afterwards no
		// window of that process may still cover the screen.
		auto shellDir = base + "/shells/lockcycle";
		writeFile(shellDir + "/shell.json", R"({"version":1,"id":"lockcycle","name":"Lock cycle","entry":"shell.qml","acknowledged":true,"lockMode":"shell","lockTakeover":false})");
		writeFile(shellDir + "/config/shell.qml", R"(import QtQuick
import Quickshell
import Quickshell.Wayland
ShellRoot {
	WlSessionLock {
		id: lock
		WlSessionLockSurface {
			color: "transparent"
			SequentialAnimation { id: unlockAnim; PauseAnimation { duration: 50 } PropertyAction { target: lock; property: "locked"; value: false } }
			Timer { interval: 600; running: true; onTriggered: unlockAnim.start() }
		}
	}
	Timer { interval: 300; running: true; onTriggered: lock.locked = true }
}
)");
		auto countFullScreen = [](DWORD pid) {
			struct Ctx {
				DWORD pid;
				int n;
			} ctx {pid, 0};
			EnumWindows([](HWND h, LPARAM lp) -> BOOL {
				auto* c = reinterpret_cast<Ctx*>(lp);
				DWORD wp = 0;
				GetWindowThreadProcessId(h, &wp);
				if (wp != c->pid || !IsWindowVisible(h)) return TRUE;
				RECT r {};
				GetWindowRect(h, &r);
				MONITORINFO mi {sizeof(mi)};
				GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi);
				if (r.left <= mi.rcMonitor.left && r.top <= mi.rcMonitor.top && r.right >= mi.rcMonitor.right && r.bottom >= mi.rcMonitor.bottom) c->n++;
				return TRUE;
			}, reinterpret_cast<LPARAM>(&ctx));
			return ctx.n;
		};
		QProcess run;
		auto env = QProcessEnvironment::systemEnvironment();
		env.insert("QMLHOST_NO_LOCK_GUARD", "1");
		env.insert("QMLHOST_NO_INPUT_HOOK", "1");
		env.insert("QMLHOST_NO_POWER", "1");
		env.insert("QMLHOST_NO_LOCK_TAKEOVER", "1");
		run.setProcessEnvironment(env);
		run.start(QCoreApplication::applicationFilePath(), {"--run", shellDir, "--parent", QString::number(GetCurrentProcessId())});
		bool started = run.waitForStarted(10000);
		auto pid = started ? static_cast<DWORD>(run.processId()) : 0;
		bool seen = started && spinUntil([&] { return countFullScreen(pid) > 0; }, 30000);
		bool gone = seen && spinUntil([&] { return countFullScreen(pid) == 0; }, 5000);
		// Stays gone (the deferred delete and the 400 ms sweep have run).
		if (gone) {
			QElapsedTimer t;
			t.start();
			while (t.elapsed() < 800 && gone) {
				gone = countFullScreen(pid) == 0;
				QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
				Sleep(20);
			}
		}
		run.kill();
		run.waitForFinished(5000);
		check("lock cycle (--run): no full-screen lock window is left after unlock", seen && gone,
		      QString("surface seen %1, gone after unlock %2").arg(seen).arg(gone));

		// Failsafe (GUI-thread part) with nothing locked: releases and reports, touches nothing.
		int touched = emergencyRelease();
		check("failsafe (Ctrl+Alt+Shift+Q) release runs with nothing locked", touched == 0 && !sessionLockEngaged(), QString("%1 window(s)").arg(touched));
	}
}

} // namespace qmlhost
