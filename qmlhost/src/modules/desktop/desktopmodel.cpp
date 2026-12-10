#include "desktopmodel.hpp"

#include <algorithm>
#include <cmath>

#include <qcoreapplication.h>
#include <qdir.h>
#include <qfileinfo.h>
#include <qguiapplication.h>
#include <qscreen.h>
#include <qset.h>

#include <windows.h>
// windows.h first
#include <dwmapi.h>

#include "common.hpp"
#include "core/dshooks.hpp"
#include "launchfollow.hpp"
#include "switchanim.hpp"
#include "host/screens.hpp"

namespace qmlhost::desktop {

namespace {

DesktopModel* gModel = nullptr; // NOLINT
UINT gMsgTaskbarCreated = 0;   // NOLINT

LRESULT CALLBACK desktopEventWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
	if (msg == WM_NCCREATE) {
		auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
		SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
		return TRUE;
	}
	if (gMsgTaskbarCreated && msg == gMsgTaskbarCreated) {
		if (auto* model = reinterpret_cast<DesktopModel*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA))) {
			model->handleTaskbarCreated();
		}
		return 0;
	}
	if (msg == WM_DISPLAYCHANGE || msg == WM_DPICHANGED) {
		if (auto* model = reinterpret_cast<DesktopModel*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA))) {
			model->handleDisplayChange();
		}
		return 0;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

void CALLBACK winEventProc(HWINEVENTHOOK /*hook*/, DWORD event, HWND hwnd, LONG idObject, LONG idChild,
                           DWORD /*thread*/, DWORD /*time*/) {
	if (!hwnd || idObject != OBJID_WINDOW || idChild != CHILDID_SELF || !gModel) return;
	gModel->handleWinEvent(event, reinterpret_cast<quintptr>(hwnd));
}

HWND toHwnd(quintptr h) { return reinterpret_cast<HWND>(h); }

QString windowText(HWND h) {
	wchar_t buf[512];
	auto n = GetWindowTextW(h, buf, 512);
	return QString::fromWCharArray(buf, n > 0 ? n : 0);
}

QString windowClassName(HWND h) {
	wchar_t buf[256];
	auto n = GetClassNameW(h, buf, 256);
	return QString::fromWCharArray(buf, n > 0 ? n : 0);
}

QString processImage(quint32 pid) {
	HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
	if (!p) return {};
	wchar_t buf[MAX_PATH * 2];
	DWORD size = MAX_PATH * 2;
	QString path;
	if (QueryFullProcessImageNameW(p, 0, buf, &size)) path = QString::fromWCharArray(buf, static_cast<int>(size));
	CloseHandle(p);
	return QDir::fromNativeSeparators(path);
}

// UWP windows are hosted by ApplicationFrameHost; the app's own process owns the CoreWindow child.
quint32 uwpChildPid(HWND frame, quint32 framePid) {
	struct Find {
		quint32 framePid;
		quint32 found = 0;
	} find {framePid};
	EnumChildWindows(
	    frame,
	    [](HWND child, LPARAM raw) -> BOOL {
		    auto& f = *reinterpret_cast<Find*>(raw);
		    DWORD pid = 0;
		    GetWindowThreadProcessId(child, &pid);
		    if (pid && pid != f.framePid) {
			    f.found = pid;
			    return FALSE;
		    }
		    return TRUE;
	    },
	    reinterpret_cast<LPARAM>(&find)
	);
	return find.found;
}

} // namespace

DesktopModel* DesktopModel::instance() {
	if (!gModel) gModel = new DesktopModel(QCoreApplication::instance());
	return gModel;
}

DesktopModel::DesktopModel(QObject* parent): QObject(parent) {
	this->windowsTimer.setSingleShot(true);
	QObject::connect(&this->windowsTimer, &QTimer::timeout, this, &DesktopModel::refreshWindows);
	this->wsFallbackTimer.setSingleShot(true);
	QObject::connect(&this->wsFallbackTimer, &QTimer::timeout, this, &DesktopModel::refreshWorkspaces);
	this->explorerReconnectTimer.setSingleShot(true);
	this->explorerReconnectTimer.setInterval(300);
	QObject::connect(&this->explorerReconnectTimer, &QTimer::timeout, this, &DesktopModel::handleExplorerRestarted);
	if (fakeData()) this->initFake();
	else this->initLive();
}

bool DesktopModel::isSwitchRecent(qint64 windowMs) const {
	return this->mLastSwitchTimer.isValid() && this->mLastSwitchTimer.elapsed() < windowMs;
}

QString DesktopModel::backendKind() const {
	if (this->mFake) return "fake";
	return this->backend ? this->backend->kind() : "none";
}

