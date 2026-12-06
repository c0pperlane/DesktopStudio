#include "launchfollow.hpp"

#include <algorithm>

#include <qcoreapplication.h>
#include <qdatetime.h>
#include <qhash.h>
#include <qmutex.h>
#include <qthread.h>

#include <windows.h>
// windows.h first
#include <appmodel.h>
#include <objbase.h>
#include <propsys.h>
#include <shellapi.h>

#include "common.hpp"
#include "desktopmodel.hpp"

namespace qmlhost::desktop {

namespace {

LaunchFollow* gFollow = nullptr; // NOLINT
QMutex gCatalogMutex;            // NOLINT
launchfollow::Catalog gCatalog;  // NOLINT

// PKEY_AppUserModel_ID {9F4C2855-9F79-4B39-A8D0-E1D42DE1D5F3}, 5 (propkey.h needs the full SDK headers).
const PROPERTYKEY kPkeyAumid = {{0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}}, 5};

qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }

bool disabledByEnv() {
	static const bool off = qEnvironmentVariable("QMLHOST_LAUNCH_FOLLOW") == "0";
	return off;
}

bool sideEffectsOff() {
	return disabledByEnv() || fakeData() || renderMode() || qEnvironmentVariable("QMLHOST_SHIM_DRYRUN") == "1";
}

QString processExe(DWORD pid) {
	auto* h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
	if (!h) return {};
	wchar_t buf[MAX_PATH * 2] {};
	DWORD n = MAX_PATH * 2;
	QString out;
	if (QueryFullProcessImageNameW(h, 0, buf, &n)) out = launchfollow::exeBase(QString::fromWCharArray(buf, static_cast<int>(n)));
	CloseHandle(h);
	return out;
}

QString processAumid(DWORD pid) {
	auto* h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
	if (!h) return {};
	wchar_t buf[APPLICATION_USER_MODEL_ID_MAX_LENGTH] {};
	UINT32 n = APPLICATION_USER_MODEL_ID_MAX_LENGTH;
	QString out;
	if (GetApplicationUserModelId(h, &n, buf) == ERROR_SUCCESS) out = QString::fromWCharArray(buf);
	CloseHandle(h);
	return out;
}

QString windowAumid(HWND hwnd) {
	IPropertyStore* store = nullptr;
	QString out;
	if (SUCCEEDED(SHGetPropertyStoreForWindow(hwnd, IID_PPV_ARGS(&store))) && store) {
		PROPVARIANT v;
		PropVariantInit(&v);
		if (SUCCEEDED(store->GetValue(kPkeyAumid, &v)) && v.vt == VT_LPWSTR && v.pwszVal) out = QString::fromWCharArray(v.pwszVal);
		PropVariantClear(&v);
		store->Release();
	}
	return out;
}

struct Facts {
	launchfollow::WindowFacts f;
	DWORD pid = 0;
};

QString monitorAliasForHmon(HMONITOR mon, const DesktopModel* model) {
	if (!mon || !model) return {};
	MONITORINFOEXW mi {};
	mi.cbSize = sizeof(mi);
	if (!GetMonitorInfoW(mon, &mi)) return {};
	const auto dev = QString::fromWCharArray(mi.szDevice);
	for (const auto& m: model->monitors()) {
		if (m.description.compare(dev, Qt::CaseInsensitive) == 0) return m.name;
	}
	return {};
}

QString targetMonitorForLaunch(const DesktopModel* model) {
	if (!model || model->monitors().isEmpty()) return {};
	POINT pt {};
	if (GetCursorPos(&pt)) {
		if (auto alias = monitorAliasForHmon(MonitorFromPoint(pt, MONITOR_DEFAULTTONULL), model); !alias.isEmpty()) {
			return alias;
		}
	}
	for (const auto& m: model->monitors()) {
		if (m.id == model->focusedMonitor()) return m.name;
	}
	return model->monitors().first().name;
}

