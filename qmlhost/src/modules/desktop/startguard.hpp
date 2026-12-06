#pragma once
// Start guard: while the shell binds the Win tap, Windows' Start menu must never stay open and
// must never take the keyboard from the shell's launcher.
//
// The keyboard hook (winkeys.hpp) already masks a clean Win release so Start does not open. This is
// the second line, for what the hook cannot see or prevent: an EVENT_SYSTEM_FOREGROUND hook (GUI
// thread) watches for Start (StartMenuExperienceHost.exe) and Search (SearchHost.exe) taking the
// foreground without a mouse click (startguardlogic.hpp decides):
//   - the hook saw the Win key: Start is closed (Escape, tagged so our hook ignores it);
//   - the hook saw nothing (an elevated window was in front, so UIPI kept the key from the hook,
//     or Windows removed the hook after a timeout): Start is closed and the shell's tap fires;
//   - right after a tap, while the shell's window has the foreground and the user did nothing
//     else, a foreground change to Start / Search / the taskbar / the window that was in front
//     before is Windows' handoff, and the shell's window takes the foreground back (max 3 times).
// HyprlandFocusGrab asks transientForeground() so such a flash does not close the launcher.

#include <functional>

#include <qobject.h>
#include <qstring.h>

#include "startguardlogic.hpp"

namespace qmlhost::desktop {

class StartGuard: public QObject {
	Q_OBJECT;

public:
	static StartGuard* instance();

	// On while a Win tap is bound (HotkeyManager).
	void setActive(bool on);
	[[nodiscard]] bool active() const { return this->hook != nullptr; }
	// A tap fired (from the hook or synthesized): starts the focus keeper.
	void noteTap();
	// Fires the bound tap (set by HotkeyManager).
	void setTapHandler(std::function<void()> fn) { this->tapHandler = std::move(fn); }

	// True when a foreground change to `hwnd` is Start's flash or Windows' handoff that the guard
	// undoes (HyprlandFocusGrab ignores those).
	static bool transientForeground(quintptr hwnd);

	// Window classification (cached per hwnd).
	static startguard::WindowKind kindOf(quintptr hwnd);

	void onForeground(quintptr hwnd);

private:
	explicit StartGuard(QObject* parent = nullptr);
	startguard::Input inputFor(quintptr hwnd) const;
	void dismiss(quintptr hwnd);
	void reclaim();

	void* hook = nullptr;
	std::function<void()> tapHandler;
	qint64 tapAt = 0;         // GetTickCount64 of the last tap
	quintptr preTapFg = 0;    // foreground before the tap
	quintptr ourFocus = 0;    // our window that got the foreground after the tap
	qint64 ourFocusAt = 0;
	int reclaims = 0;
};

} // namespace qmlhost::desktop