const WindowInfo* DesktopModel::window(quintptr hwnd) const {
	auto it = this->mWindows.constFind(hwnd);
	return it == this->mWindows.constEnd() ? nullptr : &it.value();
}

QString DesktopModel::workspaceName(int id) const {
	for (const auto& w: this->mWorkspaces)
		if (w.id == id) return w.name;
	return QString::number(id);
}

// ---- fake data (matches the former QML stub) ----------------------------------------------
void DesktopModel::initFake() {
	this->mFake = true;
	this->mStatus = "fake data";
	for (int i = 1; i <= 5; i++) this->mWorkspaces.append(WorkspaceInfo {i, QString::number(i), QByteArray::number(i)});
	this->mCurrent = 2;
	this->mMonitors = {MonitorInfo {0, "DP-1", "Sample Display", QRect(0, 0, 1920, 1080), 1, QRect(0, 0, 1920, 1080), 60.0}};
	auto add = [this](quintptr h, const QString& title, const QString& cls, int ws, QRect rect) {
		WindowInfo w;
		w.hwnd = h;
		w.title = title;
		w.appClass = cls;
		w.winClass = cls;
		w.pid = static_cast<quint32>(h);
		w.rect = rect;
		w.workspace = ws;
		w.monitor = "DP-1";
		this->mWindows.insert(h, w);
		this->mOrder.append(h);
	};
	add(0x1001, "Terminal", "terminal", 1, QRect(10, 50, 940, 1020));
	add(0x1002, "Browser", "browser", 2, QRect(10, 50, 940, 1020));
	add(0x1003, "Editor", "editor", 2, QRect(970, 50, 940, 1020));
	this->mActive = 0x1002;
}

// ---- live ---------------------------------------------------------------------------------
void DesktopModel::initLive() {
	this->backend = createWorkspaceBackend(&this->mStatus);
	qCInfo(logDesktop).noquote() << "workspaces:" << this->mStatus;
	this->backend->onChanged = [this] {
		this->wsFallbackTimer.stop();
		this->refreshWorkspaces();
		this->scheduleWindows(10);
	};

	this->refreshMonitors();
	this->refreshWorkspaces();
	this->refreshWindows();
	this->updateActive(reinterpret_cast<quintptr>(GetForegroundWindow()));
	if (!renderMode()) LaunchFollow::instance()->attach(this);

	// Top-level (non-HWND_MESSAGE) hidden window to receive Explorer's TaskbarCreated broadcast.
	if (!gMsgTaskbarCreated) gMsgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
	WNDCLASSW wc {};
	wc.lpfnWndProc = desktopEventWndProc;
	wc.hInstance = GetModuleHandleW(nullptr);
	wc.lpszClassName = L"DesktopStudio.QmlHost.DesktopModelEvents";
	RegisterClassW(&wc);
	this->mEventHwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"", WS_POPUP,
	                                   0, 0, 0, 0, nullptr, nullptr, wc.hInstance, this);

	struct Range {
		DWORD min, max;
	};
	const Range ranges[] = {
	    {EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND},
	    {EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND},
	    {EVENT_OBJECT_CREATE, EVENT_OBJECT_HIDE},
	    {EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_NAMECHANGE},
	    {EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED},
	};
	for (const auto& r: ranges) {
		auto hook = SetWinEventHook(r.min, r.max, nullptr, winEventProc, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
		if (hook) this->hooks.append(hook);
	}
	if (QCoreApplication::instance()) {
		onShutdown(this, [this] {
			this->windowsTimer.stop();
			this->wsFallbackTimer.stop();
			this->explorerReconnectTimer.stop();
			if (this->mEventHwnd) {
				auto* w = static_cast<HWND>(this->mEventHwnd);
				this->mEventHwnd = nullptr;
				if (IsWindow(w)) DestroyWindow(w);
			}
			for (auto* h: this->hooks) UnhookWinEvent(static_cast<HWINEVENTHOOK>(h));
			this->hooks.clear();
			gModel = nullptr;
		});
	}
	if (qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
		for (auto* s: QGuiApplication::screens()) this->watchScreen(s);
		QObject::connect(qGuiApp, &QGuiApplication::screenAdded, this, [this](QScreen* s) {
			this->watchScreen(s);
			this->onScreenChanged();
		});
		QObject::connect(qGuiApp, &QGuiApplication::screenRemoved, this, [this](QScreen*) { this->onScreenChanged(); });
		QObject::connect(qGuiApp, &QGuiApplication::primaryScreenChanged, this, [this](QScreen*) { this->onScreenChanged(); });
	}
}

void DesktopModel::watchScreen(QScreen* s) {
	if (!s) return;
	QObject::connect(s, &QScreen::geometryChanged, this, &DesktopModel::onScreenChanged, Qt::UniqueConnection);
	QObject::connect(s, &QScreen::logicalDotsPerInchChanged, this, &DesktopModel::onScreenChanged, Qt::UniqueConnection);
}