bool moveWindowToMonitor(HWND h, DesktopModel* model, const QString& targetMon) {
	if (!h || !IsWindow(h) || IsIconic(h) || !model || targetMon.isEmpty()) return false;
	QString targetDesc;
	for (const auto& m: model->monitors()) {
		if (m.name == targetMon) {
			targetDesc = m.description;
			break;
		}
	}
	if (targetDesc.isEmpty()) return false;
	struct Find {
		QString dev;
		HMONITOR hmon = nullptr;
		MONITORINFOEXW mi {};
	} find {targetDesc};
	EnumDisplayMonitors(
	    nullptr, nullptr,
	    [](HMONITOR mon, HDC, LPRECT, LPARAM raw) -> BOOL {
		    auto* f = reinterpret_cast<Find*>(raw);
		    MONITORINFOEXW mi {};
		    mi.cbSize = sizeof(mi);
		    if (GetMonitorInfoW(mon, &mi) && f->dev.compare(QString::fromWCharArray(mi.szDevice), Qt::CaseInsensitive) == 0) {
			    f->hmon = mon;
			    f->mi = mi;
			    return FALSE;
		    }
		    return TRUE;
	    },
	    reinterpret_cast<LPARAM>(&find)
	);
	if (!find.hmon) return false;
	bool moved = false;
	if (MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST) != find.hmon) {
		RECT wr {};
		GetWindowRect(h, &wr);
		const auto& work = find.mi.rcWork;
		int ww = std::max(1, static_cast<int>(wr.right - wr.left));
		int wh = std::max(1, static_cast<int>(wr.bottom - wr.top));
		int mw = std::max(1, static_cast<int>(work.right - work.left));
		int mh = std::max(1, static_cast<int>(work.bottom - work.top));
		int w = std::min(ww, mw);
		int hh = std::min(wh, mh);
		int x = work.left + (mw - w) / 2;
		int y = work.top + (mh - hh) / 2;
		const bool zoomed = IsZoomed(h) != FALSE;
		if (zoomed) ShowWindowAsync(h, SW_RESTORE);
		moved = SetWindowPos(h, nullptr, x, y, w, hh, SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS) != FALSE;
		if (zoomed) ShowWindowAsync(h, SW_MAXIMIZE);
	}
	if (auto& td = desktop::tilingDispatch(); td) {
		const auto addrArg = QString("mon:%1,address:0x%2").arg(targetMon, hwndAddress(reinterpret_cast<quintptr>(h)));
		const int r = td("movewindow", addrArg);
		if (r == 1) {
			moved = true;
		} else if (r == 0) {
			// windowAdded may reach LaunchFollow before Manager; retry on the next tick once Manager manages it.
			const quintptr hwndVal = reinterpret_cast<quintptr>(h);
			QTimer::singleShot(0, model, [hwndVal, targetMon] {
				if (!IsWindow(reinterpret_cast<HWND>(hwndVal))) return;
				if (auto& dispatch = desktop::tilingDispatch(); dispatch) {
					dispatch("movewindow", QString("mon:%1,address:0x%2").arg(targetMon, hwndAddress(hwndVal)));
				}
			});
		}
	}
	return moved;
}

Facts factsFor(HWND hwnd, DesktopModel* model) {
	Facts out;
	GetWindowThreadProcessId(hwnd, &out.pid);
	out.f.exe = processExe(out.pid);
	// UWP apps hosted inside ApplicationFrameHost: also check DesktopModel's resolved appClass.
	if (out.f.exe == "applicationframehost" && model) {
		if (const auto* w = model->window(reinterpret_cast<quintptr>(hwnd)); w && !w->appClass.isEmpty()) {
			out.f.exe = w->appClass;
		}
	}
	out.f.aumid = windowAumid(hwnd);
	if (out.f.aumid.isEmpty()) out.f.aumid = processAumid(out.pid);
	out.f.workspace = model ? model->workspaceOf(reinterpret_cast<quintptr>(hwnd)) : 0;
	if (out.f.workspace == kWorkspaceQueryFailed && model) {
		if (const auto* w = model->window(reinterpret_cast<quintptr>(hwnd))) out.f.workspace = w->workspace;
		else out.f.workspace = 0;
	}
	if (model) {
		if (const auto* w = model->window(reinterpret_cast<quintptr>(hwnd)); w && !w->monitor.isEmpty()) {
			out.f.monitor = w->monitor;
		} else {
			out.f.monitor = monitorAliasForHmon(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL), model);
		}
	}
	auto down = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
	out.f.switcher = down(VK_MENU) || down(VK_LWIN) || down(VK_RWIN);
	return out;
}

} // namespace

