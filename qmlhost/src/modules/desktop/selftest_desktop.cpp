#include "selftest_desktop.hpp"

#include <qcoreapplication.h>
#include <qdir.h>
#include <qelapsedtimer.h>
#include <qfile.h>
#include <qimage.h>
#include <qjsondocument.h>
#include <qjsonobject.h>
#include <qprocess.h>
#include <qset.h>

#include <windows.h>

#include "desktopmodel.hpp"
#include "focusgrablogic.hpp"
#include "launchfollowlogic.hpp"
#include "shortcutdefaults.hpp"
#include "winkeys.hpp"
#include "hotkeys.hpp"
#include "notifsource.hpp"
#include "notifysend.hpp"
#include "trayfeed.hpp"
#include "traymenu.hpp"
#include "trayquit.hpp"
#include "winrt_bridge.hpp"
#include "common.hpp"
#include "win/panellogic.hpp"

namespace qmlhost::desktop {

namespace {

const char* kModulesQml = R"qml(import QtQuick
import Quickshell
import Quickshell.Hyprland
import Quickshell.Wayland
import Quickshell.I3
import Quickshell.Services.SystemTray
import Quickshell.Services.Notifications

ShellRoot {
	id: root
	property int notifCount: 0
	property string lastSummary: ""
	property string evData: ""

	NotificationServer {
		onNotification: n => { n.tracked = true; root.notifCount++; root.lastSummary = n.summary; }
	}
	GlobalShortcut { appid: "qmlhost"; name: "selftest"; description: "self-test shortcut" }
	Connections {
		target: Hyprland
		function onRawEvent(event) { if (event.name === "workspacev2") root.evData = event.parse(2).join("|"); }
	}
	Component.onCompleted: if (Hyprland.backend === "fake") Hyprland.dispatch("hl.dsp.focus({ workspace = 3 })")

	readonly property bool fakeOk: Hyprland.workspaces.values.length === 5
		&& Hyprland.focusedWorkspace !== null && Hyprland.focusedWorkspace.id === 3
		&& Hyprland.focusedWorkspace.address === "3"
		&& Hyprland.focusedWorkspace.lastIpcObject.address === "3"
		&& Hyprland.focusedMonitor.activeWorkspace.address === "3"
		&& Hyprland.focusedMonitor.lastIpcObject.activeWorkspace.address === "3"
		&& Hyprland.workspaces.values[1].address === "2"
		&& Hyprland.toplevels.values[0].lastIpcObject.workspace.address === "1"
		&& root.evData === "3|3"
		&& Hyprland.toplevels.values.length === 3
		&& Hyprland.activeToplevel !== null && Hyprland.activeToplevel.title === "Browser"
		&& Hyprland.activeToplevel.lastIpcObject["class"] === "browser"
		&& Hyprland.focusedMonitor !== null && Hyprland.focusedMonitor.name === "DP-1"
		&& Hyprland.workspaces.values[1].toplevels.values.length === 2
		&& ToplevelManager.toplevels.values.length === 3
		&& ToplevelManager.activeToplevel !== null && ToplevelManager.activeToplevel.appId === "browser"
		&& ToplevelManager.activeToplevel.HyprlandToplevel.title === "Browser"
		&& SystemTray.items.values.length === 2 && SystemTray.items.values[0].id === "sample-app"
		&& root.notifCount === 2 && root.lastSummary === "Standup in 10 minutes"
		&& I3.workspaces.values.length === 0
	readonly property bool liveOk: Hyprland.workspaces.values.length >= 1
		&& Hyprland.focusedWorkspace !== null && Hyprland.focusedMonitor !== null
		&& Hyprland.toplevels.values.length >= 0 && ToplevelManager.toplevels.values.length === Hyprland.toplevels.values.length
		&& SystemTray.items.values.length >= 0

	PanelWindow {
		anchors { top: true; left: true; right: true }
		implicitHeight: 40
		color: "transparent"
		Rectangle { x: 0; width: 100; height: 40; color: root.fakeOk ? "#00ff00" : "#ff0000" }
		Rectangle { x: 100; width: 100; height: 40; color: root.liveOk ? "#00ff00" : "#ff0000" }
	}
}
)qml";

struct Run {
	int code = -1;
	QString err;
};

Run runSelf(const QStringList& args) {
	QProcess p;
	p.start(QCoreApplication::applicationFilePath(), args);
	Run r;
	if (!p.waitForFinished(60000)) p.kill();
	r.code = p.exitCode();
	r.err = QString::fromUtf8(p.readAllStandardError());
	return r;
}

bool isGreen(const QImage& img, int x, int y) {
	if (img.isNull() || x >= img.width() || y >= img.height()) return false;
	auto c = img.pixelColor(x, y);
	return c.green() > 200 && c.red() < 60;
}

void pump(int ms) {
	QElapsedTimer t;
	t.start();
	while (t.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
}

} // namespace

void runDesktopSelfTests(const QString& tempDir, const SelfTestCheck& sink) {
	auto check = [&](const QString& name, bool ok, const QString& detail = QString()) { sink(name, ok, detail); };
	// ---- units ------------------------------------------------------------------------------
	{
		auto c = HotkeyManager::parseChord("Win+Alt+K");
		auto f = HotkeyManager::parseChord("Ctrl+Alt+Shift+F24");
		QString err;
		auto bad = HotkeyManager::parseChord("Hyper+K", &err);
		check("hotkey chord parser", c.mods == (MOD_WIN | MOD_ALT) && c.vk == 'K' && f.vk == VK_F24 &&
		                                 f.mods == (MOD_CONTROL | MOD_ALT | MOD_SHIFT) && !bad.valid() && !err.isEmpty(),
		      HotkeyManager::chordText(c));
	}
	{
		// Launch follow (launchfollowlogic.hpp): fakes only, nothing is moved or switched.
		using namespace launchfollow;
		Catalog cat = [](const QString& n) -> AppId {
			if (n == "Spotify" || n == "spotify") return {{"spotify"}, "Spotify"};
			if (n == "firefox" || n == "308046B0AF4A39CB") return {{"firefox"}, "308046B0AF4A39CB"};
			if (n.startsWith("Microsoft.WindowsCalculator_")) return {{}, n};
			return {};
		};
		auto a1 = fromCommand("xdg-open", {"shell:AppsFolder\\Spotify"}, cat, false);
		auto a2 = fromCommand("app2unit", {"--", "xdg-open", "shell:AppsFolder\\Microsoft.WindowsCalculator_8wekyb3d8bbwe!App"}, cat, false);
		auto a3 = fromCommand("gtk-launch", {"firefox.desktop"}, cat, false);
		auto a4 = fromCommand("setsid", {"-f", "C:/Apps/Foo/Foo.exe", "--flag"}, cat, false);
		auto a5 = fromCommand("sh", {"-c", "GDK_X=1 spotify --minimized; echo done"}, cat, true);
		auto a6 = fromCommand("bash", {"-c", "app2unit -- xdg-open 'shell:AppsFolder\\Spotify' &"}, cat, false);
		auto a7 = fromCommand("bash", {"-c", "firefox"}, cat, false); // unwrapped shell command sets wrapped=true
		auto n1 = fromCommand("spotify", {}, cat, false);          // plain program outside exec
		auto n2 = fromCommand("hyprctl", {"-j", "clients"}, cat, true);
		auto n3 = fromCommand("xdg-open", {"https://example.org"}, cat, false);
		auto n4 = fromCommand("bash", {"-c", "hyprctl dispatch workspace 3"}, cat, false);
		auto n5 = fromCommand("xdg-open", {"C:/Users/x/notes.txt"}, cat, false);
		auto n6 = fromCommand("powershell", {"-NoProfile", "-Command", "Get-CimInstance Win32_Processor"}, cat, false);
		check("launch follow: launch commands -> app (xdg-open AppsFolder, app2unit, gtk-launch, setsid exe, exec sh -c, bash -c)",
		      a1.exes == QStringList {"spotify"} && a1.aumid == "Spotify" &&
		          a2.exes.isEmpty() && a2.aumid == "Microsoft.WindowsCalculator_8wekyb3d8bbwe!App" &&
		          a3.exes == QStringList {"firefox"} && a4.exes == QStringList {"foo"} &&
		          a5.exes == QStringList {"spotify"} && a6.exes == QStringList {"spotify"} &&
		          a7.exes == QStringList {"firefox"},
		      QString("%1|%2|%3|%4|%5|%6|%7").arg(a1.exes.join(','), a2.aumid, a3.exes.join(','), a4.exes.join(','), a5.exes.join(','), a6.exes.join(','), a7.exes.join(',')));
		check("launch follow: non-launches ignored (plain helper, hyprctl, URL, document, bash helper, powershell script)",
		      !n1.valid() && !n2.valid() && !n3.valid() && !n4.valid() && !n5.valid() && !n6.valid());

		Intent in {a1, 3, 1000, "launcher"};
		WindowFacts sp1 {"spotify", "", 1, false};
		WindowFacts sp3 {"spotify", "", 3, false};
		WindowFacts other {"discord", "", 1, false};
		WindowFacts alt {"spotify", "", 1, true};
		WindowFacts pinned {"spotify", "", -1, false};
		WindowFacts unplaced {"spotify", "", 0, false};
		WindowFacts byAumid {"applicationframehost", "spotify", 1, false};
		check("launch follow: activation on another desktop within 5 s is pulled back; others left alone",
		      decide(in, 2000, sp1, 1) == Action::Pull && decide(in, 2000, sp1, 3) == Action::Pull &&
		          decide(in, 2000, sp3, 1) == Action::Pull && decide(in, 2000, byAumid, 1) == Action::Pull &&
		          decide(in, 7000, sp1, 1) == Action::None && decide(in, 500, sp1, 1) == Action::None &&
		          decide(in, 2000, other, 1) == Action::None && decide(in, 2000, unplaced, 3) == Action::None);
		check("launch follow: answered here, Alt/Win switch or pinned window consume the intent without moving",
		      decide(in, 2000, sp3, 3) == Action::Consume && decide(in, 2000, alt, 1) == Action::Consume &&
		          decide(in, 2000, pinned, 1) == Action::Consume && decide(Intent {}, 2000, sp1, 1) == Action::None);

		QList<Candidate> wins {
		    {0x10, "spotify", "", 1, false}, // hidden main window on desktop 1 (tray)
		    {0x11, "spotify", "", 2, false},
		    {0x20, "firefox", "", 1, true},
		    {0x21, "firefox", "", 1, false},
		    {0x30, "spotify", "", 3, false}, // hidden, already here
		};
		auto pre = prePullTargets(a1, wins, 3);
		auto ff = prePullTargets(a3, {{0x20, "firefox", "", 1, true}}, 3);
		auto here = prePullTargets(a1, {{0x10, "spotify", "", 1, false}, {0x40, "spotify", "", 3, true}}, 3);
		check("launch follow: pre-move only hidden windows of the app on other desktops, never visible ones",
		      pre == QList<quintptr> {0x10, 0x11} && ff.isEmpty() && here.isEmpty(),
		      QString("%1 %2 %3").arg(pre.size()).arg(ff.size()).arg(here.size()));
	}
	check("hyprland address round trip", parseAddress("0x" + hwndAddress(0x1a2b3c)) == 0x1a2b3c && hwndAddress(0x1a2b3c) == "1a2b3c" &&
	                                         parseAddress("address:0xff") == 0xff);
	{
		NotifySendArgs a;
		QString err;
		auto ok = parseNotifySend({"-u", "critical", "--app-name=Build", "-p", "Done <ok>", "3 tests", "passed"}, a, &err);
		auto xml = notifySendToastXml(a);
		check("notify-send argument parser", ok && a.urgency == "critical" && a.appName == "Build" && a.printId &&
		                                          a.summary == "Done <ok>" && a.body == "3 tests passed" && xml.contains("Done &lt;ok&gt;"),
		      err);
		NotifySendArgs none;
		check("notify-send rejects a missing summary", !parseNotifySend({"-u", "low"}, none, &err), err);
	}
	{
		auto lines = NotificationSource::payloadText(
		    "<toast><visual><binding template='ToastGeneric'><text>Build done</text><text> 3 tests </text>"
		    "<text placement='attribution'>via CI</text></binding></visual></toast>"
		);
		check("toast payload text", lines == QStringList {"Build done", "3 tests"}, lines.join("|"));
		check("malformed toast payload ignored", NotificationSource::payloadText("<not xml").isEmpty());
	}

	// ---- input: shortcut defaults, Hyprland binds, Win-tap state machine, focus grab, tray ----
	// Pure logic only: no hook is installed and no key is injected (InputHook is forbidden).
	InputHook::forbid();
	check("input hook forbidden during the self-test", !InputHook::allowed() && !InputHook::instance().keyboardWanted());
	{
		auto tap = HotkeyManager::parseChord("Win");
		auto hold = HotkeyManager::parseChord("super:hold");
		auto winD = HotkeyManager::parseChord("Win+D");
		check("chord parser: Win tap / Win:hold / reserved Win+L",
		      tap.valid() && tap.special == Chord::WinTap && hold.special == Chord::WinHold &&
		          HotkeyManager::chordText(tap) == "Win" && HotkeyManager::chordText(hold) == "Win:hold" &&
		          !HotkeyManager::reservedReason(HotkeyManager::parseChord("Win+L")).isEmpty() &&
		          !HotkeyManager::reservedReason(HotkeyManager::parseChord("Ctrl+Alt+Delete")).isEmpty() &&
		          HotkeyManager::reservedReason(winD).isEmpty());
		QString err1;
		QString err2;
		auto* hk = HotkeyManager::instance();
		auto idTap = hk->acquire("Win", &err1);
		auto idLock = hk->acquire("Win+L", &err2);
		check("Win tap needs the hook (refused while forbidden), Win+L refused", idTap == 0 && !err1.isEmpty() && idLock == 0 && err2.contains("Win+L"),
		      err1 + " | " + err2);
	}
	{
		auto same = [](const QString& a, const QString& b) {
			return !a.isEmpty() && HotkeyManager::parseChord(a) == HotkeyManager::parseChord(b);
		};
		QString e1;
		QString e2;
		auto mouse = hyprKeysToChord("SUPER + mouse:272", &e1);
		auto bright = hyprKeysToChord("XF86MonBrightnessUp", &e2);
		check("Hyprland keys -> chord",
		      same(hyprKeysToChord("SUPER + SHIFT + S"), "Win+Shift+S") && same(hyprKeysToChord("SUPER, Space"), "Win+Space") &&
		          same(hyprKeysToChord("SUPER SHIFT, S"), "Win+Shift+S") && hyprKeysToChord("SUPER + SUPER_L") == "Win" &&
		          hyprKeysToChord("SUPER_L") == "Win:hold" && hyprKeysToChord("CTRL + SUPER + SHIFT + D") == "Ctrl+Shift+Win+D" &&
		          same(hyprKeysToChord("SUPER + Page_Down"), "Win+PageDown") && same(hyprKeysToChord("CTRL + SUPER + Backspace"), "Ctrl+Win+Backspace") &&
		          same(hyprKeysToChord("SUPER + Period"), "Win+Period") && mouse.isEmpty() && !e1.isEmpty() && bright.isEmpty() && !e2.isEmpty(),
		      hyprKeysToChord("SUPER + SHIFT + S") + " " + hyprKeysToChord("SUPER, Space") + " " + e1);

		auto vars = parseLuaVariables("local x = 1\n    kbLauncher = \"SUPER + SUPER_L\",\n    kbMedia = { \"CTRL + SUPER + Space\", \"SUPER + P\" },\n");
		auto withMainMod = vars;
		withMainMod.insert("mainMod", {"SUPER"});
		auto binds = parseHyprGlobalBinds(
		    "bind = $mainMod, Space, global, caelestia:launcher\n"
		    "bindr = SUPER SHIFT, S, global, quickshell:snip # comment\n"
		    "bind = SUPER, T, exec, foot\n"
		    "hl.bind(\"SUPER + V\", hl.dsp.global(\"quickshell:clip\"), { description = \"x\" })\n"
		    "create_bind(vars.kbLauncher, hl.dsp.global(\"caelestia:launcher\"), function(k) end)\n"
		    "create_bind({ vars.kbMedia, \"XF86AudioPlay\" }, hl.dsp.global(\"caelestia:mediaToggle\"), locked)\n"
		    "hl.bind(\"SUPER + T\", hl.dsp.exec_cmd(\"foot\"))\n",
		    withMainMod
		);
		QStringList got;
		for (const auto& b: binds) got << b.target + "=" + hyprKeysToChord(b.keys);
		auto want = QStringList {
		    "caelestia:launcher=Win+Space", "quickshell:snip=Shift+Win+S", "quickshell:clip=Win+V", "caelestia:launcher=Win",
		    "caelestia:mediaToggle=Ctrl+Win+Space", "caelestia:mediaToggle=Win+P", "caelestia:mediaToggle=XF86AudioPlay",
		};
		check("Hyprland bind parser (classic conf + Lua with variables)", got == want, got.join(" | "));

		auto bindsAdv = parseHyprGlobalBinds(
		    "$mod = SUPER\n"
		    "$modShift = $mod SHIFT\n"
		    "bind = $mod, Q, global, quickshell:old\n"
		    "unbind = SUPER, Q\n"
		    "bindd = $modShift, Slash, Cheatsheet, global, quickshell:cheatsheet\n"
		    "bind = $mod, code:10, global, quickshell:ws1\n"
		);
		QStringList gotAdv;
		for (const auto& b: bindsAdv) gotAdv << b.target + "=" + hyprKeysToChord(b.keys);
		check("Hyprland bind parser (inline $vars, bindd description, unbind, code:10)",
		      gotAdv == QStringList {"quickshell:cheatsheet=Shift+Win+Slash", "quickshell:ws1=Win+1"},
		      gotAdv.join(" | "));
	}
	{
		QSet<QString> disabled;
		auto user = parseShortcutMap(QJsonDocument::fromJson(R"({"shortcuts":{"caelestia:sidebar":"","x:y":["Ctrl+F1","Ctrl+F2"],"x:z":"Alt+F3","_comment":"c"}})").object(), &disabled);
		ShortcutMap defaults {{"caelestia:launcher", {"Win"}}, {"caelestia:sidebar", {"Win+N"}}, {"x:z", {"Alt+F9"}}};
		auto merged = mergeShortcutMaps(defaults, user, disabled);
		check("shortcuts.json merge over defaults (override, list, \"\" disables)",
		      merged.size() == 3 && merged.value("caelestia:launcher") == QStringList {"Win"} && !merged.contains("caelestia:sidebar") &&
		          merged.value("x:y") == QStringList {"Ctrl+F1", "Ctrl+F2"} && merged.value("x:z") == QStringList {"Alt+F3"} && disabled.contains("caelestia:sidebar"),
		      QStringList(merged.keys()).join(","));

		QFile cf(":/qmlhost/shortcuts/caelestia.json");
		QFile ef(":/qmlhost/shortcuts/end4-ii.json");
		auto cobj = cf.open(QFile::ReadOnly) ? QJsonDocument::fromJson(cf.readAll()).object() : QJsonObject();
		auto eobj = ef.open(QFile::ReadOnly) ? QJsonDocument::fromJson(ef.readAll()).object() : QJsonObject();
		auto cd = parseShortcutDefaults(cobj);
		auto ed = parseShortcutDefaults(eobj);
		bool allParse = true;
		QString bad;
		for (const auto* d: {&cd, &ed})
			for (auto it = d->shortcuts.begin(); it != d->shortcuts.end(); ++it)
				for (const auto& c: it.value())
					if (!HotkeyManager::parseChord(c).valid()) {
						allParse = false;
						bad += it.key() + "=" + c + " ";
					}
		check("embedded compat shortcut defaults (caelestia, end_4) load and parse",
		      cd.id == "caelestia" && cd.shortcuts.value("caelestia:launcher") == QStringList {"Win"} && ed.id == "end4-ii" &&
		          ed.shortcuts.value("ipc:search toggle") == QStringList {"Win"} && ed.shortcuts.value("quickshell:sidebarLeftToggle").size() == 3 && allParse,
		      QString("%1 + %2 binds %3").arg(cd.shortcuts.size()).arg(ed.shortcuts.size()).arg(bad));

		auto dir = tempDir + "/shortcut-detect";
		QDir().mkpath(dir + "/services");
		QDir().mkpath(dir + "/modules/drawers");
		auto write = [](const QString& path, const QByteArray& text) {
			QFile f(path);
			if (f.open(QFile::WriteOnly | QFile::Truncate)) f.write(text);
		};
		write(dir + "/shell.qml", "import Caelestia.Config\nShellRoot {}\n");
		write(dir + "/services/Hypr.qml", "");
		write(dir + "/modules/drawers/Drawers.qml", "");
		auto found = compatShortcutDefaults(dir);
		auto none = compatShortcutDefaults(tempDir + "/desktop-modules-none");
		check("compat defaults chosen by config detection", found.size() == 1 && found.first().id == "caelestia" && none.isEmpty(),
		      QString("%1 match(es)").arg(found.size()));

		// The shipped defaults mirror the dotfiles (fixtures are local only: skipped when absent).
		auto fixtures = qEnvironmentVariable("QMLHOST_FIXTURES");
		if (fixtures.isEmpty()) {
			QDir d(QCoreApplication::applicationDirPath());
			for (int i = 0; i < 5 && fixtures.isEmpty(); i++, d.cdUp())
				if (QFileInfo(d.filePath(".fixtures")).isDir()) fixtures = d.filePath(".fixtures");
		}
		auto readText = [](const QString& path) {
			QFile f(path);
			return f.open(QFile::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
		};
		auto mirror = [&](const ShortcutDefaults& d, const QList<HyprGlobalBind>& parsed, QString* detail) {
			QMap<QString, QSet<QString>> fromDots;
			for (const auto& b: parsed) {
				auto chord = hyprKeysToChord(b.keys);
				if (!chord.isEmpty()) fromDots[b.target].insert(HotkeyManager::chordText(HotkeyManager::parseChord(chord)));
				else fromDots[b.target];
			}
			bool ok = !parsed.isEmpty();
			for (auto it = d.shortcuts.begin(); it != d.shortcuts.end(); ++it) {
				if (it.key().startsWith("ipc:")) continue;
				for (const auto& c: it.value())
					if (!fromDots.value(it.key()).contains(HotkeyManager::chordText(HotkeyManager::parseChord(c)))) {
						ok = false;
						*detail += " extra:" + it.key() + "=" + c;
					}
			}
			for (auto it = fromDots.begin(); it != fromDots.end(); ++it)
				if (!d.shortcuts.contains(it.key()) && !d.skipped.contains(it.key())) {
					ok = false;
					*detail += " missing:" + it.key();
				}
			return ok;
		};
		auto cdots = fixtures + "/caelestia-dots/hypr";
		auto edots = fixtures + "/dots-hyprland/dots/.config/hypr/hyprland/keybinds.lua";
		if (!fixtures.isEmpty() && QFileInfo(cdots + "/hyprland/keybinds.lua").isFile()) {
			QString detail;
			auto parsed = parseHyprGlobalBinds(readText(cdots + "/hyprland/keybinds.lua"), parseLuaVariables(readText(cdots + "/variables.lua")));
			check("caelestia defaults mirror caelestia-dots keybinds.lua", mirror(cd, parsed, &detail), QString("%1 global binds%2").arg(parsed.size()).arg(detail));
		} else {
			check("caelestia defaults mirror caelestia-dots keybinds.lua", true, "SKIP (no .fixtures/caelestia-dots)");
		}
		if (!fixtures.isEmpty() && QFileInfo(edots).isFile()) {
			QString detail;
			auto parsed = parseHyprGlobalBinds(readText(edots));
			check("end_4 defaults mirror dots-hyprland keybinds.lua", mirror(ed, parsed, &detail), QString("%1 global binds%2").arg(parsed.size()).arg(detail));
		} else {
			check("end_4 defaults mirror dots-hyprland keybinds.lua", true, "SKIP (no .fixtures/dots-hyprland hypr keybinds)");
		}
	}
	{
		// Synthetic events only.
		auto run = [](WinKeyStateMachine& m, std::initializer_list<std::pair<unsigned, bool>> events, bool ours = false) {
			WinKeyDecision last;
			for (const auto& [vk, down]: events) last = m.feed(vk, down, ours);
			return last;
		};
		WinKeyStateMachine m;
		m.tapEnabled = true;
		auto down = m.feed(VK_LWIN, true, false);
		auto up = m.feed(VK_LWIN, false, false);
		auto cleanOk = !down.swallow && !down.tap && up.tap && up.swallow && up.injectMask && up.winVk == VK_LWIN;

		auto chorded = run(m, {{VK_LWIN, true}, {'E', true}, {'E', false}, {VK_LWIN, false}});
		auto withCtrl = run(m, {{VK_LCONTROL, true}, {VK_LWIN, true}, {VK_LWIN, false}, {VK_LCONTROL, false}});
		m.feed(VK_RWIN, true, false);
		m.feed(kMaskVk, true, true); // our own injected events are ignored
		m.feed(kMaskVk, false, true);
		auto rwinUp = m.feed(VK_RWIN, false, false);
		auto repeat = run(m, {{VK_LWIN, true}, {VK_LWIN, true}, {VK_LWIN, true}, {VK_LWIN, false}});
		auto winL = run(m, {{VK_LWIN, true}, {'L', true}});
		auto winLUp = run(m, {{'L', false}, {VK_LWIN, false}});
		check("Win tap detector: clean tap fires and masks Start; chords, held modifiers and Win+L do not",
		      cleanOk && !chorded.tap && !chorded.swallow && !withCtrl.tap && !withCtrl.injectMask && rwinUp.tap && rwinUp.winVk == VK_RWIN &&
		          repeat.tap && !winL.swallow && !winLUp.tap && !winLUp.swallow);

		WinKeyStateMachine h;
		h.chords = {HookChord {KmWin, 'N', 7}, HookChord {KmCtrl | KmWin, VK_SPACE, 9}};
		h.feed(VK_LWIN, true, false);
		auto nDown = h.feed('N', true, false);
		auto nRepeat = h.feed('N', true, false);
		auto nUp = h.feed('N', false, false);
		auto hWinUp = h.feed(VK_LWIN, false, false);
		auto plainN = run(h, {{'N', true}});
		h.feed('N', false, false);
		auto ctrlSpace = run(h, {{VK_LCONTROL, true}, {VK_LWIN, true}, {VK_SPACE, true}});
		auto shiftSpace = run(h, {{VK_SPACE, false}, {VK_LWIN, false}, {VK_LCONTROL, false}, {VK_LSHIFT, true}, {VK_LWIN, true}, {VK_SPACE, true}});
		check("hook chords: Win+N swallowed with press/release, mask on Win up, exact modifiers only",
		      nDown.swallow && nDown.chordDown == 7 && nRepeat.swallow && nRepeat.chordDown == 0 && nUp.swallow && nUp.chordUp == 7 &&
		          hWinUp.swallow && hWinUp.injectMask && !hWinUp.tap && !plainN.swallow && ctrlSpace.chordDown == 9 && !shiftSpace.swallow);

		WinKeyStateMachine hold;
		hold.holdEnabled = true;
		auto hd = hold.feed(VK_LWIN, true, false);
		auto hu = hold.feed(VK_LWIN, false, false);
		WinKeyStateMachine off;
		auto offUp = run(off, {{VK_LWIN, true}, {VK_LWIN, false}});
		check("Win hold is transparent; nothing happens without binds", hd.holdDown && !hd.swallow && hu.holdUp && !hu.swallow && !hu.injectMask &&
		                                                                     !offUp.tap && !offUp.swallow && !offUp.injectMask);
	}
	{
		using namespace focusgrab;
		WindowShape panel;
		panel.hwnd = 0x100;
		panel.physical = QRect(0, 0, 1500, 1200);
		panel.dpr = 1.5;
		panel.logicalMask = QRegion(100, 100, 200, 200);
		WindowShape popup;
		popup.hwnd = 0x200;
		popup.physical = QRect(2000, 0, 300, 300);
		auto inMask = clearOnPress({panel}, QPoint(200, 200));    // logical 133,133: inside the mask
		auto outMask = clearOnPress({panel}, QPoint(30, 30));     // click-through area
		auto outside = clearOnPress({panel}, QPoint(1700, 50));   // off the panel
		auto onPopup = clearOnPress({panel, popup}, QPoint(2100, 100));
		auto hiddenPanel = panel;
		hiddenPanel.visible = false;
		auto onHidden = clearOnPress({hiddenPanel}, QPoint(200, 200));
		check("focus grab: presses outside the windows (or their input mask) clear it", !inMask && outMask && outside && !onPopup && onHidden);
		auto listed = clearOnForeground(0x100, {0x100, 0x200}, 0x999, 50);
		auto staleSame = clearOnForeground(0x999, {0x100}, 0x999, 100);
		auto laterSame = clearOnForeground(0x999, {0x100}, 0x999, 2000);
		auto other = clearOnForeground(0x555, {0x100}, 0x999, 10);
		auto none = clearOnForeground(0, {0x100}, 0x999, 10);
		// A virtual-desktop switch hands the foreground to a window on the other desktop. That is
		// not an outside click: caelestia's open sidebar must survive Win+1 -> Win+2 -> Win+1.
		auto duringSwitch = clearOnForeground(0x555, {0x100}, 0x999, 10, true);
		auto afterSwitch = clearOnForeground(0x555, {0x100}, 0x999, 900, false);
		check("focus grab: foreground to a foreign window clears it (late events for the old one ignored)", !listed && !staleSame && laterSame && other && !none);
		check("focus grab: a virtual-desktop switch does not clear the grab (sidebar survives), later focus still does",
		      !duringSwitch && afterSwitch);
	}
	{
		using qmlhost::win::PanelSurfaceFix;
		using qmlhost::win::panelSurfaceFix;
		auto hiddenByQml = panelSurfaceFix(false, true, false, true);
		auto healthy = panelSurfaceFix(true, true, false, false);
		auto switchHealthy = panelSurfaceFix(true, true, false, true);
		auto switchHidden = panelSurfaceFix(true, false, false, true);
		auto switchCloaked = panelSurfaceFix(true, true, true, true);
		auto externalHidden = panelSurfaceFix(true, false, false, false);
		check("panel recovery: hidden QML stays hidden; switch re-pins and re-shows hidden/cloaked surfaces",
		      hiddenByQml == PanelSurfaceFix::None && healthy == PanelSurfaceFix::None &&
		          switchHealthy == PanelSurfaceFix::RepinAndRepaint &&
		          switchHidden == PanelSurfaceFix::ShowRepinAndRepaint &&
		          switchCloaked == PanelSurfaceFix::ShowRepinAndRepaint &&
		          externalHidden == PanelSurfaceFix::ShowRepinAndRepaint);
		using qmlhost::win::clientPixelToLogical;
		const QRegion mask(QRect(0, 0, 1920, 10));
		const QPoint onTop100 = clientPixelToLogical(500, 5, 1.0);
		const QPoint belowTop100 = clientPixelToLogical(500, 15, 1.0);
		const QPoint onTop150 = clientPixelToLogical(750, 14, 1.5);
		const QPoint belowTop150 = clientPixelToLogical(750, 15, 1.5);
		const QPoint otherMon = clientPixelToLogical(-200, 5, 1.0);
		check("input mask hit-test: client pixels convert to logical mask coords across DPI and monitors",
		      mask.contains(onTop100) && !mask.contains(belowTop100) &&
		          mask.contains(onTop150) && !mask.contains(belowTop150) && !mask.contains(otherMon));
	}
	{
		auto a = splitTrayTooltip("Discord\r\nNew messages\n  2 servers  ", "C:/Apps/Discord/Discord.exe");
		auto b = splitTrayTooltip("", "C:/Apps/Tool/ToolTray.exe");
		check("tray tooltip mapping (szTip -> title / tooltipTitle / tooltipDescription / menu lines)",
		      a.title == "Discord" && a.tipTitle == "Discord" && a.description == "New messages\n2 servers" && a.lines.size() == 3 &&
		          b.title == "ToolTray" && b.tipTitle.isEmpty() && b.description.isEmpty() && b.lines.isEmpty(),
		      a.title + " | " + a.description + " | " + b.title);
	}
	{
		// Desktop Studio's own icon (Runtime.exe, or Studio.exe while the editor holds it) is one item id;
		// other apps keep their exe name, GUID-only icons the GUID prefix. Nothing is filtered out.
		QSet<QString> files {"C:/DS/Runtime.exe", "C:/DS/Studio.exe", "C:/Other/Runtime.exe"};
		auto exists = [&](const QString& f) { return files.contains(f); };
		auto rt = trayItemBaseId(R"(C:\DS\Runtime.exe)", {}, false, exists);
		auto st = trayItemBaseId("C:/DS/Studio.exe", {}, false, exists);
		auto otherRt = trayItemBaseId("C:/Other/Runtime.exe", {}, false, exists);
		auto app = trayItemBaseId("C:/DS/Discord.exe", {}, false, exists);
		auto byGuid = trayItemBaseId({}, "{ABCDEF12-0000-0000-0000-000000000000}", true, exists);
		check("tray item id: Desktop Studio's Runtime/Studio icon is 'desktopstudio', other apps keep their exe name",
		      rt == "desktopstudio" && st == "desktopstudio" && otherRt == "runtime" && app == "discord" && byGuid == "abcdef12",
		      QStringList {rt, st, otherRt, app, byGuid}.join(", "));
	}
	{
		// Icon identity / pruning (trayFeedApply): the live bug was one more Roblox / Spotify /
		// Steam icon per app restart, because dead windows' icons were replayed forever.
		QSet<quint32> live {0x10, 0x20, 0x30, 0x40};
		auto alive = [&](quint32 h) { return live.contains(h); };
		auto icon = [](quint32 hwnd, quint32 uid, quint32 pid, const QString& guid = {}) {
			TrayIconData d;
			d.hwnd = hwnd;
			d.uid = uid;
			d.pid = pid;
			d.callback = 0x401;
			d.hasGuid = !guid.isEmpty();
			d.guid = guid;
			d.key = d.hasGuid ? guid : QString("%1:%2").arg(hwnd, 0, 16).arg(uid);
			return d;
		};
		QList<TrayIconData> items;
		auto c1 = trayFeedApply(items, 0, icon(0x10, 1, 100), alive);
		auto c2 = trayFeedApply(items, 0, icon(0x10, 1, 100), alive); // NIM_ADD twice / NIM_MODIFY
		bool inPlace = items.size() == 1 && c1.added == "10:1" && c2.changed == "10:1" && c2.added.isEmpty();
		// A replayed record of a window that is gone: not added.
		auto c3 = trayFeedApply(items, 0, icon(0x99, 1, 300), alive);
		bool deadSkipped = items.size() == 1 && c3.added.isEmpty();
		// Same process, uID and callback from a new window (re-added after TaskbarCreated): replaced.
		auto c4 = trayFeedApply(items, 0, icon(0x20, 1, 100), alive);
		bool replaced = items.size() == 1 && c4.changed == "10:1" && items[0].hwnd == 0x20;
		// Another process with the same uID is another icon.
		trayFeedApply(items, 0, icon(0x30, 1, 200), alive);
		// GUID icon re-added by a restarted app from a new window: one entry, new window.
		trayFeedApply(items, 0, icon(0x40, 0, 400, "{A}"), alive);
		live.insert(0x50);
		auto c5 = trayFeedApply(items, 0, icon(0x50, 7, 401, "{a}"), alive);
		bool guidOnce = items.size() == 3 && c5.changed == "{A}" && items.last().hwnd == 0x50;
		// The app exits without NIM_DELETE: pruned; the delete of an unknown icon is harmless.
		live.remove(0x30);
		auto pruned = trayFeedPrune(items, alive);
		auto c6 = trayFeedApply(items, 1, icon(0x77, 3, 1), alive);
		auto c7 = trayFeedApply(items, 1, icon(0x50, 7, 401, "{A}"), alive);
		bool gone = pruned == QStringList {"30:1"} && c6.removed.isEmpty() && c7.removed == QStringList {"{A}"} && items.size() == 1;
		// A dead entry is also dropped when any other record arrives.
		live.insert(0x60);
		trayFeedApply(items, 0, icon(0x60, 1, 600), alive);
		live.remove(0x20);
		auto c8 = trayFeedApply(items, 0, icon(0x60, 1, 600), alive);
		bool swept = c8.removed == QStringList {"10:1"} && items.size() == 1;
		check("tray feed identity: in-place update, dead replay skipped, same-process re-add replaced, GUID icon kept once, dead pruned",
		      inPlace && deadSkipped && replaced && guidOnce && gone && swept,
		      QString("in-place %1, dead %2, replaced %3, guid %4, pruned %5, swept %6").arg(int(inPlace)).arg(int(deadSkipped)).arg(int(replaced)).arg(int(guidOnce)).arg(int(gone)).arg(int(swept)));
	}

	// ---- hotkey: register + unregister a harmless chord --------------------------------------
	{
		QString err;
		auto* hk = HotkeyManager::instance();
		auto id = hk->acquire("Ctrl+Alt+Shift+F24", &err);
		auto again = id ? hk->acquire("Ctrl+Alt+Shift+F24", &err) : 0;
		if (again) hk->release(again);
		if (id) hk->release(id);
		// After the release the chord must be free again (a second registration succeeds).
		auto relock = RegisterHotKey(nullptr, 0x7F31, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, VK_F24);
		if (relock) UnregisterHotKey(nullptr, 0x7F31);
		check("RegisterHotKey Ctrl+Alt+Shift+F24 (shared, then released)", id > 0 && again == id && relock, err);
	}

	// ---- virtual desktops + toplevels (read-only) ------------------------------------------
	{
		auto* model = DesktopModel::instance();
		auto ws = model->workspaces().size();
		check("workspaces backend: desktop count >= 1", ws >= 1,
		      QString("%1 workspace(s), current %2, %3").arg(ws).arg(model->currentWorkspace()).arg(model->backendStatus()));
		check("toplevel enumeration: count >= 0", model->windowOrder().size() >= 0,
		      QString("%1 toplevel(s), %2 monitor(s), build %3").arg(model->windowOrder().size()).arg(model->monitors().size()).arg(windowsBuild()));
		bool currentValid = false;
		for (const auto& w: model->workspaces()) currentValid = currentValid || w.id == model->currentWorkspace();
		check("current workspace is listed", currentValid);
	}

	// ---- tray feed window ------------------------------------------------------------------
	{
		auto* feed = TrayFeedBackend::instance();
		bool found = false;
		HWND w = nullptr;
		for (int guard = 0; guard < 16 && (w = FindWindowExW(HWND_MESSAGE, w, L"DesktopStudio.TrayFeed.1", nullptr)); guard++)
			if (reinterpret_cast<quintptr>(w) == feed->feedWindow()) found = true;
		pump(1500);
		check("tray feed window created (DesktopStudio.TrayFeed.1)", feed->windowCreated() && found,
		      QString("hook %1, %2 record(s), %3 icon(s): %4")
		          .arg(feed->hookActive() ? "active" : "absent")
		          .arg(feed->recordsReceived())
		          .arg(feed->items().size())
		          .arg(feed->status()));
		// Against the live hook (when present): every icon has a window and appears once.
		QSet<QString> keys;
		QStringList bad;
		for (const auto& it: feed->items()) {
			if (!IsWindow(reinterpret_cast<HWND>(static_cast<qintptr>(static_cast<qint32>(it.hwnd))))) bad << it.key + " (closed window)";
			if (keys.contains(it.key)) bad << it.key + " (twice)";
			keys.insert(it.key);
		}
		check("tray feed lists no icon of a closed window and no icon twice", bad.isEmpty(),
		      bad.isEmpty() ? QString("%1 icon(s)").arg(feed->items().size()) : bad.join(", "));

		// Opt-in, against real apps: QMLHOST_SELFTEST_TRAY_LIVE=spotify.exe,discord.exe reads those
		// icons' menus invisibly (parse only: no item is ever run) and checks that no window of the
		// app is left visible and the foreground did not move.
		auto liveApps = qEnvironmentVariable("QMLHOST_SELFTEST_TRAY_LIVE").toLower().split(',', Qt::SkipEmptyParts);
		for (const auto& it: feed->items()) {
			auto exeName = it.exePath.section('/', -1).toLower(); // forward slashes (windowImage)
			if (!liveApps.contains(exeName)) continue;
			TrayMenuTarget target;
			POINT cur {};
			GetCursorPos(&cur);
			if (!feed->menuTarget(it.key, QPoint(cur.x, cur.y), &target)) continue;
			DWORD pid = 0;
			GetWindowThreadProcessId(reinterpret_cast<HWND>(target.hwnd), &pid);
			struct Snap {
				DWORD pid;
				QSet<quintptr> visible;
			};
			auto snap = [pid] {
				Snap s {pid, {}};
				EnumWindows(
				    [](HWND h, LPARAM lp) -> BOOL {
					    auto* s = reinterpret_cast<Snap*>(lp);
					    DWORD p = 0;
					    GetWindowThreadProcessId(h, &p);
					    if (p == s->pid && IsWindowVisible(h)) s->visible.insert(reinterpret_cast<quintptr>(h));
					    return TRUE;
				    },
				    reinterpret_cast<LPARAM>(&s));
				return s.visible;
			};
			auto before = snap();
			HWND fg = GetForegroundWindow();
			TrayMenuJob job;
			job.mode = TrayMenuJob::Parse;
			job.target = target;
			auto r = TrayMenuEngine::instance().run(job, 8000);
			pump(300);
			auto after = snap();
			QStringList left;
			for (auto h: after)
				if (!before.contains(h)) left << QString::number(h, 16);
			QStringList names;
			for (const auto& n: r.items) names << (n.separator ? QString("-") : n.text + (n.submenu ? QString("{%1}").arg(n.children.size()) : QString()));
			check(QString("live tray menu of %1 read invisibly (parse only)").arg(exeName),
			      left.isEmpty() && GetForegroundWindow() == fg && TrayMenuEngine::instance().hiddenMenus() == 0,
			      QString("%1 %2 in %3 ms: %4%5")
			          .arg(r.ok ? "read" : "not read")
			          .arg(r.viaUia ? "(UIA)" : (r.nativeMenu ? "(#32768)" : ""))
			          .arg(r.elapsedMs)
			          .arg(r.ok ? names.join(", ") : r.detail)
			          .arg(left.isEmpty() ? QString() : "; LEFT VISIBLE: " + left.join(" ")));
		}
	}

	// Opt-in, against a helper process outside the feed: QMLHOST_SELFTEST_TRAY_TARGET=
	// <hwnd hex>:<uID>:<callback hex>:<version> reads that window's menu invisibly (parse only),
	// first without and then with the foreground grant (Electron's foreground gate).
	if (auto spec = qEnvironmentVariable("QMLHOST_SELFTEST_TRAY_TARGET").split(':'); spec.size() == 4) {
		TrayMenuTarget target;
		target.hwnd = spec[0].toULongLong(nullptr, 16);
		target.uid = spec[1].toUInt();
		target.callback = spec[2].toUInt(nullptr, 16);
		target.version = spec[3].toUInt();
		POINT cur {};
		GetCursorPos(&cur);
		target.at = QPoint(cur.x, cur.y);
		for (bool grant: {false, true}) {
			HWND fg = GetForegroundWindow();
			TrayMenuJob job;
			job.mode = TrayMenuJob::Parse;
			job.target = target;
			job.grantForeground = grant;
			auto r = TrayMenuEngine::instance().run(job, 8000);
			QStringList names;
			for (const auto& n: r.items) names << (n.separator ? QString("-") : n.text);
			check(QString("helper tray menu read invisibly (parse only, grant %1)").arg(grant ? "forced" : "by class"),
			      GetForegroundWindow() == fg && TrayMenuEngine::instance().hiddenMenus() == 0,
			      QString("%1 in %2 ms: %3").arg(r.ok ? "read" : "not read").arg(r.elapsedMs).arg(r.ok ? names.join(", ") + "; " + r.detail : r.detail));
		}
	}

	// ---- native tray menus (in-process test window only) -------------------------------------
	runTrayMenuSelfTests([&](const QString& name, bool ok, const QString& detail) { check(name, ok, detail); });
	runTrayQuitSelfTests([&](const QString& name, bool ok, const QString& detail) { check(name, ok, detail); });

	// ---- notifications ---------------------------------------------------------------------
	{
		int count = 0;
		QString status;
		auto ok = NotificationSource::probeDatabase(&count, &status);
		check("notification database readable or failure handled", true,
		      (ok ? QString("%1 toast(s): ").arg(count) : QString("unreadable: ")) + status);
		std::wstring why;
		auto allowed = winrt_bridge::listenerAvailable(why);
		check("UserNotificationListener access checked", true, QString(allowed ? "allowed: " : "not used: ") + QString::fromStdWString(why));
		check("notify-send toast AUMID lookup", true, toastAumid().isEmpty() ? QString("none registered (toasts are logged only)") : toastAumid());
	}

	// ---- QML modules through --render ------------------------------------------------------
	{
		auto dir = tempDir + "/desktop-modules";
		QDir().mkpath(dir);
		QFile f(dir + "/shell.qml");
		if (f.open(QFile::WriteOnly | QFile::Truncate)) f.write(kModulesQml);
		f.close();
		auto fakePng = tempDir + "/desktop-fake.png";
		auto rf = runSelf({"--render", dir, fakePng, "--size", "400x40", "--fake-data"});
		QImage fake(fakePng);
		check("--render --fake-data: Hyprland/Wayland/SystemTray/Notifications/I3 sample values", rf.code == 0 && isGreen(fake, 50, 20),
		      QString("exit %1 %2").arg(rf.code).arg(rf.err.trimmed().left(300)));
		auto livePng = tempDir + "/desktop-live.png";
		auto rl = runSelf({"--render", dir, livePng, "--size", "400x40"});
		QImage live(livePng);
		check("--render live: modules load with real data", rl.code == 0 && isGreen(live, 150, 20),
		      QString("exit %1 %2").arg(rl.code).arg(rl.err.trimmed().left(300)));
	}
}

} // namespace qmlhost::desktop
