#include "sessionlock.hpp"

#include <atomic>
#include <vector>

#include <windows.h>

#include <qdir.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qguiapplication.h>
#include <qhash.h>
#include <qmutex.h>
#include <qjsondocument.h>
#include <qloggingcategory.h>
#include <qquickitem.h>
#include <qquickwindow.h>
#include <qscreen.h>
#include <qwindow.h>
#include <QtGui/qscreen_platform.h>

#include "stubhost.hpp"

Q_LOGGING_CATEGORY(logLock, "qmlhost.lock", QtInfoMsg);

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

namespace qmlhost {

namespace {

std::atomic<bool> gEngaged {false};     // NOLINT
std::atomic<int> gPause {0};            // NOLINT
std::atomic<quintptr> gOwner {0};       // NOLINT
std::atomic<DWORD> gLockHookTid {0};    // NOLINT: lock keyboard hook thread (the failsafe can end it)

QMutex gInstancesMutex;                        // NOLINT
QList<SessionLockHost*> gInstances;            // NOLINT: GUI thread objects
QMutex gEmergencyMutex;                        // NOLINT
std::vector<std::function<void()>> gEmergency; // NOLINT
QMutex gSurfaceHwndMutex;                      // NOLINT
QList<quintptr> gSurfaceHwnds;                 // NOLINT: native lock surfaces (the failsafe thread hides them)

constexpr UINT kHookQuit = WM_APP + 0x61;

bool guardForbidden() {
	return stubConfig().renderMode || qEnvironmentVariableIntValue("QMLHOST_SHIM_DRYRUN") == 1
	    || qEnvironmentVariableIntValue("QMLHOST_NO_POWER") == 1
	    || qEnvironmentVariableIntValue("QMLHOST_NO_LOCK_GUARD") == 1;
}

// ---- keyboard hook (own thread) --------------------------------------------------------------
LockKeyFilter gFilter; // NOLINT: only touched on the hook thread

LRESULT CALLBACK lockKeyboardProc(int code, WPARAM wp, LPARAM lp) {
	if (code == HC_ACTION) {
		const auto* k = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lp);
		const bool down = wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN;
		const bool alt = (k->flags & LLKHF_ALTDOWN) != 0;
		if (gFilter.feed(k->vkCode, down, alt)) return 1;
	}
	return CallNextHookEx(nullptr, code, wp, lp);
}

DWORD WINAPI lockHookThread(LPVOID ready) {
	MSG msg;
	PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE); // create the queue
	gFilter.reset();
	auto* hook = SetWindowsHookExW(WH_KEYBOARD_LL, lockKeyboardProc, GetModuleHandleW(nullptr), 0);
	gLockHookTid = GetCurrentThreadId();
	SetEvent(static_cast<HANDLE>(ready));
	while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
		if (msg.message == kHookQuit) break;
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	if (hook) UnhookWindowsHookEx(hook);
	gLockHookTid = 0;
	return 0;
}

QString processImageName(HWND hwnd) {
	DWORD pid = 0;
	GetWindowThreadProcessId(hwnd, &pid);
	if (pid == 0) return {};
	auto* proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
	if (!proc) return {};
	wchar_t path[MAX_PATH] {};
	DWORD size = MAX_PATH;
	QString name;
	if (QueryFullProcessImageNameW(proc, 0, path, &size)) name = QFileInfo(QString::fromWCharArray(path, size)).fileName().toLower();
	CloseHandle(proc);
	return name;
}

// Foreground windows the guard never fights: Task Manager (the documented way out), the
// credential / Windows Hello / UAC prompts.
bool exemptForeground(HWND fg) {
	if (fg == nullptr) return true;
	DWORD pid = 0;
	GetWindowThreadProcessId(fg, &pid);
	if (pid == GetCurrentProcessId()) return true; // our own popups and lock surfaces
	static const QStringList exempt {"taskmgr.exe", "credentialuibroker.exe", "consent.exe", "logonui.exe",
	                                 "lockapp.exe", "securityhealthsystray.exe"};
	return exempt.contains(processImageName(fg));
}