void DesktopModel::onScreenChanged() {
	this->refreshMonitors();
	this->refreshWindows();
}

void DesktopModel::onTaskbarCreated() {
	if (this->mFake) return;
	this->explorerReconnectTimer.start(300);
}

void DesktopModel::handleExplorerRestarted() {
	if (this->mFake || !this->backend) return;
	qCInfo(logDesktop) << "TaskbarCreated received; reconnecting virtual desktop backend";
	this->backend->reconnect();
	emit this->explorerRestarted();
	this->refreshWorkspaces();
	this->refreshWindows();
}

void DesktopModel::scheduleWindows(int ms) {
	if (this->mFake) return;
	if (!this->windowsTimer.isActive() || this->windowsTimer.remainingTime() > ms) this->windowsTimer.start(ms);
}

void DesktopModel::refreshMonitors() {
	if (this->mFake) return;
	struct WinMonitorDesc {
		QRect physicalRect;
		QString deviceName;
		qreal refreshRate = 60.0;
	};
	QList<WinMonitorDesc> winMonitors;
	QHash<QString, WinMonitorDesc> byDev;
	EnumDisplayMonitors(
	    nullptr, nullptr,
	    [](HMONITOR mon, HDC, LPRECT, LPARAM raw) -> BOOL {
		    MONITORINFOEXW info {};
		    info.cbSize = sizeof(info);
		    if (GetMonitorInfoW(mon, &info)) {
			    auto& r = info.rcMonitor;
			    QString dev = QString::fromWCharArray(info.szDevice);
			    qreal hz = 60.0;
			    DEVMODEW dm {};
			    dm.dmSize = sizeof(dm);
			    if (EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1) {
				    hz = static_cast<qreal>(dm.dmDisplayFrequency);
			    }
			    reinterpret_cast<QList<WinMonitorDesc>*>(raw)->append(
			        {QRect(r.left, r.top, r.right - r.left, r.bottom - r.top), dev, hz}
			    );
		    }
		    return TRUE;
	    },
	    reinterpret_cast<LPARAM>(&winMonitors)
	);
	for (const auto& wm: winMonitors) byDev.insert(wm.deviceName.toLower(), wm);

	QList<MonitorInfo> list;
	if (qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
		auto screens = QGuiApplication::screens();
		if (qs::ds::hooks().filterScreens) screens = qs::ds::hooks().filterScreens(screens);
		for (auto* s: screens) {
			MonitorInfo m;
			m.id = static_cast<int>(list.size());
			m.name = screenAlias(s);
			m.description = s->name();
			m.geometry = qs::ds::screenGeometry(s);
			m.scale = s->devicePixelRatio();
			if (auto it = byDev.constFind(m.description.toLower()); it != byDev.constEnd()) {
				m.physicalGeometry = it->physicalRect;
				m.refreshRate = it->refreshRate > 1.0 ? it->refreshRate : (s->refreshRate() > 1.0 ? s->refreshRate() : 60.0);
			} else {
				m.physicalGeometry = QRect(
				    static_cast<int>(std::lround(m.geometry.x() * m.scale)),
				    static_cast<int>(std::lround(m.geometry.y() * m.scale)),
				    static_cast<int>(std::lround(m.geometry.width() * m.scale)),
				    static_cast<int>(std::lround(m.geometry.height() * m.scale))
				);
				m.refreshRate = s->refreshRate() > 1.0 ? s->refreshRate() : 60.0;
			}
			list.append(m);
		}
	}
	if (list.isEmpty()) {
		// No QGuiApplication (self-test): same session-stable alias scheme as screens.cpp.
		std::ranges::stable_sort(winMonitors, [](const auto& a, const auto& b) {
			if (a.physicalRect.x() != b.physicalRect.x()) return a.physicalRect.x() < b.physicalRect.x();
			if (a.physicalRect.y() != b.physicalRect.y()) return a.physicalRect.y() < b.physicalRect.y();
			return a.deviceName.compare(b.deviceName, Qt::CaseInsensitive) < 0;
		});
		QList<ScreenAliasRegistry::ScreenDesc> descs;
		descs.reserve(winMonitors.size());
		for (const auto& wm: winMonitors) descs.append({wm.deviceName, wm.physicalRect});
		for (const auto& wm: winMonitors) {
			MonitorInfo m;
			m.id = static_cast<int>(list.size());
			m.name = screenAliasForDevice(wm.deviceName, descs);
			m.description = wm.deviceName;
			m.geometry = wm.physicalRect;
			m.physicalGeometry = wm.physicalRect;
			m.refreshRate = wm.refreshRate;
			list.append(m);
		}
	}
	if (list != this->mMonitors) {
		QString prevFocusedName;
		for (const auto& m: this->mMonitors) {
			if (m.id == this->mFocusedMonitor) {
				prevFocusedName = m.name;
				break;
			}
		}
		this->mMonitors = list;
		// Preserve focused monitor across id shifts, or clamp mFocusedMonitor if unplugged.
		bool focusedFound = false;
		bool focusedIdChanged = false;
		bool focusedUnplugged = false;
		QString focusedName;
		if (!prevFocusedName.isEmpty()) {
			for (const auto& m: this->mMonitors) {
				if (m.name == prevFocusedName) {
					focusedFound = true;
					focusedName = m.name;
					if (this->mFocusedMonitor != m.id) {
						this->mFocusedMonitor = m.id;
						focusedIdChanged = true;
					}
					break;
				}
			}
		} else {
			for (const auto& m: this->mMonitors) {
				if (m.id == this->mFocusedMonitor) {
					focusedFound = true;
					focusedName = m.name;
					break;
				}
			}
		}
		if (!focusedFound) {
			int nextId = this->mMonitors.isEmpty() ? 0 : this->mMonitors.first().id;
			focusedName = this->mMonitors.isEmpty() ? QString() : this->mMonitors.first().name;
			if (nextId != this->mFocusedMonitor || !prevFocusedName.isEmpty()) {
				this->mFocusedMonitor = nextId;
				focusedUnplugged = true;
			}
		}
		// Synchronously update window monitor assignments BEFORE emitting monitorsChanged()
		// so Manager never sees stale info->monitor.
		QList<quintptr> monChangedHwnds;
		for (auto h: this->mOrder) {
			auto it = this->mWindows.find(h);
			if (it == this->mWindows.end()) continue;
			QString newAlias;
			int newId = this->monitorIdFor(h, &newAlias);
			if (it->monitorId != newId || it->monitor != newAlias) {
				it->monitorId = newId;
				it->monitor = newAlias;
				monChangedHwnds.append(h);
			}
		}
		emit this->monitorsChanged();
		for (auto h: monChangedHwnds) emit this->windowChanged(h);
		if (focusedUnplugged) {
			emit this->rawEvent("focusedmon", focusedName + ',' + this->workspaceName(this->mCurrent));
			emit this->rawEvent("focusedmonv2", QString("%1,%2").arg(focusedName).arg(this->mCurrent));
			emit this->focusedMonitorChanged();
		} else if (focusedIdChanged) {
			emit this->focusedMonitorChanged();
		}
	}
}

