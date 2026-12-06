// Quickshell.Wayland.WlSessionLock on Windows.
//
// Setting `locked` creates one `surface` (a full-screen WlSessionLockSurface window) per screen.
// What happens next depends on shell.json "lockMode" (read at every lock, see
// src/modules/support/sessionlock.hpp):
//   "shell" (default): the surfaces are the lock UI. They are excluded from screen capture,
//     kept topmost and in the foreground, Win-key / Alt+Tab style shortcuts are swallowed, and
//     screens connected while locked get a surface too. The lock ends only when the config sets
//     `locked = false` (normally after a successful PamContext). Windows is not locked.
//   "windows": after showing the surfaces, LockWorkStation(); `locked` returns to false once
//     Windows reports the session unlocked.
// Neither mode is a security boundary of its own: Ctrl+Alt+Del cannot be blocked and ending
// QmlHostCore.exe ends the lock. Under --render the surfaces are created (so a lock screen can
// be rendered with --ipc "lock lock") but nothing is hooked and Windows is never locked; the
// same holds for --self-test, QMLHOST_NO_POWER=1 and QMLHOST_NO_LOCK_GUARD=1.
import QtQuick
import Quickshell
import DesktopStudio.QmlHost

QtObject {
	id: root

	property bool locked: false
	// Upstream: true once the compositor confirmed every screen is covered. Here: while the
	// surfaces are shown.
	readonly property bool secure: locked && surfaces.length > 0
	// Upstream's default property: the per-screen lock surface (implicitly wrapped in a Component).
	default property Component surface: null
	property list<QtObject> surfaces

	signal lockStateChanged()
	signal secureStateChanged()
	signal surfaceComponentChanged()

	property bool _sawWindowsLock: false
	property string _mode: "shell"

	function _createSurface(screen): QtObject {
		if (!root.surface)
			return null;
		const window = root.surface.createObject(root, { screen: screen });
		if (!window)
			return null;
		SessionLockHost.prepareSurface(window);
		window.visible = true;
		return window;
	}

	function _lock(): void {
		root._mode = SessionLockHost.lockMode();
		const created = [];
		for (const screen of Quickshell.screens) {
			const window = root._createSurface(screen);
			if (window)
				created.push(window);
		}
		root.surfaces = created;
		root._sawWindowsLock = false;
		if (root._mode === "windows") {
			if (StubHost.lockWorkStation())
				root._poll.start();
		} else {
			SessionLockHost.engage(created);
		}
	}

	function _unlock(): void {
		root._poll.stop();
		// Copy first: a list<QtObject> property read into JS is a live reference, so after
		// `surfaces = []` it would be empty and the (transparent, topmost, full-screen) surfaces
		// would stay alive and swallow every click on the desktop.
		const old = [];
		for (let i = 0; i < root.surfaces.length; i++)
			old.push(root.surfaces[i]);
		root.surfaces = [];
		for (const window of old) {
			if (!window)
				continue;
			window.visible = false;
			window.destroy();
		}
		// Hides any surface window that is still on screen (native failsafe), drops the guards.
		SessionLockHost.release();
	}

	// Screens connected or removed while locked.
	function _syncScreens(): void {
		if (!root.locked)
			return;
		const kept = [];
		const current = [];
		for (let i = 0; i < root.surfaces.length; i++)
			current.push(root.surfaces[i]);
		for (const window of current) {
			if (window && Quickshell.screens.indexOf(window.screen) >= 0)
				kept.push(window);
			else if (window)
				window.destroy();
		}
		for (const screen of Quickshell.screens) {
			if (kept.some(w => w.screen === screen))
				continue;
			const window = root._createSurface(screen);
			if (window) {
				kept.push(window);
				if (root._mode !== "windows")
					SessionLockHost.addSurface(window);
			}
		}
		root.surfaces = kept;
	}

	onLockedChanged: {
		root.locked ? root._lock() : root._unlock();
		root.lockStateChanged();
	}
	onSecureChanged: root.secureStateChanged()
	onSurfaceChanged: root.surfaceComponentChanged()

	// The host ends the lock (Windows locked the session itself; its sign-in already asked).
	property Connections _hostUnlock: Connections {
		target: SessionLockHost
		function onUnlockRequested(): void {
			if (root.locked)
				root.locked = false;
		}
	}

	property Connections _screens: Connections {
		target: Quickshell
		function onScreensChanged(): void {
			root._syncScreens();
		}
	}

	property Timer _poll: Timer {
		interval: 750
		repeat: true
		onTriggered: {
			if (StubHost.windowsSessionLocked())
				root._sawWindowsLock = true;
			else if (root._sawWindowsLock)
				root.locked = false;
		}
	}

	Component.onDestruction: {
		if (root.locked)
			SessionLockHost.release();
	}
}