LaunchFollow* LaunchFollow::instance() {
	if (!gFollow) {
		gFollow = new LaunchFollow(QCoreApplication::instance());
		if (QCoreApplication::instance() && gFollow->thread() != QCoreApplication::instance()->thread())
			gFollow->moveToThread(QCoreApplication::instance()->thread());
	}
	return gFollow;
}

LaunchFollow::LaunchFollow(QObject* parent): QObject(parent) {
	this->enabled = !disabledByEnv();
	this->poll.setInterval(100);
	QObject::connect(&this->poll, &QTimer::timeout, this, [this] { this->check(); });
	this->soon.setSingleShot(true);
	this->soon.setInterval(0);
	QObject::connect(&this->soon, &QTimer::timeout, this, [this] { this->check(); });
}

void LaunchFollow::setCatalog(launchfollow::Catalog catalog) {
	QMutexLocker lock(&gCatalogMutex);
	gCatalog = std::move(catalog);
}

launchfollow::AppId LaunchFollow::lookup(const QString& name) {
	launchfollow::Catalog c;
	{
		QMutexLocker lock(&gCatalogMutex);
		c = gCatalog;
	}
	return c ? c(name) : launchfollow::AppId {};
}

void LaunchFollow::noteCommand(
    const QString& program,
    const QStringList& args,
    const QString& source,
    bool plainIsLaunch,
    int explicitWorkspace,
    bool silent
) {
	auto* coreApp = QCoreApplication::instance();
	if (sideEffectsOff() || !coreApp) return;
	auto app = launchfollow::fromCommand(program, args, &LaunchFollow::lookup, plainIsLaunch);
	if (!app.valid()) return;
	auto* self = instance();
	// Capture the current workspace synchronously when called on the GUI thread so an intervening
	// desktop switch before the queued slot runs can never clobber the user's target workspace!
	int capturedWs = explicitWorkspace;
	if (capturedWs <= 0 && QThread::currentThread() == coreApp->thread() && self->model) {
		capturedWs = self->model->liveCurrentWorkspace();
		self->note(app, source, capturedWs, silent);
		return;
	}
	QMetaObject::invokeMethod(
	    self,
	    [self, app, source, capturedWs, silent] { self->note(app, source, capturedWs, silent); },
	    Qt::QueuedConnection
	);
}

void LaunchFollow::noteTrayClick(const QString& exePath) {
	auto* coreApp = QCoreApplication::instance();
	if (sideEffectsOff() || !coreApp || exePath.isEmpty()) return;
	auto exe = launchfollow::exeBase(exePath);
	if (exe.isEmpty() || exe == "explorer") return; // shell icons (volume, network) are not apps
	launchfollow::AppId app;
	app.exes = {exe};
	auto* self = instance();
	int capturedWs = (QThread::currentThread() == coreApp->thread() && self->model) ? self->model->liveCurrentWorkspace() : 0;
	QMetaObject::invokeMethod(self, [self, app, capturedWs] { self->note(app, "tray", capturedWs, false); }, Qt::QueuedConnection);
}

void LaunchFollow::cancel() {
	if (!gFollow) return;
	QMetaObject::invokeMethod(gFollow, [] {
		gFollow->pending = false;
		gFollow->poll.stop();
	}, Qt::QueuedConnection);
}

void LaunchFollow::attach(DesktopModel* m) {
	if (this->model || !m || sideEffectsOff()) return;
	this->model = m;
	QObject::connect(m, &DesktopModel::activeWindowChanged, this, [this] { this->schedule(); });
	QObject::connect(m, &DesktopModel::currentWorkspaceChanged, this, [this] { this->schedule(); });
	// Foreground-locked new windows may appear in DesktopModel without becoming GetForegroundWindow()!
	QObject::connect(m, &DesktopModel::windowAdded, this, [this](quintptr hwnd) {
		if (this->pending) this->inspectWindow(hwnd, true);
	});
}