int DesktopModel::monitorIdFor(quintptr hwnd, QString* alias) const {
	auto mon = MonitorFromWindow(toHwnd(hwnd), MONITOR_DEFAULTTONEAREST);
	MONITORINFOEXW info {};
	info.cbSize = sizeof(info);
	if (mon && GetMonitorInfoW(mon, &info)) {
		auto dev = QString::fromWCharArray(info.szDevice);
		for (const auto& m: this->mMonitors) {
			if (m.description.compare(dev, Qt::CaseInsensitive) == 0) {
				if (alias) *alias = m.name;
				return m.id;
			}
		}
	}
	if (alias) *alias = this->mMonitors.isEmpty() ? QString("DP-1") : this->mMonitors.first().name;
	return this->mMonitors.isEmpty() ? 0 : this->mMonitors.first().id;
}

void DesktopModel::refreshWorkspaces() {
	if (this->mFake || !this->backend) return;
	auto list = this->backend->workspaces();
	auto cur = this->backend->current();

	bool listChanged = false;
	if (list.size() != this->mWorkspaces.size()) listChanged = true;
	for (qsizetype i = 0; !listChanged && i < list.size(); i++)
		listChanged = list[i].key != this->mWorkspaces[i].key || list[i].name != this->mWorkspaces[i].name;
	if (listChanged) {
		QSet<QByteArray> oldKeys;
		for (const auto& w: this->mWorkspaces) oldKeys.insert(w.key);
		QSet<QByteArray> newKeys;
		for (const auto& w: list) newKeys.insert(w.key);
		auto old = this->mWorkspaces;
		this->mWorkspaces = list;
		for (const auto& w: old) {
			if (!newKeys.contains(w.key)) {
				emit this->rawEvent("destroyworkspace", w.name);
				emit this->rawEvent("destroyworkspacev2", QString("%1,%2").arg(w.id).arg(w.name));
			}
		}
		for (const auto& w: list) {
			if (!oldKeys.contains(w.key)) {
				emit this->rawEvent("createworkspace", w.name);
				emit this->rawEvent("createworkspacev2", QString("%1,%2").arg(w.id).arg(w.name));
			}
		}
		emit this->workspacesChanged();
	}
	if (cur != this->mCurrent) {
		this->mCurrent = cur;
		// Also covers switches done through Task View / Win+Ctrl+Arrow, not only our dispatch:
		// focus grabs ignore the foreground handoff for a moment (see HyprlandFocusGrab).
		this->mLastSwitchTimer.restart();
		auto name = this->workspaceName(cur);
		emit this->rawEvent("workspace", name);
		emit this->rawEvent("workspacev2", QString("%1,%2").arg(cur).arg(name));
		emit this->currentWorkspaceChanged();
		this->scheduleWindows(10);
	}
}