void forceForeground(HWND hwnd) {
	auto* fg = GetForegroundWindow();
	if (fg == hwnd) return;
	DWORD fgThread = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
	DWORD me = GetCurrentThreadId();
	bool attached = fgThread != 0 && fgThread != me && AttachThreadInput(me, fgThread, TRUE);
	SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
	BringWindowToTop(hwnd);
	SetForegroundWindow(hwnd);
	SetFocus(hwnd);
	if (attached) AttachThreadInput(me, fgThread, FALSE);
}

QMutex gSnapMutex;                       // NOLINT
QHash<quintptr, QImage> gSnapshots;      // NOLINT

QImage snapshotMonitor(HMONITOR mon) {
	MONITORINFO mi {sizeof(mi)};
	if (!GetMonitorInfoW(mon, &mi)) return {};
	auto r = mi.rcMonitor;
	int w = r.right - r.left;
	int h = r.bottom - r.top;
	auto* screen = GetDC(nullptr);
	auto* mem = CreateCompatibleDC(screen);
	auto* bmp = CreateCompatibleBitmap(screen, w, h);
	auto* old = SelectObject(mem, bmp);
	BitBlt(mem, 0, 0, w, h, screen, r.left, r.top, SRCCOPY | CAPTUREBLT);
	SelectObject(mem, old);
	BITMAPINFO bi {};
	bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	bi.bmiHeader.biWidth = w;
	bi.bmiHeader.biHeight = -h;
	bi.bmiHeader.biPlanes = 1;
	bi.bmiHeader.biBitCount = 32;
	bi.bmiHeader.biCompression = BI_RGB;
	QImage img(w, h, QImage::Format_RGB32);
	if (!GetDIBits(mem, bmp, 0, static_cast<UINT>(h), img.bits(), &bi, DIB_RGB_COLORS)) img = QImage();
	DeleteObject(bmp);
	DeleteDC(mem);
	ReleaseDC(nullptr, screen);
	return img;
}

} // namespace

QImage takeLockSnapshot(quintptr monitor) {
	QMutexLocker lock(&gSnapMutex);
	return gSnapshots.value(monitor);
}

// ---- manifest ------------------------------------------------------------------------------------
QString parseLockMode(const QJsonObject& manifest, QString* warning) {
	auto v = manifest.value("lockMode");
	if (v.isUndefined() || v.isNull()) return QStringLiteral("shell");
	auto s = v.toString().trimmed().toLower();
	if (s == "shell" || s == "windows") return s;
	if (warning) *warning = QString("shell.json: unknown lockMode \"%1\" (expected \"shell\" or \"windows\"); using \"shell\"").arg(v.toVariant().toString());
	return QStringLiteral("shell");
}

bool sessionLockEngaged() { return gEngaged.load(); }

int requestSessionUnlock(const QString& why) {
	QList<SessionLockHost*> hosts;
	{
		QMutexLocker lock(&gInstancesMutex);
		hosts = gInstances;
	}
	int asked = 0;
	for (auto* h: hosts) {
		if (!h->engaged()) continue;
		asked++;
		emit h->unlockRequested();
	}
	qCInfo(logLock).noquote() << "WlSessionLock: unlock requested by the host (" + why + "):" << asked << "engaged lock(s)";
	return asked;
}
void sessionLockPauseGuard(bool pause) { gPause.fetch_add(pause ? 1 : -1); }
quintptr sessionLockOwnerWindow() { return gOwner.load(); }

// ---- key filter ----------------------------------------------------------------------------------
void LockKeyFilter::reset() {
	this->held.fill(false);
	this->swallowed.fill(false);
}

