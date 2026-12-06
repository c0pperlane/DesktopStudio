// --self-test checks for the Win-key hardening and the native-lock takeover. Everything uses
// synthetic key events and FileBackend (src/win/locksettings.hpp): no real registry or power
// setting is written, no hook is installed, the session is never locked. The only real-system
// calls are read-only (Win32Backend::read of two settings, the machine policy check).
#include <array>
#include <functional>

#include <windows.h>

#include <qcoreapplication.h>
#include <qdir.h>
#include <qelapsedtimer.h>
#include <qfileinfo.h>
#include <qjsonobject.h>
#include <qprocess.h>

#include "host/nativelock.hpp"
#include "modules/desktop/startguardlogic.hpp"
#include "modules/desktop/winkeys.hpp"
#include "modules/wayland/screencopy.hpp"
#include "win/locksettings.hpp"

namespace qmlhost {

using CheckFn = std::function<void(const QString&, bool, const QString&)>;

namespace {

namespace ls = locksettings;
using desktop::WinKeyStateMachine;

struct Ev {
	unsigned vk;
	bool down;
};

QString feedAll(WinKeyStateMachine& m, std::initializer_list<Ev> evs, int* taps = nullptr, int* locks = nullptr, int* masks = nullptr,
                int* swallowed = nullptr) {
	QString trace;
	for (const auto& e: evs) {
		auto d = m.feed(e.vk, e.down, false);
		if (taps && d.tap) (*taps)++;
		if (locks && d.lock) (*locks)++;
		if (masks && d.injectMask) (*masks)++;
		if (swallowed && d.swallow) (*swallowed)++;
		trace += QString("%1%2%3 ").arg(e.vk, 0, 16).arg(e.down ? "v" : "^").arg(d.swallow ? "x" : "");
	}
	return trace;
}

std::wstring w(const QString& s) { return QDir::toNativeSeparators(s).toStdWString(); }

} // namespace

void nativeLockSelfTest(const CheckFn& check, const QString& base) {
	// ---- Win-key state machine: fast taps, Ctrl+Esc, Win+click, Win+L ---------------------------
	{
		WinKeyStateMachine m;
		m.tapEnabled = true;
		m.ctrlEscTap = true;
		int taps = 0, masks = 0;
		// Ten very fast taps, including an overlapping L/R Win.
		for (int i = 0; i < 10; i++) feedAll(m, {{VK_LWIN, true}, {VK_LWIN, false}}, &taps, nullptr, &masks);
		feedAll(m, {{VK_LWIN, true}, {VK_RWIN, true}, {VK_LWIN, false}, {VK_RWIN, false}}, &taps, nullptr, &masks);
		check("Win tap: 11 fast taps fire 11 times, each masked (Start stays closed)", taps == 11 && masks == 11, QString("%1 taps, %2 masks").arg(taps).arg(masks));

		taps = 0;
		int swallowed = 0;
		auto t = feedAll(m, {{VK_LCONTROL, true}, {VK_ESCAPE, true}, {VK_ESCAPE, true}, {VK_ESCAPE, false}, {VK_LCONTROL, false}}, &taps, nullptr, nullptr, &swallowed);
		check("Ctrl+Esc opens the shell (swallowed down, repeat and up; Start stays closed)", taps == 1 && swallowed == 3, t);
		taps = 0;
		feedAll(m, {{VK_LCONTROL, true}, {VK_LSHIFT, true}, {VK_ESCAPE, true}, {VK_ESCAPE, false}, {VK_LSHIFT, false}, {VK_LCONTROL, false}}, &taps);
		check("Ctrl+Shift+Esc stays Task Manager's", taps == 0, {});

		// Win held + mouse click (caelestia's Super+drag): not a tap, but still masked.
		taps = masks = 0;
		m.feed(VK_LWIN, true, false);
		m.mouseButton();
		auto up = m.feed(VK_LWIN, false, false);
		check("Win held + click: no tap, Win release masked", !up.tap && up.injectMask && up.swallow, {});

		// Win+L with the lock chord (DisableLockWorkstation set): swallowed, lock fires, Win masked.
		m.lockChord = true;
		int locks = 0;
		taps = masks = swallowed = 0;
		feedAll(m, {{VK_LWIN, true}, {'L', true}, {'L', false}, {VK_LWIN, false}}, &taps, &locks, &masks, &swallowed);
		check("Win+L -> the shell's lock (L swallowed, Win masked, no tap)", locks == 1 && taps == 0 && masks == 1 && swallowed == 3,
		      QString("locks %1 taps %2 masks %3 swallowed %4").arg(locks).arg(taps).arg(masks).arg(swallowed));
		m.lockChord = false;
		locks = 0;
		swallowed = 0;
		feedAll(m, {{VK_LWIN, true}, {'L', true}, {'L', false}, {VK_LWIN, false}}, nullptr, &locks, nullptr, &swallowed);
		check("Win+L without the takeover stays Windows'", locks == 0 && swallowed == 0, {});
		// Locked: transparent (the lock's own filter decides).
		m.lockChord = true;
		auto ld = m.feed('L', true, false, true);
		check("Win+L while the shell lock is up: not handled again", !ld.lock && !ld.swallow, {});
	}

	// ---- Key-ups lost to the secure desktop (Win+L locked Windows, Ctrl+Alt+Del, UAC) --------------
	{
		using desktop::HookChord;
		using desktop::KmWin;
		auto fresh = [] {
			WinKeyStateMachine m;
			m.tapEnabled = true;
			m.lockChord = true;
			m.chords = {HookChord {KmWin, 'N', 7}}; // caelestia:sidebar
			return m;
		};
		// Physical keyboard: what GetAsyncKeyState would say (nothing held after the unlock).
		std::array<bool, 256> phys {};
		auto physDown = [&phys](unsigned vk) { return phys[vk]; };

		// Without the cross-check: Win down, L (lock), Win up eaten by the lock screen, then N.
		auto stuck = fresh();
		stuck.feed(VK_LWIN, true, false);
		auto l = stuck.feed('L', true, false);
		auto nStuck = stuck.feed('N', true, false);
		check("lost Win key-up: the bug (N alone fires Win+N without the physical cross-check)", l.lock && nStuck.chordDown == 7, {});

		// With it: the next key event clears the stale Win first.
		auto m = fresh();
		m.feed(VK_LWIN, true, false);
		m.feed('L', true, false);
		auto rc = m.reconcile(physDown, 'N');
		auto n = m.feed('N', true, false);
		auto nUp = m.feed('N', false, false);
		check("lost Win key-up: cleared on the next key (N is a plain N, no sidebar, no mask)",
		      (rc.clearedMods & KmWin) && rc.winSessionEnded && !n.swallow && n.chordDown == 0 && !nUp.swallow && !nUp.injectMask && !(m.mods() & KmWin),
		      QString("cleared %1 ended %2 chord %3").arg(rc.clearedMods).arg(rc.winSessionEnded).arg(n.chordDown));

		// The L whose key-up was lost is a new press later (not an "auto-repeat" to swallow).
		auto l2 = m.feed('L', true, false);
		check("lost L key-up: the next L reaches the app", !l2.swallow && !l2.lock, {});

		// Win still physically held: nothing is cleared, the chord still works.
		auto held = fresh();
		phys[VK_LWIN] = true;
		held.feed(VK_LWIN, true, false);
		auto rcHeld = held.reconcile(physDown, 'N');
		auto nHeld = held.feed('N', true, false);
		phys[VK_LWIN] = false;
		check("cross-check keeps a Win that is really held (Win+N still opens the sidebar)", rcHeld.clearedMods == 0 && nHeld.chordDown == 7 && nHeld.swallow, {});

		// The 1 s timeout path (no key at all after the unlock): Win is dropped, no tap on its own.
		auto t = fresh();
		t.feed(VK_LWIN, true, false);
		auto rcT = t.reconcile(physDown);
		auto lateUp = t.feed(VK_LWIN, false, false); // a key-up that shows up after all
		check("timeout check drops the stale Win; a late Win up is no tap and injects no 0xE8 mask",
		      (rcT.clearedMods & KmWin) && !lateUp.tap && !lateUp.injectMask && !lateUp.swallow, {});

		// Mask state: Win+chord pressed, Win up lost: the 0xE8 mask is not owed any more.
		auto mk = fresh();
		mk.feed(VK_LWIN, true, false);
		mk.feed('N', true, false); // chord: mask owed on the Win release
		mk.reconcile(physDown);
		auto nextWin = mk.feed(VK_LWIN, true, false);
		auto nextUp = mk.feed(VK_LWIN, false, false);
		check("mask owed before the lost key-up is dropped; the next Win tap is a clean tap",
		      !nextWin.swallow && nextUp.tap && nextUp.injectMask, {});

		// Hold (end_4 Win:hold): a dropped Win reports its release.
		auto h = fresh();
		h.holdEnabled = true;
		h.feed(VK_LWIN, true, false);
		auto rcH = h.reconcile(physDown);
		check("Win:hold: a Win dropped by the cross-check reports the hold release", rcH.holdUp, {});

		// Stale Ctrl (Ctrl+Alt+Del): cleared, so Ctrl+Esc logic does not fire on a plain Esc.
		auto c = fresh();
		c.ctrlEscTap = true;
		c.feed(VK_LCONTROL, true, false);
		c.feed(VK_LMENU, true, false);
		c.reconcile(physDown, VK_ESCAPE);
		auto esc = c.feed(VK_ESCAPE, true, false);
		check("lost Ctrl/Alt key-ups (Ctrl+Alt+Del): a later Esc is just Esc", !esc.tap && !esc.swallow && c.mods() == 0, {});

		// resync after the input desktop came back: Win not held = clean slate.
		auto r = fresh();
		r.feed(VK_LWIN, true, false);
		r.feed('L', true, false);
		r.resync(false);
		auto nAfter = r.feed('N', true, false);
		check("input desktop back (unlock): resync clears held keys and swallowed L", nAfter.chordDown == 0 && !r.isDown('L') && !r.winSessionActive(), {});
	}

	// ---- One-shot screen capture behind Windows' lock -------------------------------------------
	{
		using wayland::ScreencopyView;
		QImage black(320, 200, QImage::Format_RGB32);
		black.fill(Qt::black);
		QImage desk = black;
		desk.setPixel(100, 50, qRgb(40, 90, 200));
		for (int y = 0; y < 200; y += 7) for (int x = 0; x < 320; x += 5) desk.setPixel(x, y, qRgb(30 + x % 100, 60, 90));
		check("screen capture: a black frame (secure desktop) is unusable, a desktop frame is fine",
		      ScreencopyView::looksBlank(black) && !ScreencopyView::looksBlank(desk) && ScreencopyView::looksBlank(QImage()), {});
		check("screen capture: retries while Windows is locked (10 min), black frames 4 times, then gives up",
		      ScreencopyView::retryDelay(true, 0, 0) == 500 && ScreencopyView::retryDelay(true, 1199, 9) == 500 && ScreencopyView::retryDelay(true, 1200, 0) == -1
		          && ScreencopyView::retryDelay(false, 0, 0) == 250 && ScreencopyView::retryDelay(false, 0, 3) == 1000 && ScreencopyView::retryDelay(false, 0, 4) == -1,
		      {});
		constexpr quintptr kFakeMonitor = 0x5150F00D; // not a real HMONITOR: only the cache is used
		ScreencopyView::rememberMonitorFrame(kFakeMonitor, desk);
		check("screen capture: the last good frame per monitor is kept for the lock's blur",
		      ScreencopyView::lastMonitorFrame(kFakeMonitor) == desk && ScreencopyView::lastMonitorFrame(kFakeMonitor + 1).isNull(), {});
	}

	// ---- Start guard decisions --------------------------------------------------------------------
	{
		using namespace desktop::startguard;
		check("start guard: classify Start / Search / taskbar / ours",
		      classify("startmenuexperiencehost.exe", "Windows.UI.Core.CoreWindow", false) == WindowKind::Start
		          && classify("searchhost.exe", "Windows.UI.Core.CoreWindow", false) == WindowKind::Search
		          && classify("explorer.exe", "Shell_TrayWnd", false) == WindowKind::Shell
		          && classify("explorer.exe", "CabinetWClass", false) == WindowKind::Other && classify("x.exe", "y", true) == WindowKind::Ours,
		      {});
		Input start;
		start.kind = WindowKind::Start;
		auto clicked = start;
		clicked.sinceMouse = 100;
		auto leaked = start;
		leaked.sinceHookTap = 200;
		auto missed = start; // elevated window in front: the hook saw nothing
		auto missedLocked = start;
		missedLocked.locked = true;
		check("start guard: Start clicked -> left open; mask leaked -> closed; key not seen -> closed + launcher",
		      decide(clicked) == Action::None && decide(leaked) == Action::Dismiss && decide(missed) == Action::DismissAndTap
		          && decide(missedLocked) == Action::Dismiss,
		      {});
		Input search;
		search.kind = WindowKind::Search;
		auto searchAfterTap = search;
		searchAfterTap.sinceHookTap = 100;
		check("start guard: Win+S search stays, search right after a tap closes", decide(search) == Action::None && decide(searchAfterTap) == Action::Dismiss, {});
		Input handoff;
		handoff.kind = WindowKind::Other;
		handoff.keeping = true;
		handoff.isPreTapForeground = true;
		auto otherApp = handoff;
		otherApp.isPreTapForeground = false;
		auto userMoved = handoff;
		userMoved.keeping = false;
		check("focus keeper: Start's handoff back to the previous window is undone, a different app or user action is not",
		      decide(handoff) == Action::Reclaim && decide(otherApp) == Action::None && decide(userMoved) == Action::None, {});
		check("hook health: input newer than the hooks saw -> reinstall; not while elevated / other desktop / idle",
		      hookLooksDead(10000, 8000, 10500, false, false) && !hookLooksDead(10000, 9800, 10500, false, false)
		          && !hookLooksDead(10000, 8000, 10500, true, false) && !hookLooksDead(10000, 8000, 10500, false, true)
		          && !hookLooksDead(10000, 8000, 10050, false, false) && hookLooksDead(5, 0xFFFFF000u, 400, false, false),
		      {});
	}

	// ---- takeover option + lock events ------------------------------------------------------------
	check("lockTakeover: default on for lockMode shell, off for windows or when false",
	      nativelock::takeoverWanted(QJsonObject {}) && nativelock::takeoverWanted(QJsonObject {{"lockMode", "shell"}, {"lockTakeover", true}})
	          && !nativelock::takeoverWanted(QJsonObject {{"lockMode", "windows"}})
	          && !nativelock::takeoverWanted(QJsonObject {{"lockMode", "shell"}, {"lockTakeover", false}}),
	      {});
	using nativelock::Event;
	check("takeover locks on Win+L, sleep, user switch / RDP; display off only on Modern Standby",
	      nativelock::locksOn(Event::WinL, false) && nativelock::locksOn(Event::Suspend, false) && nativelock::locksOn(Event::ConsoleDisconnect, false)
	          && nativelock::locksOn(Event::RemoteConnect, false) && !nativelock::locksOn(Event::DisplayOff, false)
	          && nativelock::locksOn(Event::DisplayOff, true) && !nativelock::locksOn(Event::SessionLock, false)
	          && !nativelock::locksOn(Event::Resume, true),
	      {});
	check("takeover is never active in the self-test", !nativelock::allowedHere(), {});

	// ---- settings: desired values ---------------------------------------------------------------
	{
		ls::Value out;
		bool a = ls::desiredValue(ls::Knob::DisableLockWorkstation, ls::Value {}, false, out) && out.same(ls::Value::dword(1));
		bool b = !ls::desiredValue(ls::Knob::DisableLockWorkstation, ls::Value::dword(1), false, out);
		bool c = ls::desiredValue(ls::Knob::ScreenSaverIsSecure, ls::Value::string(L"1"), false, out) && out.same(ls::Value::string(L"0"));
		bool d = !ls::desiredValue(ls::Knob::ScreenSaverIsSecure, ls::Value {}, false, out);
		bool e = !ls::desiredValue(ls::Knob::DynamicLock, ls::Value::dword(0), false, out) && ls::desiredValue(ls::Knob::DynamicLock, ls::Value::dword(1), false, out);
		bool f = !ls::desiredValue(ls::Knob::DelayLockInterval, ls::Value {}, false, out)
		      && ls::desiredValue(ls::Knob::DelayLockInterval, ls::Value::dword(0), true, out) && out.dw == 0xFFFFFFFFu;
		bool g = ls::desiredValue(ls::Knob::ConsoleLockAC, ls::Value::dword(1), false, out) && out.dw == 0
		      && !ls::desiredValue(ls::Knob::ConsoleLockDC, ls::Value::dword(0), false, out);
		check("takeover target values (Win+L off, screen saver / Dynamic Lock / wake sign-in off, Modern Standby 'never')", a && b && c && d && e && f && g, {});
	}

	// ---- apply / restore with the fake backend ----------------------------------------------------
	auto dir = base + "/nativelock";
	QDir(dir).removeRecursively();
	QDir().mkpath(dir);
	const std::wstring scheme = L"{381b4222-f694-41f0-9685-ff5bb260df2e}";
	auto freshFake = [&](const QString& name) {
		auto path = w(dir + "/" + name);
		DeleteFileW(path.c_str());
		ls::FileBackend fb(path);
		fb.setActiveScheme(scheme);
		fb.set(ls::Knob::ScreenSaverIsSecure, {}, ls::Value::string(L"1"));
		fb.set(ls::Knob::DynamicLock, {}, ls::Value::dword(1));
		fb.set(ls::Knob::ConsoleLockAC, scheme, ls::Value::dword(1));
		fb.set(ls::Knob::ConsoleLockDC, scheme, ls::Value::dword(1));
		// DisableLockWorkstation and DelayLockInterval absent.
		return path;
	};
	std::vector<ls::Knob> all(std::begin(ls::kAllKnobs), std::end(ls::kAllKnobs));
	auto alwaysDead = [](DWORD, std::uint64_t) { return false; };
	auto alwaysAlive = [](DWORD, std::uint64_t) { return true; };
	{
		auto fakePath = freshFake("fake1.txt");
		auto state = w(dir + "/state1.txt");
		ls::FileBackend fb(fakePath);
		bool stateFirst = true;
		fb.onWrite = [&](ls::Knob k, const ls::Value&) {
			ls::State s;
			bool has = false;
			if (ls::loadState(state, s))
				for (const auto& e: s.entries) has = has || e.knob == k;
			stateFirst = stateFirst && has;
		};
		auto r = ls::apply(fb, state, 4242, 77, all, alwaysDead);
		fb.onWrite = nullptr;
		check("takeover apply: 5 settings changed (DelayLockInterval only on Modern Standby)", r.applied == 5 && r.failed == 0,
		      QString("applied %1 failed %2").arg(r.applied).arg(r.failed));
		check("takeover apply: the original of every setting is on disk before it is changed", stateFirst, {});
		check("takeover apply: values while the shell runs",
		      fb.get(ls::Knob::DisableLockWorkstation).same(ls::Value::dword(1)) && fb.get(ls::Knob::ScreenSaverIsSecure).same(ls::Value::string(L"0"))
		          && fb.get(ls::Knob::DynamicLock).same(ls::Value::dword(0)) && fb.get(ls::Knob::ConsoleLockAC, scheme).dw == 0
		          && fb.get(ls::Knob::ConsoleLockDC, scheme).dw == 0 && !fb.get(ls::Knob::DelayLockInterval).exists,
		      {});
		// Meanwhile the user turns the screen saver lock back on themselves (= the original) and sets
		// DisableLockWorkstation to 0; then a clean stop.
		fb.set(ls::Knob::ScreenSaverIsSecure, {}, ls::Value::string(L"1"));
		fb.set(ls::Knob::DisableLockWorkstation, {}, ls::Value::dword(0));
		auto rr = ls::restoreOwnedBy(fb, state, 4242);
		check("takeover restore: exact originals, the user's own change kept, state file removed",
		      rr.restored == 3 && rr.kept == 1 && fb.get(ls::Knob::DisableLockWorkstation).same(ls::Value::dword(0)) && fb.get(ls::Knob::DynamicLock).same(ls::Value::dword(1))
		          && fb.get(ls::Knob::ConsoleLockAC, scheme).dw == 1 && fb.get(ls::Knob::ScreenSaverIsSecure).same(ls::Value::string(L"1"))
		          && !ls::fileExists(state),
		      QString("restored %1 kept %2").arg(rr.restored).arg(rr.kept));
		auto again = ls::restoreOwnedBy(fb, state, 4242);
		check("takeover restore is idempotent", again.restored == 0 && again.failed == 0, {});
	}
	{
		// Modern Standby + a write that fails (policy / access denied).
		auto fakePath = freshFake("fake2.txt");
		auto state = w(dir + "/state2.txt");
		ls::FileBackend fb(fakePath);
		fb.setModernStandby(true);
		fb.deny(ls::Knob::DynamicLock);
		auto r = ls::apply(fb, state, 1, 1, all, alwaysDead);
		ls::State s;
		ls::loadState(state, s);
		bool noDenied = true;
		for (const auto& e: s.entries) noDenied = noDenied && e.knob != ls::Knob::DynamicLock;
		check("takeover apply: a setting that cannot be written is left alone and not recorded; Modern Standby adds DelayLockInterval",
		      r.applied == 5 && r.failed == 1 && noDenied && fb.get(ls::Knob::DelayLockInterval).dw == 0xFFFFFFFFu, QString("applied %1 failed %2").arg(r.applied).arg(r.failed));
		ls::restoreOwnedBy(fb, state, 1);
		check("takeover restore after a partial apply", !fb.get(ls::Knob::DelayLockInterval).exists && !ls::fileExists(state), {});
	}
	{
		// Crash recovery: the owner died (TerminateProcess) -> the next start restores; a live owner
		// is never overridden.
		auto fakePath = freshFake("fake3.txt");
		auto state = w(dir + "/state3.txt");
		ls::FileBackend fb(fakePath);
		ls::apply(fb, state, 900, 9, all, alwaysDead);
		auto busy = ls::apply(fb, state, 901, 10, all, alwaysAlive);
		auto notStale = ls::restoreStale(fb, state, alwaysAlive);
		check("takeover: a second host does not take over while the owner lives", busy.busy && notStale.restored == 0 && ls::fileExists(state), {});
		auto stale = ls::restoreStale(fb, state, alwaysDead);
		check("crash recovery at start: stale settings of a dead host are restored",
		      stale.restored == 5 && !fb.get(ls::Knob::DisableLockWorkstation).exists && fb.get(ls::Knob::ConsoleLockDC, scheme).dw == 1 && !ls::fileExists(state),
		      QString("restored %1").arg(stale.restored));
		// Corrupt / foreign file: left alone.
		ls::writeFileText(state, L"not a state file\n");
		auto junk = ls::restoreStale(fb, state, alwaysDead);
		check("crash recovery ignores a file that is not a state file", junk.restored == 0 && ls::fileExists(state), {});
		DeleteFileW(state.c_str());
	}

	// ---- real TerminateProcess + QmlHost.exe --lock-guardian / next start (fake backend) -------------
	{
		auto launcher = QCoreApplication::applicationDirPath() + "/../QmlHost.exe";
		auto fakePath = freshFake("fake4.txt");
		auto state = w(dir + "/state4.txt");
		auto runVictim = [](QProcess& p) {
			p.start(qEnvironmentVariable("ComSpec", "C:\\Windows\\System32\\cmd.exe"), {"/q", "/k"}); // waits on its stdin pipe
			return p.waitForStarted(5000);
		};
		auto ownerOf = [](QProcess& p, DWORD& pid, std::uint64_t& created) {
			pid = static_cast<DWORD>(p.processId());
			HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
			created = h ? ls::processCreated(h) : 0;
			if (h) CloseHandle(h);
		};
		if (!QFileInfo(launcher).isFile()) {
			check("crash guardian: QmlHost.exe --lock-guardian restores after TerminateProcess (SKIP: no launcher next to qt\\)", true, {});
		} else {
			QProcess victim;
			bool started = runVictim(victim);
			DWORD pid = 0;
			std::uint64_t created = 0;
			ownerOf(victim, pid, created);
			ls::FileBackend fb(fakePath);
			auto r = ls::apply(fb, state, pid, created, all);
			QProcess guardian;
			auto env = QProcessEnvironment::systemEnvironment();
			env.insert("QMLHOST_NATIVE_LOCK_FAKE", QString::fromStdWString(fakePath));
			env.insert("QMLHOST_NATIVE_LOCK_STATE", QString::fromStdWString(state));
			guardian.setProcessEnvironment(env);
			guardian.start(launcher, {"--lock-guardian", QString::number(pid)});
			bool gStarted = guardian.waitForStarted(5000);
			Sleep(300);
			bool stillApplied = fb.get(ls::Knob::DisableLockWorkstation).same(ls::Value::dword(1));
			HANDLE vh = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
			if (vh) {
				TerminateProcess(vh, 1);
				CloseHandle(vh);
			}
			bool gExited = guardian.waitForFinished(10000);
			victim.waitForFinished(2000);
			check("crash guardian: QmlHost.exe --lock-guardian restores the settings after TerminateProcess of the host",
			      started && gStarted && r.applied == 5 && stillApplied && gExited && !fb.get(ls::Knob::DisableLockWorkstation).exists
			          && fb.get(ls::Knob::ConsoleLockAC, scheme).dw == 1 && !ls::fileExists(state),
			      QString("applied %1, held while alive %2, guardian exit %3: %4").arg(r.applied).arg(stillApplied).arg(gExited)
			          .arg(QString::fromUtf8(guardian.readAllStandardError()).trimmed().right(200)));
		}
		// Everything killed (guardian too): the next start's restoreStale repairs it.
		QProcess victim;
		runVictim(victim);
		DWORD pid = 0;
		std::uint64_t created = 0;
		ownerOf(victim, pid, created);
		ls::FileBackend fb(fakePath);
		ls::apply(fb, state, pid, created, all);
		victim.kill(); // TerminateProcess
		victim.waitForFinished(5000);
		auto rr = ls::restoreStale(fb, state); // real processAlive(): the pid is gone
		check("crash recovery: a host killed with TerminateProcess leaves stale settings, the next start restores them",
		      rr.restored == 5 && !fb.get(ls::Knob::DisableLockWorkstation).exists && !ls::fileExists(state), QString("restored %1").arg(rr.restored));
	}

	// ---- read-only real checks ------------------------------------------------------------------------
	{
		ls::Win32Backend real;
		ls::Value dlw;
		ls::Value cl;
		auto scope = real.scope(ls::Knob::ConsoleLockAC);
		bool okRead = real.read(ls::Knob::DisableLockWorkstation, {}, dlw) && !scope.empty() && real.read(ls::Knob::ConsoleLockAC, scope, cl);
		auto warnings = nativelock::policyWarnings();
		check("takeover settings readable (read-only: DisableLockWorkstation, CONSOLELOCK of the active scheme)", okRead,
		      QString("DisableLockWorkstation %1, CONSOLELOCK AC %2, Modern Standby %3, %4 policy warning(s)")
		          .arg(QString::fromStdWString(dlw.text()), QString::fromStdWString(cl.text()))
		          .arg(real.modernStandby())
		          .arg(warnings.size()));
	}
}

} // namespace qmlhost