bool DesktopModel::readWindow(quintptr hwnd, WindowInfo& out) {
	auto h = toHwnd(hwnd);
	if (!IsWindow(h) || !IsWindowVisible(h)) return false;
	if (GetAncestor(h, GA_ROOT) != h) return false;
	auto ex = GetWindowLongW(h, GWL_EXSTYLE);
	bool appWindow = (ex & WS_EX_APPWINDOW) != 0;
	if (!appWindow) {
		if (ex & WS_EX_TOOLWINDOW) return false;
		if (ex & WS_EX_NOACTIVATE) return false;
		if (GetWindow(h, GW_OWNER) != nullptr) return false;
		if (GetWindowTextLengthW(h) == 0) return false;
	}
	auto cls = windowClassName(h);
	static const QStringList skipClasses = {"Progman", "WorkerW", "Shell_TrayWnd", "Shell_SecondaryTrayWnd"};
	if (skipClasses.contains(cls)) return false;

	int ws = this->backend ? this->backend->windowWorkspace(h) : 1;
	const auto prevIt = this->mWindows.constFind(hwnd);
	const WindowInfo* prev = prevIt == this->mWindows.constEnd() ? nullptr : &prevIt.value();
	if (ws == kWorkspaceQueryFailed) {
		// Transient COM/RPC failure during input-sync or desktop switch: keep previous workspace if known.
		ws = prev ? prev->workspace : 0;
	}
	DWORD cloaked = 0;
	DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
	if (cloaked != 0) {
		// Windows on other virtual desktops are cloaked by the shell (DWM_CLOAKED_SHELL);
		// app-cloaked windows (suspended UWP frames, hidden views) are genuinely hidden.
		if ((cloaked & DWM_CLOAKED_APP) || !(cloaked & DWM_CLOAKED_SHELL)) return false;
		if (ws <= 0) {
			if (prev && prev->workspace > 0) ws = prev->workspace;
			else return false;
		}
	}
	if (ws == 0) ws = (prev && prev->workspace > 0) ? prev->workspace : this->mCurrent;

	out.hwnd = hwnd;
	out.title = windowText(h);
	out.winClass = cls;
	DWORD pid = 0;
	GetWindowThreadProcessId(h, &pid);
	out.pid = pid;
	auto exe = this->exeCache.value(pid);
	if (exe.isEmpty()) {
		exe = processImage(pid);
		if (exe.endsWith("/ApplicationFrameHost.exe", Qt::CaseInsensitive)) {
			if (auto child = uwpChildPid(h, pid)) {
				out.pid = child;
				exe = processImage(child);
			} else {
				exe.clear(); // not cached: the CoreWindow may appear later
			}
		}
		if (!exe.isEmpty()) this->exeCache.insert(pid, exe);
	}
	out.exePath = exe;
	out.appClass = exe.isEmpty() ? cls.toLower() : QFileInfo(exe).completeBaseName().toLower();

	RECT r {};
	if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r)))) GetWindowRect(h, &r);
	out.rect = QRect(r.left, r.top, r.right - r.left, r.bottom - r.top);
	out.minimized = IsIconic(h) != FALSE;
	out.maximized = IsZoomed(h) != FALSE;
	out.workspace = ws;
	out.monitorId = this->monitorIdFor(hwnd, &out.monitor);
	out.fullscreen = false;
	if (auto mon = MonitorFromWindow(h, MONITOR_DEFAULTTONULL)) {
		MONITORINFO mi {};
		mi.cbSize = sizeof(mi);
		RECT wr {};
		GetWindowRect(h, &wr);
		if (GetMonitorInfoW(mon, &mi) && !out.minimized) {
			out.fullscreen = wr.left <= mi.rcMonitor.left && wr.top <= mi.rcMonitor.top &&
			                 wr.right >= mi.rcMonitor.right && wr.bottom >= mi.rcMonitor.bottom &&
			                 !(GetWindowLongW(h, GWL_STYLE) & WS_CAPTION);
		}
	}
	return true;
}