bool LockKeyFilter::feed(unsigned vk, bool down, bool altFlag) {
	if (vk >= 256) return false;
	auto isDown = [&](unsigned k) { return this->held[k]; };
	if (!down) {
		this->held[vk] = false;
		bool s = this->swallowed[vk];
		this->swallowed[vk] = false;
		return s;
	}
	this->held[vk] = true;
	const bool ctrl = isDown(VK_LCONTROL) || isDown(VK_RCONTROL) || isDown(VK_CONTROL);
	const bool alt = altFlag || isDown(VK_LMENU) || isDown(VK_RMENU) || isDown(VK_MENU);
	bool swallow = false;
	switch (vk) {
	case VK_LWIN:
	case VK_RWIN: swallow = true; break;                     // Start, Win+D, Win+Tab, Win+R, ...
	case VK_TAB: swallow = alt; break;                       // Alt+Tab
	case VK_ESCAPE: swallow = alt || ctrl; break;            // Alt+Esc, Ctrl+Esc, Ctrl+Shift+Esc
	case VK_F4: swallow = alt; break;                        // Alt+F4 would close a surface
	case VK_SPACE: swallow = alt; break;                     // window menu
	default: break;
	}
	// Auto-repeat of a swallowed key stays swallowed.
	if (this->swallowed[vk]) swallow = true;
	if (swallow) this->swallowed[vk] = true;
	return swallow;
}

// ---- SessionLockHost -----------------------------------------------------------------------------
SessionLockHost::SessionLockHost(QObject* parent): QObject(parent) {
	this->timer.setInterval(250);
	QObject::connect(&this->timer, &QTimer::timeout, this, &SessionLockHost::reassert);
	QMutexLocker lock(&gInstancesMutex);
	gInstances.append(this);
}

SessionLockHost::~SessionLockHost() {
	{
		QMutexLocker lock(&gInstancesMutex);
		gInstances.removeAll(this);
	}
	this->release();
}

QString SessionLockHost::lockMode() const {
	const auto& dir = stubConfig().shellDir;
	if (!dir.isEmpty()) {
		QFile f(dir + "/shell.json");
		if (f.open(QFile::ReadOnly)) {
			QString warning;
			auto mode = parseLockMode(QJsonDocument::fromJson(f.readAll()).object(), &warning);
			if (!warning.isEmpty()) StubHost::warnUnsupported("Quickshell.Wayland", warning);
			return mode;
		}
	}
	return stubConfig().lockMode;
}

bool SessionLockHost::guardAllowed() const { return !guardForbidden(); }

QWindow* SessionLockHost::windowOf(QObject* surface) {
	if (surface == nullptr) return nullptr;
	if (auto* w = qobject_cast<QWindow*>(surface)) return w;
	if (auto* item = qvariant_cast<QQuickItem*>(surface->property("contentItem"))) return item->window();
	return nullptr;
}

// Excluded from every capture (WGC, BitBlt, PrintWindow): the lock's ScreencopyView sees the
// desktop underneath, and screenshots never show the lock. Windows 10 2004+; on older versions
// the call fails and the screen is snapshotted instead (the window is not shown yet).
void SessionLockHost::applyExclusion(QWindow* w) {
	if (w == nullptr || stubConfig().renderMode) return;
	auto* hwnd = reinterpret_cast<HWND>(w->winId());
	if (SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE)) return;
	qCInfo(logLock) << "WlSessionLock: WDA_EXCLUDEFROMCAPTURE failed" << GetLastError() << "- snapshotting the screen first";
	HMONITOR mon = nullptr;
	if (auto* scr = w->screen()) {
		if (auto* ws = scr->nativeInterface<QNativeInterface::QWindowsScreen>()) {
			mon = ws->handle();
		}
		if (mon == nullptr) {
			const auto g = scr->geometry();
			const qreal dpr = scr->devicePixelRatio();
			const QPoint c = g.topLeft() + QPoint(qRound(g.width() * dpr / 2.0), qRound(g.height() * dpr / 2.0));
			mon = MonitorFromPoint(POINT {c.x(), c.y()}, MONITOR_DEFAULTTONEAREST);
		}
	}
	if (mon) {
		auto img = snapshotMonitor(mon);
		QMutexLocker lock(&gSnapMutex);
		gSnapshots.insert(reinterpret_cast<quintptr>(mon), img);
	}
}

