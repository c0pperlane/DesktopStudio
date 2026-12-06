#pragma once
// Pure decisions of the Start guard (startguard.hpp) and the keyboard hook health check
// (winkeys.cpp). Self-tested with synthetic inputs.

#include <cstdint>

#include <qstring.h>

namespace qmlhost::desktop::startguard {

enum class WindowKind { Other, Start, Search, Shell, Ours };
enum class Action { None, Dismiss, DismissAndTap, Reclaim };

// exe = lower-case image file name, cls = window class.
inline WindowKind classify(const QString& exe, const QString& cls, bool ours) {
	if (ours) return WindowKind::Ours;
	if (exe == "startmenuexperiencehost.exe") return WindowKind::Start;
	if (exe == "searchhost.exe" || exe == "searchapp.exe" || exe == "searchui.exe") return WindowKind::Search;
	if (exe == "explorer.exe"
	    && (cls == "Shell_TrayWnd" || cls == "Shell_SecondaryTrayWnd" || cls == "Progman" || cls == "WorkerW"))
		return WindowKind::Shell;
	return WindowKind::Other;
}

constexpr qint64 kNever = 1LL << 40;

struct Input {
	WindowKind kind = WindowKind::Other;
	qint64 sinceMouse = kNever;     // last button press seen by the mouse hook
	qint64 sinceHookTap = kNever;   // last Win tap (or Ctrl+Esc) the keyboard hook fired
	qint64 sinceHookWinUp = kNever; // last Win release the keyboard hook saw (tap or not)
	bool locked = false;            // the shell's lock screen is engaged
	// Focus keeper: our window got the foreground after a tap and nothing (key, click) happened
	// since; a foreground change now is Start's or Windows' handoff, not the user.
	bool keeping = false;
	bool isPreTapForeground = false; // the window that was in front before the tap
};

inline Action decide(const Input& in) {
	if (in.kind == WindowKind::Ours) return Action::None;
	const bool startLike = in.kind == WindowKind::Start || in.kind == WindowKind::Search;
	if (in.keeping && !in.locked && (startLike || in.kind == WindowKind::Shell || in.isPreTapForeground)) return Action::Reclaim;
	if (in.sinceMouse < 700) return Action::None; // the user clicked Start / the search box
	if (in.kind == WindowKind::Start) {
		// The hook saw the Win key (the mask did not hold): just close Start, the tap already fired.
		if (in.sinceHookTap < 1500 || in.sinceHookWinUp < 1500) return Action::Dismiss;
		// Start opened from the keyboard without the hook seeing it (an elevated window was in
		// front, the hook was removed after a timeout, ...): Start -> the shell's launcher.
		return in.locked ? Action::Dismiss : Action::DismissAndTap;
	}
	if (in.kind == WindowKind::Search && in.sinceHookTap < 1500) return Action::Dismiss;
	return Action::None;
}

// Keyboard hook health: Windows silently removes a low-level hook whose callback times out
// (LowLevelHooksTimeout) and never says so. GetLastInputInfo still advances, so input newer than
// anything the hooks saw means they are gone. Not while an elevated window is in front or another
// desktop (UAC, Ctrl+Alt+Del) has the input: hooks legitimately see nothing then.
// Ticks are GetTickCount() values (wrap-safe differences).
inline bool hookLooksDead(std::uint32_t lastInput, std::uint32_t lastSeen, std::uint32_t now, bool fgElevated, bool otherDesktop) {
	if (fgElevated || otherDesktop) return false;
	auto newer = static_cast<std::int32_t>(lastInput - lastSeen);
	auto age = static_cast<std::int32_t>(now - lastInput);
	return newer > 500 && age >= 200 && age < 60000;
}

} // namespace qmlhost::desktop::startguard