void DesktopModel::refreshWindows() {
	if (this->mFake) return;
	if (this->backend && this->backend->current() != this->mCurrent) {
		this->refreshWorkspaces();
	}
	QList<quintptr> found;
	EnumWindows(
	    [](HWND h, LPARAM raw) -> BOOL {
		    reinterpret_cast<QList<quintptr>*>(raw)->append(reinterpret_cast<quintptr>(h));
		    return TRUE;
	    },
	    reinterpret_cast<LPARAM>(&found)
	);

	QHash<quintptr, WindowInfo> next;
	for (auto h: found) {
		WindowInfo w;
		auto old = this->mWindows.constFind(h);
		if (old != this->mWindows.constEnd()) w.urgent = old->urgent;
		if (this->readWindow(h, w)) next.insert(h, w);
	}

	// Removed (keep creation order for the rest).
	for (qsizetype i = 0; i < this->mOrder.size();) {
		auto h = this->mOrder[i];
		if (next.contains(h)) {
			i++;
			continue;
		}
		this->mOrder.removeAt(i);
		emit this->rawEvent("closewindow", hwndAddress(h));
		emit this->windowRemoved(h);
		this->mWindows.remove(h);
		if (h == this->mActive) {
			this->mActive = 0;
			emit this->rawEvent("activewindow", ",");
			emit this->rawEvent("activewindowv2", "");
			emit this->activeWindowChanged();
		}
	}
	// Changed.
	for (auto h: this->mOrder) {
		auto& cur = this->mWindows[h];
		const auto& nw = next[h];
		if (cur == nw) continue;
		bool titleChanged = cur.title != nw.title;
		bool wsChanged = cur.workspace != nw.workspace;
		bool minChanged = cur.minimized != nw.minimized;
		bool fsChanged = cur.fullscreen != nw.fullscreen;
		bool monChanged = cur.monitorId != nw.monitorId || cur.monitor != nw.monitor;
		cur = nw;
		auto addr = hwndAddress(h);
		if (titleChanged) {
			emit this->rawEvent("windowtitle", addr);
			emit this->rawEvent("windowtitlev2", addr + ',' + nw.title);
		}
		if (wsChanged) {
			auto name = this->workspaceName(nw.workspace);
			emit this->rawEvent("movewindow", addr + ',' + name);
			emit this->rawEvent("movewindowv2", QString("%1,%2,%3").arg(addr).arg(nw.workspace).arg(name));
		}
		if (minChanged) emit this->rawEvent("minimized", addr + (nw.minimized ? ",1" : ",0"));
		if (fsChanged && h == this->mActive) emit this->rawEvent("fullscreen", nw.fullscreen ? "1" : "0");
		emit this->windowChanged(h);
		if (monChanged && h == this->mActive) this->updateFocusedMonitor();
		if (titleChanged && h == this->mActive) {
			emit this->rawEvent("activewindow", nw.appClass + ',' + nw.title);
		}
	}
	// Added, in z-order (top first).
	for (auto h: found) {
		if (!next.contains(h) || this->mWindows.contains(h)) continue;
		const auto& w = next[h];
		this->mWindows.insert(h, w);
		this->mOrder.append(h);
		emit this->rawEvent(
		    "openwindow", QString("%1,%2,%3,%4").arg(hwndAddress(h), this->workspaceName(w.workspace), w.appClass, w.title)
		);
		emit this->windowAdded(h);
	}
	// The foreground window may have become trackable.
	auto fg = reinterpret_cast<quintptr>(GetForegroundWindow());
	if (fg && fg != this->mActive && this->mWindows.contains(fg)) this->updateActive(fg);
}

void DesktopModel::updateActive(quintptr hwnd) {
	if (this->mFake) return;
	auto root = hwnd ? reinterpret_cast<quintptr>(GetAncestor(toHwnd(hwnd), GA_ROOT)) : 0;
	if (root && !this->mWindows.contains(root)) {
		auto ownerRoot = reinterpret_cast<quintptr>(GetAncestor(toHwnd(hwnd), GA_ROOTOWNER));
		if (this->mWindows.contains(ownerRoot)) root = ownerRoot;
	}
	quintptr next = 0;
	if (root && this->mWindows.contains(root)) {
		next = root;
	} else if (root) {
		// Our own panels and the taskbar never take Hyprland focus; keep the previous window.
		DWORD pid = 0;
		GetWindowThreadProcessId(toHwnd(root), &pid);
		auto cls = windowClassName(toHwnd(root));
		if (pid == GetCurrentProcessId() || cls == "Shell_TrayWnd" || cls == "Shell_SecondaryTrayWnd" ||
		    cls == "NotifyIconOverflowWindow" || cls == "TopLevelWindowForOverflowXamlIsland" ||
		    cls == "Windows.UI.Core.CoreWindow" || cls == "XamlExplorerHostIslandWindow" ||
		    isDesktopStudioExe(processImage(pid), QCoreApplication::applicationDirPath()))
			return;
		// Maybe a window we have not seen yet.
		this->scheduleWindows(10);
	}
	if (next == this->mActive) return;
	this->mActive = next;
	if (const auto* w = this->window(next)) {
		emit this->rawEvent("activewindow", w->appClass + ',' + w->title);
		emit this->rawEvent("activewindowv2", hwndAddress(next));
	} else {
		emit this->rawEvent("activewindow", ",");
		emit this->rawEvent("activewindowv2", "");
	}
	emit this->activeWindowChanged();
	this->updateFocusedMonitor();
}