void SessionLockHost::prepareSurface(QObject* surface) {
	if (surface == nullptr) return;
	if (!this->prepared.contains(surface)) this->prepared.append(surface);
	// Quickshell creates the backing window on the next event-loop turn (or when shown) and
	// emits windowConnected() before showing it: apply the exclusion there, before first show.
	if (surface->metaObject()->indexOfSignal("windowConnected()") >= 0) {
		QObject::connect(surface, SIGNAL(windowConnected()), this, SLOT(onSurfaceWindowConnected()), Qt::UniqueConnection);
	}
	if (auto* w = windowOf(surface)) applyExclusion(w);
}

void SessionLockHost::onSurfaceWindowConnected() {
	auto* w = windowOf(this->sender());
	applyExclusion(w);
	if (w && !stubConfig().renderMode) {
		QMutexLocker lock(&gSurfaceHwndMutex);
		auto h = static_cast<quintptr>(w->winId());
		if (!gSurfaceHwnds.contains(h)) gSurfaceHwnds.append(h);
	}
}

void SessionLockHost::engage(const QList<QObject*>& surfaces) {
	this->surfaces.clear();
	for (auto* s: surfaces) {
		if (s) this->surfaces.append(s);
	}
	if (this->surfaces.isEmpty()) {
		qCWarning(logLock) << "WlSessionLock: no lock surface could be created; the lock guard stays off";
		return;
	}
	gEngaged = true;
	if (!this->mEngaged) {
		this->mEngaged = true;
		emit this->engagedChanged();
	}
	if (guardForbidden()) return;
	qCInfo(logLock) << "WlSessionLock (shell mode): engaged on" << this->surfaces.size() << "screen(s)";
	this->startHook();
	// The windows appear on the next event-loop turns; take the foreground as soon as they do.
	QTimer::singleShot(0, this, &SessionLockHost::reassert);
	QTimer::singleShot(60, this, &SessionLockHost::reassert);
	this->timer.start();
}

void SessionLockHost::addSurface(QObject* surface) {
	if (surface == nullptr || !this->mEngaged) return;
	this->surfaces.append(surface);
	if (!guardForbidden()) QTimer::singleShot(60, this, &SessionLockHost::reassert);
}

void SessionLockHost::release() {
	this->timer.stop();
	this->stopHook();
	this->surfaces.clear();
	// WlSessionLock destroys its surfaces right before this; any that is still on screen (a
	// config keeping its surface, a destroy that never happened) is hidden here, and once more
	// after the deferred deletes ran, so a transparent full-screen window can never keep eating
	// clicks after an unlock.
	this->hideLeftoverSurfaces(false);
	QPointer<SessionLockHost> self(this);
	QTimer::singleShot(400, this, [self] {
		if (self && !self->mEngaged) self->hideLeftoverSurfaces(true);
	});
	{
		QMutexLocker lock(&gSnapMutex);
		gSnapshots.clear();
	}
	gEngaged = false;
	gOwner = 0;
	if (this->mEngaged) {
		this->mEngaged = false;
		qCInfo(logLock) << "WlSessionLock: released";
		emit this->engagedChanged();
	}
}

int SessionLockHost::visibleSurfaceWindows() const {
	int n = 0;
	for (const auto& s: this->prepared) {
		if (!s) continue;
		auto* w = windowOf(s);
		if (!w) continue;
		bool visible = stubConfig().renderMode
		                   ? s->property("visible").toBool()
		                   : (w->isVisible() || (w->handle() && IsWindowVisible(reinterpret_cast<HWND>(w->winId()))));
		if (visible) n++;
	}
	return n;
}

bool SessionLockHost::guardsAlive() const { return this->hookThread != 0 || this->timer.isActive(); }