void LaunchFollow::note(const launchfollow::AppId& app, const QString& source, int capturedWorkspace, bool silent) {
	const bool multiMon = this->model && this->model->monitors().size() > 1;
	if (!this->enabled || !this->model || (this->model->workspaces().size() < 2 && !multiMon)) return;
	const auto now = nowMs();

	// Guard against ds-shim overwriting an active launcher/exec intent's workspace 20-50ms later
	// (e.g. if a panel window close or app activation already shifted Windows' current desktop).
	if (source == "ds-shim" && this->pending && launchfollow::live(this->intent, now) && now - this->intent.at < 1500) {
		for (const auto& e: app.exes) {
			if (!this->intent.app.exes.contains(e)) this->intent.app.exes.append(e);
		}
		if (this->intent.app.aumid.isEmpty() && !app.aumid.isEmpty()) this->intent.app.aumid = app.aumid;
		if (this->intent.monitor.isEmpty() && multiMon) this->intent.monitor = targetMonitorForLaunch(this->model);
		this->prePull();
		return;
	}

	this->intent.app = app;
	this->intent.workspace = capturedWorkspace > 0 ? capturedWorkspace : this->model->liveCurrentWorkspace();
	this->intent.at = now;
	this->intent.source = source;
	this->intent.silent = silent;
	this->intent.monitor = multiMon ? targetMonitorForLaunch(this->model) : QString();
	this->pending = this->intent.workspace > 0;
	if (!this->pending) return;
	logOnce("launch-follow-" + app.exes.join(',') + app.aumid,
	        QString("launch follow: %1 launch of %2 on workspace %3 (its windows on other desktops come here)")
	            .arg(source, app.exes.isEmpty() ? app.aumid : app.exes.join('/'))
	            .arg(this->intent.workspace));
	this->prePull();
	this->poll.start();
}

void LaunchFollow::prePull() {
	struct Ctx {
		QList<launchfollow::Candidate> list;
		DesktopModel* model;
		QHash<DWORD, QPair<QString, QString>> procs;
		launchfollow::AppId app;
	} ctx {{}, this->model, {}, this->intent.app};
	EnumWindows(
	    [](HWND h, LPARAM lp) -> BOOL {
		    auto* c = reinterpret_cast<Ctx*>(lp);
		    if (GetWindow(h, GW_OWNER)) return TRUE;
		    auto ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
		    auto style = GetWindowLongPtrW(h, GWL_STYLE);
		    if (ex & WS_EX_TOOLWINDOW) return TRUE;
		    if (!(style & WS_CAPTION) && !(ex & WS_EX_APPWINDOW)) return TRUE;
		    DWORD pid = 0;
		    GetWindowThreadProcessId(h, &pid);
		    if (pid == GetCurrentProcessId()) return TRUE;
		    if (!c->procs.contains(pid)) c->procs.insert(pid, {processExe(pid), processAumid(pid)});
		    const auto& p = c->procs[pid];
		    launchfollow::Candidate cand;
		    cand.hwnd = reinterpret_cast<quintptr>(h);
		    cand.exe = p.first;
		    cand.aumid = p.second;
		    if (!launchfollow::matches(c->app, {cand.exe, cand.aumid, 0, false})) return TRUE;
		    cand.visible = IsWindowVisible(h) != FALSE;
		    cand.workspace = c->model->workspaceOf(cand.hwnd);
		    c->list << cand;
		    return TRUE;
	    },
	    reinterpret_cast<LPARAM>(&ctx));
	auto targets = launchfollow::prePullTargets(this->intent.app, ctx.list, this->intent.workspace);
	int moved = 0;
	for (auto h: targets)
		if (this->model->moveAnyWindow(h, this->intent.workspace)) moved++;
	if (!targets.isEmpty()) {
		qCInfo(logDesktop).noquote() << QString("launch follow: moved %1 of %2 hidden window(s) of %3 to workspace %4 before it shows them")
		                                    .arg(moved).arg(targets.size()).arg(this->intent.app.exes.join('/'))
		                                    .arg(this->intent.workspace);
	}
}

void LaunchFollow::schedule() {
	if (this->pending) this->soon.start();
}