void DesktopModel::setFocusedMonitor(int id) {
	QString name;
	bool found = false;
	for (const auto& m: this->mMonitors) {
		if (m.id == id) {
			name = m.name;
			found = true;
			break;
		}
	}
	if (!found || id == this->mFocusedMonitor) return;
	this->mFocusedMonitor = id;
	emit this->rawEvent("focusedmon", name + ',' + this->workspaceName(this->mCurrent));
	emit this->rawEvent("focusedmonv2", QString("%1,%2").arg(name).arg(this->mCurrent));
	emit this->focusedMonitorChanged();
}

void DesktopModel::updateFocusedMonitor() {
	if (const auto* w = this->window(this->mActive)) this->setFocusedMonitor(w->monitorId);
}

void DesktopModel::onWinEvent(unsigned long event, quintptr hwnd) {
	switch (event) {
	case EVENT_SYSTEM_FOREGROUND: this->updateActive(hwnd); break;
	case EVENT_OBJECT_CREATE:
	case EVENT_OBJECT_SHOW:
	case EVENT_OBJECT_UNCLOAKED:
		if (GetAncestor(toHwnd(hwnd), GA_ROOT) == toHwnd(hwnd)) this->scheduleWindows();
		break;
	case EVENT_OBJECT_DESTROY:
	case EVENT_OBJECT_HIDE:
	case EVENT_OBJECT_CLOAKED:
		if (this->mWindows.contains(hwnd)) this->scheduleWindows();
		break;
	case EVENT_OBJECT_NAMECHANGE:
	case EVENT_SYSTEM_MINIMIZESTART:
	case EVENT_SYSTEM_MINIMIZEEND:
		if (this->mWindows.contains(hwnd)) this->scheduleWindows(event == EVENT_OBJECT_NAMECHANGE ? 15 : 5);
		break;
	case EVENT_OBJECT_LOCATIONCHANGE:
		if (this->mWindows.contains(hwnd)) this->scheduleWindows(150);
		break;
	default: break;
	}
}

// ---- actions ------------------------------------------------------------------------------
bool DesktopModel::actionsAllowed(const char* what) const {
	if (this->mFake) return true;
	if (renderMode()) {
		logOnce(QString("render-action:") + what, QString("desktop: %1 ignored in --render mode (system state is never changed)").arg(what));
		return false;
	}
	return true;
}

// Hyprland creates workspace N on demand: append virtual desktops up to N (at most 10 in all).
bool DesktopModel::ensureWorkspace(int id) {
	bool exists = false;
	for (const auto& w: this->mWorkspaces) exists = exists || w.id == id;
	if (exists) return true;
	if (this->mFake || !this->backend || id < 1 || id > 10) return false;
	auto count = static_cast<int>(this->mWorkspaces.size());
	while (count < id && this->backend->createWorkspace()) count++;
	if (count < id) {
		logOnce(QString("ws-missing:%1").arg(id), QString("desktop: workspace %1 does not exist and virtual desktops cannot be created here (%2)").arg(id).arg(this->backend->status()));
		this->refreshWorkspaces();
		return false;
	}
	qCInfo(logDesktop).noquote() << QString("desktop: created virtual desktops up to workspace %1").arg(id);
	this->refreshWorkspaces();
	return true;
}

bool DesktopModel::switchWorkspace(int id) {
	if (!this->actionsAllowed("workspace switch")) return false;
	if (!this->ensureWorkspace(id)) return false;
	this->mLastSwitchTimer.restart();
	if (this->mFake) {
		if (id == this->mCurrent) return true;
		this->mCurrent = id;
		auto name = this->workspaceName(id);
		emit this->rawEvent("workspace", name);
		emit this->rawEvent("workspacev2", QString("%1,%2").arg(id).arg(name));
		emit this->currentWorkspaceChanged();
		return true;
	}
	LaunchFollow::cancel();
	const int fromId = this->mCurrent;
	const bool animate = (fromId != id) && DesktopSwitchAnimator::instance().shouldAnimate();
	const bool ok = DesktopSwitchAnimator::instance().switchWithAnimation(fromId, id, this->backend.get(), [this, id] {
		if (id != this->mCurrent) {
			this->mCurrent = id;
			auto name = this->workspaceName(id);
			emit this->rawEvent("workspace", name);
			emit this->rawEvent("workspacev2", QString("%1,%2").arg(id).arg(name));
			emit this->currentWorkspaceChanged();
		}
	});
	if (!ok) return false;
	this->windowsTimer.stop();
	this->scheduleWindows(animate ? 140 : 40);
	this->wsFallbackTimer.start(animate ? 320 : 80);
	return true;
}