void SessionLockHost::hideLeftoverSurfaces(bool log) {
	QList<QPointer<QObject>> keep;
	for (const auto& s: this->prepared) {
		if (!s) continue;
		keep.append(s);
		auto* w = windowOf(s);
		if (!w) continue;
		bool nativeVisible = w->handle() && IsWindowVisible(reinterpret_cast<HWND>(w->winId()));
		if (!w->isVisible() && !nativeVisible && !s->property("visible").toBool()) continue;
		if (log) qCWarning(logLock) << "WlSessionLock: a lock surface was still visible after unlock; hidden";
		s->setProperty("visible", false);
		w->hide();
		if (w->handle() && !stubConfig().renderMode) {
			auto* h = reinterpret_cast<HWND>(w->winId());
			SetWindowPos(h, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
			ShowWindow(h, SW_HIDE);
		}
	}
	this->prepared = keep;
	QMutexLocker lock(&gSurfaceHwndMutex);
	QList<quintptr> live;
	for (auto h: gSurfaceHwnds)
		if (IsWindow(reinterpret_cast<HWND>(h)) && IsWindowVisible(reinterpret_cast<HWND>(h))) live.append(h);
	gSurfaceHwnds = live;
}

bool SessionLockHost::selfTestHookCycle(QString* detail) {
	this->startHook();
	bool started = this->hookThread != 0 && gLockHookTid.load() != 0;
	HANDLE dup = nullptr;
	if (auto* handle = static_cast<HANDLE>(this->hookThreadHandle))
		DuplicateHandle(GetCurrentProcess(), handle, GetCurrentProcess(), &dup, SYNCHRONIZE, FALSE, 0);
	this->stopHook();
	bool exited = dup && WaitForSingleObject(dup, 2000) == WAIT_OBJECT_0;
	if (dup) CloseHandle(dup);
	if (detail) *detail = QString("hook thread started %1, exited %2").arg(started).arg(exited);
	return started && exited && !this->guardsAlive() && gLockHookTid.load() == 0;
}

void SessionLockHost::reassert() {
	if (!this->mEngaged || guardForbidden()) return;
	HWND focusTarget = nullptr;
	HWND first = nullptr;
	POINT pt {};
	bool havePt = GetCursorPos(&pt) != FALSE;
	for (const auto& s: this->surfaces) {
		auto* w = windowOf(s);
		if (!w || !w->isVisible()) continue;
		auto* hwnd = reinterpret_cast<HWND>(w->winId());
		if (first == nullptr) first = hwnd;
		if (gPause.load() == 0) SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
		// Prefer the surface on the screen under the cursor.
		if (havePt && MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST) == MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST)) focusTarget = hwnd;
	}
	if (focusTarget == nullptr) focusTarget = first;
	if (focusTarget != nullptr && (gPause.load() == 0 || gOwner.load() == 0 || !IsWindow(reinterpret_cast<HWND>(gOwner.load())))) {
		gOwner = reinterpret_cast<quintptr>(focusTarget);
	}
	if (focusTarget == nullptr || gPause.load() > 0) return;
	auto* fg = GetForegroundWindow();
	if (exemptForeground(fg)) return;
	forceForeground(focusTarget);
}

void SessionLockHost::startHook() {
	if (this->hookThread) return;
	auto* ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	DWORD tid = 0;
	auto* thread = CreateThread(nullptr, 0, lockHookThread, ready, 0, &tid);
	if (thread) {
		WaitForSingleObject(ready, 2000);
		this->hookThread = tid;
		this->hookThreadHandle = thread;
	}
	CloseHandle(ready);
}

void SessionLockHost::stopHook() {
	if (!this->hookThread) return;
	PostThreadMessageW(this->hookThread, kHookQuit, 0, 0);
	WaitForSingleObject(static_cast<HANDLE>(this->hookThreadHandle), 2000);
	CloseHandle(static_cast<HANDLE>(this->hookThreadHandle));
	this->hookThread = 0;
	this->hookThreadHandle = nullptr;
}

} // namespace qmlhost

