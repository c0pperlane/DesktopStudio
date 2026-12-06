// Game mode self-test (pure: synthetic window descriptors and key events; no window is moved, no
// hook is installed, no real game is started).

#include <functional>

#include <qstring.h>

#include <windows.h>

#include "gamemode.hpp"
#include "modules/desktop/hotkeys.hpp"
#include "modules/desktop/winkeys.hpp"
#include "modules/hyprland/hyprland.hpp"
#include "wm/layout.hpp"
#include "wm/policy.hpp"

namespace qmlhost {

void gameModeSelfTest(const std::function<void(const QString&, bool, const QString&)>& check, const QString& /*base*/) {
	using namespace gamemode;
	const Rect mon1 {0, 0, 2560, 1600};
	const Rect mon2 {2560, 0, 4480, 1080};
	auto game = [&](Rect mon) {
		WindowDesc w;
		w.exists = true;
		w.winClass = "WINDOWSCLIENT";
		w.exeBase = "robloxplayerbeta";
		w.style = WS_POPUP | WS_VISIBLE;
		w.rect = mon;
		w.monitor = mon;
		return w;
	};
	auto kindOf = [](const WindowDesc& w) {
		QString why;
		auto k = classify(w, &why);
		return QString("%1 (%2)").arg(QString::fromLatin1(kindName(k)), why);
	};

	// ---- classification ------------------------------------------------------------------------
	{
		auto w = game(mon1);
		check("game mode: borderless pop-up covering its monitor is full-screen", classify(w) == Kind::Borderless, kindOf(w));
	}
	{
		auto w = game(mon1);
		w.style = WS_OVERLAPPED | WS_VISIBLE | WS_CLIPCHILDREN; // caption bits stripped (GTA borderless, F11 browser)
		w.winClass = "Chrome_WidgetWin_1";
		w.exeBase = "chrome";
		check("game mode: F11 browser / captionless window covering its monitor is full-screen", classify(w) == Kind::Borderless, kindOf(w));
	}
	{
		auto w = game(mon2);
		check("game mode: borderless window on the second monitor is full-screen", classify(w) == Kind::Borderless, kindOf(w));
	}
	{
		auto w = game(mon1);
		w.style = WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_MAXIMIZE;
		w.maximized = true;
		w.rect = {-8, -8, 2568, 1528}; // frame hangs over the edges (work area above the bar)
		w.monitor = mon1;
		bool a = classify(w) == Kind::None;
		w.rect = {-8, -8, 2568, 1608}; // auto-hide taskbar: covers the whole monitor
		bool b = classify(w) == Kind::None;
		w.quns = QunsBusy;
		bool c = classify(w) == Kind::None;
		check("game mode: maximised window with a title bar is not full-screen", a && b && c, kindOf(w));
	}
	{
		auto w = game(mon1);
		w.style = WS_OVERLAPPEDWINDOW | WS_VISIBLE;
		w.rect = {100, 100, 1300, 900};
		bool a = classify(w) == Kind::None;
		auto p = game(mon1);
		p.rect = {0, 0, 2560, 1500}; // pop-up that leaves a strip
		bool b = classify(p) == Kind::None;
		check("game mode: windowed app and a pop-up short of the monitor are not full-screen", a && b, kindOf(p));
	}
	{
		auto w = game(mon1);
		w.style = WS_OVERLAPPEDWINDOW | WS_VISIBLE;
		bool a = classify(w) == Kind::None;
		w.quns = QunsBusy;
		bool b = classify(w) == Kind::Borderless;
		check("game mode: captioned window covering its monitor counts only with QUNS_BUSY", a && b, kindOf(w));
	}
	{
		auto w = game(mon1);
		w.rect = {0, 0, 1920, 1080}; // exclusive mode: rect may not match the desktop monitor rect
		w.quns = QunsD3DFullScreen;
		check("game mode: exclusive D3D full-screen app is full-screen", classify(w) == Kind::Exclusive, kindOf(w));
	}
	{
		auto w = game(mon1);
		w.ownProcess = true;
		w.winClass = "Qt6110QWindowToolSaveBits";
		w.exeBase = "qmlhostcore";
		bool a = classify(w) == Kind::None;
		w.quns = QunsD3DFullScreen;
		bool b = classify(w) == Kind::None;
		auto s = game(mon1);
		s.desktopStudio = true;
		s.exeBase = "panels";
		bool c = classify(s) == Kind::None;
		check("game mode: our own windows (bars, lock surfaces) and Desktop Studio's are never full-screen", a && b && c, kindOf(w));
	}
	{
		bool all = true;
		QString bad;
		for (const char* cls: {"Progman", "WorkerW", "Shell_TrayWnd", "XamlExplorerHostIslandWindow", "Windows.UI.Core.CoreWindow"}) {
			auto w = game(mon1);
			w.winClass = QString::fromLatin1(cls);
			w.exeBase = "explorer";
			if (classify(w) != Kind::None) {
				all = false;
				bad += QString::fromLatin1(cls) + ' ';
			}
		}
		auto l = game(mon1);
		l.winClass = "ApplicationFrameWindow";
		l.exeBase = "lockapp";
		if (classify(l) != Kind::None) {
			all = false;
			bad += "lockapp";
		}
		check("game mode: the desktop, taskbar, Alt+Tab / Task View and the Windows lock screen are not full-screen", all, bad);
	}
	{
		auto w = game(mon1);
		w.minimized = true;
		bool a = classify(w) == Kind::None;
		w.minimized = false;
		w.cloaked = true;
		bool b = classify(w) == Kind::None;
		WindowDesc none;
		bool c = classify(none) == Kind::None;
		check("game mode: minimised, cloaked or no foreground window is not full-screen", a && b && c, QString());
	}

	// ---- state machine -------------------------------------------------------------------------
	{
		Machine m;
		auto e = m.feed(Kind::Borderless, 0x100, 0x1);
		bool enter = e.changed && e.entered && m.active() && m.monitor() == 0x1 && m.shortcutsPaused();
		auto again = m.feed(Kind::Borderless, 0x100, 0x1);
		bool idle = !again.changed;
		auto moved = m.feed(Kind::Borderless, 0x100, 0x2);
		bool move = moved.changed && !moved.entered && !moved.left && moved.oldMonitor == 0x1 && m.monitor() == 0x2;
		auto left = m.feed(Kind::None, 0x200, 0x2);
		bool leave = left.changed && left.left && left.oldMonitor == 0x2 && !m.active() && m.monitor() == 0 && !m.shortcutsPaused();
		auto stay = m.feed(Kind::None, 0x300, 0x1);
		check("game mode: enter, monitor move, leave", enter && idle && move && leave && !stay.changed,
		      QString("enter %1 idle %2 move %3 leave %4").arg(enter).arg(idle).arg(move).arg(leave));
	}
	{
		Machine m;
		m.setEnabled(false);
		auto e = m.feed(Kind::Exclusive, 0x100, 0x1);
		bool off = !e.changed && !m.active() && !m.shortcutsPaused();
		auto on = m.setEnabled(true); // the full-screen app is still in front
		bool reenter = on.entered && m.active() && m.kind() == Kind::Exclusive;
		auto dis = m.setEnabled(false);
		bool leave = dis.left && !m.active();
		Machine z;
		bool noMonitor = !z.feed(Kind::Borderless, 0x100, 0).changed;
		check("game mode: shell.json \"gameMode\": false never enters; turning it on/off applies at once", off && reenter && leave && noMonitor, QString());
	}
	{
		QJsonObject o;
		bool a = readEnabled(o);
		o["gameMode"] = false;
		bool b = !readEnabled(o);
		o["gameMode"] = "no";
		bool c = readEnabled(o);
		check("game mode: shell.json \"gameMode\" defaults to true", a && b && c, QString());
	}

	// ---- shortcut pause --------------------------------------------------------------------------
	{
		using namespace desktop;
		WinKeyStateMachine k;
		k.tapEnabled = true;
		k.holdEnabled = true;
		k.ctrlEscTap = true;
		k.lockChord = true;
		k.chords = {HookChord {KmWin, 'N', 7}};
		const bool P = true;
		// Win tap: passes, no tap, no mask.
		auto d1 = k.feed(VK_LWIN, true, false, false, P);
		auto d2 = k.feed(VK_LWIN, false, false, false, P);
		bool tap = !d1.swallow && !d1.holdDown && !d2.swallow && !d2.tap && !d2.injectMask && !d2.holdUp;
		// Win+N (a hooked chord): reaches the game.
		k.feed(VK_LWIN, true, false, false, P);
		auto n1 = k.feed('N', true, false, false, P);
		auto n2 = k.feed('N', false, false, false, P);
		auto n3 = k.feed(VK_LWIN, false, false, false, P);
		bool chord = !n1.swallow && n1.chordDown == 0 && !n2.swallow && !n3.swallow && !n3.tap;
		// Ctrl+Esc: Windows' (no tap).
		k.feed(VK_LCONTROL, true, false, false, P);
		auto c1 = k.feed(VK_ESCAPE, true, false, false, P);
		k.feed(VK_ESCAPE, false, false, false, P);
		k.feed(VK_LCONTROL, false, false, false, P);
		bool ctrlEsc = !c1.swallow && !c1.tap;
		// Win+L: still the shell's lock; the Win release is masked.
		k.feed(VK_LWIN, true, false, false, P);
		auto l1 = k.feed('L', true, false, false, P);
		auto l2 = k.feed('L', false, false, false, P);
		auto l3 = k.feed(VK_LWIN, false, false, false, P);
		bool lock = l1.swallow && l1.lock && l2.swallow && l3.swallow && l3.injectMask && !l3.tap;
		// Win held when the game came to the front: the hold still ends, no tap.
		WinKeyStateMachine h;
		h.tapEnabled = true;
		h.holdEnabled = true;
		auto h1 = h.feed(VK_LWIN, true, false, false, false);
		auto h2 = h.feed(VK_LWIN, false, false, false, P);
		bool hold = h1.holdDown && h2.holdUp && !h2.tap;
		// Resumed: the tap works again.
		k.feed(VK_LWIN, true, false, false, false);
		auto r2 = k.feed(VK_LWIN, false, false, false, false);
		bool resumed = r2.tap && r2.swallow && r2.injectMask;
		check("game mode: keyboard hook passes Win, Win+chords and Ctrl+Esc; Win+L still locks; resumes after", tap && chord && ctrlEsc && lock && hold && resumed,
		      QString("tap %1 chord %2 ctrlEsc %3 lock %4 hold %5 resumed %6").arg(tap).arg(chord).arg(ctrlEsc).arg(lock).arg(hold).arg(resumed));
	}
	{
		using namespace desktop;
		auto* hk = HotkeyManager::instance();
		hk->setGamePaused(true);
		bool on = hk->gamePaused() && InputHook::gamePaused() && HotkeyManager::suppressedByLock(InputHook::KindTap)
		       && HotkeyManager::suppressedByLock(InputHook::KindChordDown) && !HotkeyManager::suppressedByLock(InputHook::KindLock)
		       && !HotkeyManager::suppressedByLock(InputHook::KindChordUp);
		hk->setGamePaused(false);
		bool off = !hk->gamePaused() && !InputHook::gamePaused() && !HotkeyManager::suppressedByLock(InputHook::KindTap);
		check("game mode: GlobalShortcut / tiler presses paused (releases and Win+L kept), restored after", on && off,
		      QString("paused %1 restored %2").arg(on).arg(off));
	}

	// ---- multi-monitor: full screen on monitor 2 affects monitor 2 only ---------------------------
	{
		// Bars (PanelWindows) are lowered by their own HMONITOR only.
		const unsigned long long m1 = 0x10001, m2 = 0x20002;
		bool onlyM2 = lowersBar(m2, m2, true, false) && !lowersBar(m1, m2, true, false) && !lowersBar(m2, 0, true, false) &&
		              !lowersBar(m2, m2, false, false) && !lowersBar(m2, m2, true, true) && !lowersBar(0, m2, true, false);
		Machine mc;
		auto c = mc.feed(Kind::Borderless, 0xABC, m2);
		bool machine = c.entered && mc.monitor() == m2 && lowersBar(m2, mc.monitor(), true, false) && !lowersBar(m1, mc.monitor(), true, false);
		check("multi-monitor: game mode on monitor 2 lowers only monitor 2's bars", onlyM2 && machine, {});
	}
	{
		// Quickshell.Hyprland: each monitor's activeWorkspace is a view of the current desktop with
		// that monitor's windows only (caelestia hides a monitor's bar when its activeWorkspace has a
		// fullscreen > 1 toplevel).
		using namespace hyprland;
		QObject root;
		auto* scr1 = new HyprlandMonitor(&root);
		scr1->setId(0);
		scr1->setName("DP-1");
		scr1->setFocused(true);
		auto* scr2 = new HyprlandMonitor(&root);
		scr2->setId(1);
		scr2->setName("DP-2");
		auto* ws = new HyprlandWorkspace(&root);
		ws->setId(1);
		ws->setName("1");
		ws->setActive(true);
		ws->setFocused(true);
		auto* editor = new HyprlandToplevel(&root);
		editor->hwnd = 0x111;
		editor->setMonitor(scr1);
		editor->setLastIpcObject({{"fullscreen", 0}});
		auto* video = new HyprlandToplevel(&root);
		video->hwnd = 0x222;
		video->setMonitor(scr2);
		video->setLastIpcObject({{"fullscreen", 2}});
		ws->toplevelModel().diffUpdate(QList<HyprlandToplevel*> {editor, video});
		HyprState::syncMonitorView(scr1, ws);
		HyprState::syncMonitorView(scr2, ws);
		auto fsOn = [](HyprlandMonitor* m) {
			if (!m->activeWorkspace()) return true;
			for (auto* t: m->activeWorkspace()->toplevelModel().valueList())
				if (t->lastIpcObject().value("fullscreen").toInt() > 1) return true;
			return false;
		};
		auto* v1 = scr1->activeWorkspace();
		auto* v2 = scr2->activeWorkspace();
		bool views = v1 && v2 && v1->id() == 1 && v2->id() == 1 && v1->monitor() == scr1 && v2->monitor() == scr2;
		bool fs = !fsOn(scr1) && fsOn(scr2) && v2->hasFullscreen() && !v1->hasFullscreen() &&
		          v2->lastIpcObject().value("hasfullscreen").toBool() && !v1->lastIpcObject().value("hasfullscreen").toBool();
		// Exit full screen: monitor 2's bar comes back; the shared desktop still lists both windows.
		video->setLastIpcObject({{"fullscreen", 0}});
		HyprState::syncMonitorView(scr2, ws);
		bool back = !fsOn(scr2) && !scr2->activeWorkspace()->hasFullscreen() && ws->toplevelModel().valueList().size() == 2 &&
		            scr1->activeWorkspace()->toplevelModel().valueList() == QList<HyprlandToplevel*> {editor};
		check("multi-monitor: a full-screen window on monitor 2 hides only monitor 2's bar (Hyprland activeWorkspace per monitor)",
		      views && fs && back, QString("views %1 fullscreen %2 back %3").arg(views).arg(fs).arg(back));
	}
	{
		// Tiling: a tiled browser on monitor 2 goes borderless full screen (parked, slot kept) and
		// back. Leaving full screen it is briefly found on the primary monitor (DP-1): it still
		// returns to its own slot on DP-2, with the same rect.
		using namespace wm;
		const WsKey p1 {1, "DP-1"}, p2 {1, "DP-2"};
		const QRect scr2(2560, 0, 1920, 1080), work2(2560, 0, 1920, 1040);
		const QRect scr1(0, 0, 2560, 1600), work1(70, 10, 2480, 1580);
		auto rectOn = [](const QList<Placement>& pl, WinId w) {
			for (const auto& p: pl)
				if (p.id == w) return p.rect;
			return QRect();
		};
		auto run = [&](bool fixed, QRect* before, QRect* after, WsKey* where) {
			TilingEngine e;
			e.addWindow(1, p1, false, {}, 0); // editor on the primary
			e.addWindow(2, p2, false, {}, 0); // terminal on monitor 2
			e.addWindow(3, p2, false, {}, 2); // zen on monitor 2
			*before = rectOn(e.arrange(p2, work2, scr2, 1.0), 3);
			e.parkWindow(3); // borderless full screen: out of the layout, slot kept
			WsKey kept;
			bool parked = e.parkedKey(3, &kept) && kept == p2;
			WsKey seen = p1; // where Windows reports it while it restores
			auto key = fixed ? policy::returnKey(kept, seen, false, false) : seen;
			e.addWindow(3, key, false, {}, 0);
			*where = e.window(3) ? e.window(3)->key : WsKey {};
			*after = rectOn(e.arrange(where->monitor == "DP-2" ? p2 : p1, where->monitor == "DP-2" ? work2 : work1,
			                          where->monitor == "DP-2" ? scr2 : scr1, 1.0), 3);
			return parked;
		};
		QRect b0, a0, b1, a1;
		WsKey w0, w1;
		run(false, &b0, &a0, &w0);
		bool parked = run(true, &b1, &a1, &w1);
		bool trap = w0 == p1; // the old path: re-added where it was seen = the primary monitor
		bool fixed = parked && w1 == p2 && a1 == b1;
		// A desktop move, Win+Shift+arrow (Win held) or an unplugged monitor still follow.
		bool follows = policy::returnKey(p2, p1, true, false) == p1 && policy::returnKey(p2, p1, false, true) == p1 &&
		               policy::returnKey(p2, WsKey {2, "DP-1"}, false, false) == WsKey {2, "DP-1"} && policy::returnKey(p2, p2, false, false) == p2;
		check("multi-monitor: full screen on monitor 2 then exit returns to the same slot and rect on monitor 2",
		      trap && fixed && follows,
		      QString("old path %1, now %2 %3 -> %4").arg(w0.monitor, w1.monitor).arg(QString("%1,%2 %3x%4").arg(b1.x()).arg(b1.y()).arg(b1.width()).arg(b1.height()),
		                                                                      QString("%1,%2 %3x%4").arg(a1.x()).arg(a1.y()).arg(a1.width()).arg(a1.height())));
	}
}

} // namespace qmlhost
