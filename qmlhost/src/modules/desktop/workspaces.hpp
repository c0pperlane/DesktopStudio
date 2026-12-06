#pragma once
// Workspace backends for Quickshell.Hyprland on Windows.
//
// WorkspaceBackend is the seam for alternative window managers: the default is Windows virtual
// desktops (VirtualDesktopBackend); SingleWorkspaceBackend is the fallback when the undocumented
// shell interfaces are unknown on this build. A komorebi/GlazeWM backend (workspaces from
// `komorebic state` / the GlazeWM IPC) can be added by implementing this interface and returning
// it from createWorkspaceBackend() when the tool is on PATH and running.

#include <functional>
#include <memory>

#include <qbytearray.h>
#include <qlist.h>
#include <qstring.h>

#include <windows.h>

namespace qmlhost::desktop {

constexpr int kWorkspacePinned = -1;
constexpr int kWorkspaceQueryFailed = -2;

struct WorkspaceInfo {
	int id = 0;      // 1-based, Hyprland style
	QString name;    // custom desktop name, else the id as text
	QByteArray key;  // backend key (virtual desktop GUID)
};

class WorkspaceBackend {
public:
	WorkspaceBackend() = default;
	virtual ~WorkspaceBackend() = default;
	WorkspaceBackend(const WorkspaceBackend&) = delete;
	WorkspaceBackend& operator=(const WorkspaceBackend&) = delete;

	[[nodiscard]] virtual QString kind() const = 0;   // "virtual-desktops", "single", "komorebi"
	[[nodiscard]] virtual QString status() const = 0; // one line for logs / diagnostics

	virtual QList<WorkspaceInfo> workspaces() = 0;
	virtual int current() = 0; // workspace id
	// Workspace id of a top-level window: > 0 a workspace, 0 unknown (GUID_NULL),
	// -1 (kWorkspacePinned) on every workspace, -2 (kWorkspaceQueryFailed) transient query failure.
	virtual int windowWorkspace(HWND hwnd) = 0;
	virtual bool switchTo(int id, bool animate = false) = 0;
	virtual bool moveWindow(HWND hwnd, int id) = 0;
	// Pins `hwnd` across all virtual desktops via IVirtualDesktopPinnedApps when supported.
	virtual bool pinWindow(HWND /*hwnd*/) { return false; }
	// Moves `hwnd` onto the current virtual desktop (IVirtualDesktopManager + MoveViewToDesktop).
	virtual bool moveWindowToCurrentDesktop(HWND /*hwnd*/) { return false; }
	// Appends a workspace (Hyprland creates workspaces on demand). False when unsupported.
	virtual bool createWorkspace() { return false; }
	// Releases and re-acquires backend IPC/COM interfaces (e.g. after Explorer restarts).
	virtual bool reconnect() { return false; }

	// Called (on the GUI thread) whenever the backend notices a change.
	std::function<void()> onChanged;
};

// Picks the best backend for this machine. `why` receives a status line.
std::unique_ptr<WorkspaceBackend> createWorkspaceBackend(QString* why);

} // namespace qmlhost::desktop