// ---- failsafe (Ctrl+Alt+Shift+Q) ---------------------------------------------------------------
namespace qmlhost {

namespace {

std::atomic<bool> gGuiAck {false}; // NOLINT

bool coversMonitor(HWND h) {
	RECT r {};
	if (!GetWindowRect(h, &r)) return false;
	MONITORINFO mi {sizeof(mi)};
	if (!GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi)) return false;
	return r.left <= mi.rcMonitor.left && r.top <= mi.rcMonitor.top && r.right >= mi.rcMonitor.right && r.bottom >= mi.rcMonitor.bottom;
}

BOOL CALLBACK collectFullScreen(HWND h, LPARAM lp) {
	DWORD pid = 0;
	GetWindowThreadProcessId(h, &pid);
	if (pid == GetCurrentProcessId() && IsWindowVisible(h) && coversMonitor(h)) reinterpret_cast<QList<HWND>*>(lp)->append(h);
	return TRUE;
}

QList<HWND> ownFullScreenWindows() {
	QList<HWND> out;
	EnumWindows(collectFullScreen, reinterpret_cast<LPARAM>(&out));
	return out;
}

DWORD WINAPI failsafeThread(LPVOID) {
	MSG msg;
	PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
	if (!RegisterHotKey(nullptr, 0x5146, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, 'Q')) {
		qCWarning(logLock) << "failsafe: Ctrl+Alt+Shift+Q could not be registered (error" << GetLastError() << ")";
		return 0;
	}
	while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
		if (msg.message != WM_HOTKEY) continue;
		qCWarning(logLock) << "failsafe: Ctrl+Alt+Shift+Q - releasing every lock, hook and focus grab";
		// Native part first: works even when the GUI thread hangs.
		gEngaged = false;
		if (auto tid = gLockHookTid.load()) PostThreadMessageW(tid, kHookQuit, 0, 0);
		{
			QMutexLocker lock(&gSurfaceHwndMutex);
			for (auto h: gSurfaceHwnds) ShowWindowAsync(reinterpret_cast<HWND>(h), SW_HIDE);
		}
		gGuiAck = false;
		if (auto* app = QCoreApplication::instance()) {
			QMetaObject::invokeMethod(app, [] {
				emergencyRelease();
				gGuiAck = true;
			}, Qt::QueuedConnection);
		}
		for (int i = 0; i < 20 && !gGuiAck.load(); i++) Sleep(50);
		if (!gGuiAck.load()) {
			qCWarning(logLock) << "failsafe: the GUI thread did not respond; hiding the full-screen windows";
			for (auto* h: ownFullScreenWindows()) ShowWindowAsync(h, SW_HIDE);
		}
	}
	return 0;
}

} // namespace

void registerEmergencyRelease(std::function<void()> handler) {
	QMutexLocker lock(&gEmergencyMutex);
	gEmergency.push_back(std::move(handler));
}

int emergencyRelease() {
	QList<SessionLockHost*> hosts;
	{
		QMutexLocker lock(&gInstancesMutex);
		hosts = gInstances;
	}
	for (auto* h: hosts) h->release();
	gEngaged = false;
	std::vector<std::function<void()>> handlers;
	{
		QMutexLocker lock(&gEmergencyMutex);
		handlers = gEmergency;
	}
	for (const auto& f: handlers) f();
	if (stubConfig().renderMode) return 0;
	int n = 0;
	for (auto* h: ownFullScreenWindows()) {
		auto ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
		SetWindowLongPtrW(h, GWL_EXSTYLE, ex | WS_EX_TRANSPARENT | WS_EX_LAYERED);
		SetWindowPos(h, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
		n++;
	}
	qCWarning(logLock) << "failsafe: released" << hosts.size() << "lock host(s);" << n << "full-screen window(s) made click-through";
	return n;
}

void installLockFailsafe() {
	static bool done = false;
	if (done || stubConfig().renderMode) return;
	done = true;
	DWORD tid = 0;
	if (auto* t = CreateThread(nullptr, 0, failsafeThread, nullptr, 0, &tid)) CloseHandle(t);
}

} // namespace qmlhost