bool LaunchFollow::inspectWindow(quintptr hwndRaw, bool fromWindowAdded) {
	if (!this->pending || !this->model || !hwndRaw) return false;
	const auto now = nowMs();
	if (!launchfollow::live(this->intent, now)) {
		this->pending = false;
		this->poll.stop();
		return false;
	}
	auto* h = reinterpret_cast<HWND>(hwndRaw);
	if (!IsWindow(h)) return false;
	if (!fromWindowAdded) {
		if (auto* root = GetAncestor(h, GA_ROOTOWNER)) h = root;
	}
	DWORD pid = 0;
	GetWindowThreadProcessId(h, &pid);
	if (pid == GetCurrentProcessId()) return false;

	auto facts = factsFor(h, this->model);
	if (fromWindowAdded) facts.f.switcher = false; // newly mapped window is never an Alt+Tab switch
	const auto current = this->model->liveCurrentWorkspace();
	const auto action = launchfollow::decide(this->intent, now, facts.f, current);
	if (action == launchfollow::Action::None) return false;

	const auto target = this->intent.workspace;
	const auto targetMon = this->intent.monitor;
	const bool silent = this->intent.silent;
	this->pending = false;
	this->poll.stop();

	const auto hwnd = reinterpret_cast<quintptr>(h);
	if (action == launchfollow::Action::Consume) {
		if (!silent && fromWindowAdded && current == target && GetForegroundWindow() != h) {
			this->model->focusWindow(hwnd);
		}
		return true;
	}

	const bool needWsMove = facts.f.workspace != target;
	const auto moved = needWsMove ? this->model->moveAnyWindow(hwnd, target) : true;
	const bool needMonMove = !targetMon.isEmpty() && facts.f.monitor != targetMon;
	const bool movedMon = needMonMove ? moveWindowToMonitor(h, this->model, targetMon) : false;
	if (!silent && current != target) this->model->switchWorkspace(target);
	qCInfo(logDesktop).noquote() << QString("launch follow: %1 %2 %3 on workspace %4%5; %6")
	                                    .arg(this->intent.source, fromWindowAdded ? "opened" : "activated", facts.f.exe)
	                                    .arg(facts.f.workspace)
	                                    .arg(facts.f.monitor.isEmpty() ? QString() : QString(" (%1)").arg(facts.f.monitor))
	                                    .arg(needWsMove
	                                             ? QString("%1 to workspace %2").arg(moved ? "moved" : "could not move it").arg(target)
	                                             : QString("%1 to monitor %2").arg(movedMon ? "moved" : "kept on").arg(targetMon));
	if (!silent) {
		QTimer::singleShot(120, this, [hwnd] {
			auto wh = reinterpret_cast<HWND>(hwnd);
			if (!IsWindow(wh)) return;
			if (auto* m = DesktopModel::instance(); m && m->window(hwnd)) {
				m->focusWindow(hwnd);
			} else {
				SetForegroundWindow(wh);
			}
		});
	}
	return true;
}

void LaunchFollow::check() {
	if (!this->pending || !this->model) {
		this->poll.stop();
		return;
	}
	const auto now = nowMs();
	if (!launchfollow::live(this->intent, now)) {
		this->pending = false;
		this->poll.stop();
		return;
	}
	if (auto* fg = GetForegroundWindow()) {
		if (this->inspectWindow(reinterpret_cast<quintptr>(fg), false)) return;
	}
	// Also scan DesktopModel's tracked windows in case Windows foreground lock prevented activation.
	for (auto h: this->model->windowOrder()) {
		const auto* w = this->model->window(h);
		if (!w) continue;
		if (!launchfollow::matches(this->intent.app, {w->appClass, {}, w->workspace, false, w->monitor})) continue;
		// Only pull non-matching-workspace/monitor windows if newly appeared or if user was yanked away.
		const bool wrongMon = !this->intent.monitor.isEmpty() && !w->monitor.isEmpty() && w->monitor != this->intent.monitor;
		const bool wrongWs = w->workspace != this->intent.workspace || this->model->liveCurrentWorkspace() != this->intent.workspace;
		if (!wrongWs && !wrongMon) continue;
		if (this->inspectWindow(h, true)) return;
	}
}

} // namespace qmlhost::desktop