bool DesktopModel::pinWindow(quintptr hwnd) {
	if (this->mFake || renderMode() || !this->backend || !hwnd) return false;
	return this->backend->pinWindow(toHwnd(hwnd));
}

bool DesktopModel::moveWindowToCurrentDesktop(quintptr hwnd) {
	if (this->mFake || renderMode() || !this->backend || !hwnd) return false;
	return this->backend->moveWindowToCurrentDesktop(toHwnd(hwnd));
}

bool DesktopModel::moveAnyWindow(quintptr hwnd, int id) {
	if (this->mWindows.contains(hwnd) || this->mFake) return this->moveWindow(hwnd, id);
	if (!this->actionsAllowed("move window")) return false;
	if (!this->backend || !IsWindow(toHwnd(hwnd)) || !this->ensureWorkspace(id)) return false;
	auto ok = this->backend->moveWindow(toHwnd(hwnd), id);
	this->scheduleWindows(60);
	return ok;
}

int DesktopModel::workspaceOf(quintptr hwnd) {
	if (this->mFake || !this->backend) {
		const auto* w = this->window(hwnd);
		return w ? w->workspace : 0;
	}
	return this->backend->windowWorkspace(toHwnd(hwnd));
}

int DesktopModel::liveCurrentWorkspace() {
	if (this->mFake || !this->backend) return this->mCurrent;
	return this->backend->current();
}

bool DesktopModel::moveWindow(quintptr hwnd, int id) {
	if (!this->actionsAllowed("move window")) return false;
	auto it = this->mWindows.find(hwnd);
	if (it == this->mWindows.end()) return false;
	if (this->mFake) {
		if (it->workspace == id) return true;
		it->workspace = id;
		auto name = this->workspaceName(id);
		emit this->rawEvent("movewindow", hwndAddress(hwnd) + ',' + name);
		emit this->windowChanged(hwnd);
		return true;
	}
	if (!this->ensureWorkspace(id)) return false;
	auto ok = this->backend->moveWindow(toHwnd(hwnd), id);
	this->scheduleWindows(60);
	return ok;
}

bool DesktopModel::focusWindow(quintptr hwnd) {
	if (!this->actionsAllowed("focus window")) return false;
	if (!this->mWindows.contains(hwnd)) return false;
	if (this->mFake) {
		this->mActive = hwnd;
		emit this->activeWindowChanged();
		this->updateFocusedMonitor();
		return true;
	}
	auto h = toHwnd(hwnd);
	if (IsIconic(h)) ShowWindowAsync(h, SW_RESTORE);
	if (!SetForegroundWindow(h)) {
		// Foreground lock: a synthetic Alt tap lets the next SetForegroundWindow through.
		INPUT in[2] {};
		in[0].type = INPUT_KEYBOARD;
		in[0].ki.wVk = VK_MENU;
		in[1] = in[0];
		in[1].ki.dwFlags = KEYEVENTF_KEYUP;
		SendInput(2, in, sizeof(INPUT));
		SetForegroundWindow(h);
	}
	if (hwnd == this->mActive || reinterpret_cast<quintptr>(GetForegroundWindow()) == hwnd) {
		this->updateFocusedMonitor();
	}
	return true;
}

bool DesktopModel::closeWindow(quintptr hwnd) {
	if (!this->actionsAllowed("close window")) return false;
	if (!this->mWindows.contains(hwnd)) return false;
	if (this->mFake) return true;
	return PostMessageW(toHwnd(hwnd), WM_CLOSE, 0, 0) != FALSE;
}

bool DesktopModel::setMinimized(quintptr hwnd, bool minimized) {
	if (!this->actionsAllowed("minimize window")) return false;
	if (!this->mWindows.contains(hwnd) || this->mFake) return this->mFake;
	return ShowWindowAsync(toHwnd(hwnd), minimized ? SW_MINIMIZE : SW_RESTORE) != FALSE;
}

bool DesktopModel::setMaximized(quintptr hwnd, bool maximized) {
	if (!this->actionsAllowed("maximize window")) return false;
	if (!this->mWindows.contains(hwnd) || this->mFake) return this->mFake;
	return ShowWindowAsync(toHwnd(hwnd), maximized ? SW_MAXIMIZE : SW_RESTORE) != FALSE;
}

} // namespace qmlhost::desktop