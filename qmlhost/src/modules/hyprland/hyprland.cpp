#include "hyprland.hpp"

#include <algorithm>
#include <utility>

#include <qcoreapplication.h>
#include <qtimer.h>
#include <qwindow.h>

#include <windows.h>

#include "window/proxywindow.hpp"
#include "window/windowinterface.hpp"
#include "modules/desktop/common.hpp"
#include "modules/desktop/desktopmodel.hpp"

namespace qmlhost::hyprland {

using desktop::DesktopModel;

namespace {
HyprState* gState = nullptr; // NOLINT

QString addr0x(quintptr h) { return "0x" + desktop::hwndAddress(h); }

QVariantList reservedForMonitor(const desktop::MonitorInfo* info, bool isFake) {
	if (isFake || !info) return QVariantList {0, 0, 0, 0};
	struct Find {
		QString dev;
		MONITORINFOEXW mi {};
		bool found = false;
	} find {info->description};
	EnumDisplayMonitors(
	    nullptr, nullptr,
	    [](HMONITOR mon, HDC, LPRECT, LPARAM raw) -> BOOL {
		    auto* f = reinterpret_cast<Find*>(raw);
		    MONITORINFOEXW mi {};
		    mi.cbSize = sizeof(mi);
		    if (GetMonitorInfoW(mon, &mi) && f->dev.compare(QString::fromWCharArray(mi.szDevice), Qt::CaseInsensitive) == 0) {
			    f->mi = mi;
			    f->found = true;
			    return FALSE;
		    }
		    return TRUE;
	    },
	    reinterpret_cast<LPARAM>(&find)
	);
	if (!find.found) {
		const QRect phys = info->physicalGeometry.isValid() ? info->physicalGeometry : info->geometry;
		POINT pt {phys.center().x(), phys.center().y()};
		if (HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONULL)) {
			find.mi.cbSize = sizeof(find.mi);
			find.found = GetMonitorInfoW(mon, &find.mi) != FALSE;
		}
	}
	if (!find.found) return QVariantList {0, 0, 0, 0};
	const auto& mr = find.mi.rcMonitor;
	const auto& wr = find.mi.rcWork;
	return QVariantList {
	    static_cast<int>(std::max(0L, wr.left - mr.left)),
	    static_cast<int>(std::max(0L, wr.top - mr.top)),
	    static_cast<int>(std::max(0L, mr.right - wr.right)),
	    static_cast<int>(std::max(0L, mr.bottom - wr.bottom)),
	};
}
} // namespace

// ---- HyprlandIpcEvent ---------------------------------------------------------------------
QVector<QString> HyprlandIpcEvent::parse(qint32 argumentCount) const {
	QVector<QString> out;
	if (argumentCount <= 0) return out;
	auto rest = this->mData;
	for (qint32 i = 0; i < argumentCount - 1; i++) {
		auto comma = rest.indexOf(',');
		if (comma < 0) break;
		out.append(rest.left(comma));
		rest = rest.mid(comma + 1);
	}
	out.append(rest);
	return out;
}

// ---- objects ------------------------------------------------------------------------------
void HyprlandMonitor::setActiveWorkspace(HyprlandWorkspace* ws) {
	if (this->mActiveWorkspace == ws) return;
	this->mActiveWorkspace = ws;
	emit this->activeWorkspaceChanged();
}

void HyprlandWorkspace::setMonitor(HyprlandMonitor* monitor) {
	if (this->mMonitor == monitor) return;
	this->mMonitor = monitor;
	emit this->monitorChanged();
}

void HyprlandWorkspace::activate() { dispatchRequest(QString("workspace %1").arg(this->m_id)); }

QObject* HyprlandToplevel::wayland() const {
	auto& lookup = desktop::waylandToplevelLookup();
	return lookup && this->hwnd ? lookup(this->hwnd) : nullptr;
}

void HyprlandToplevel::setWorkspace(HyprlandWorkspace* ws) {
	if (this->mWorkspace == ws) return;
	this->mWorkspace = ws;
	emit this->workspaceChanged();
}

void HyprlandToplevel::setMonitor(HyprlandMonitor* monitor) {
	if (this->mMonitor == monitor) return;
	this->mMonitor = monitor;
	emit this->monitorChanged();
}

HyprlandToplevel* HyprlandToplevel::qmlAttachedProperties(QObject* object) {
	// Attached to a Quickshell.Wayland Toplevel: resolve to the shared Hyprland toplevel.
	auto hwnd = object ? static_cast<quintptr>(object->property("_dsHwnd").toULongLong()) : 0;
	if (hwnd) {
		if (auto* t = HyprState::instance()->toplevel(hwnd)) return t;
	}
	return new HyprlandToplevel(object);
}

void HyprlandWindow::setOpacity(qreal v) {
	if (qFuzzyCompare(this->mOpacity, v)) return;
	this->mOpacity = v;
	if (auto* qw = qobject_cast<QWindow*>(this->mWindow.data())) {
		qw->setOpacity(v);
	} else if (auto* pw = ProxyWindowBase::forObject(this->mWindow.data())) {
		if (auto* bw = pw->backingWindow()) bw->setOpacity(v);
	}
	emit this->opacityChanged();
}

void HyprlandWindow::setOpaque(bool v) {
	if (this->mOpaque == v) return;
	this->mOpaque = v;
	emit this->opaqueChanged();
}

void HyprlandWindow::setVisible(bool v) {
	if (this->mVisible == v) return;
	this->mVisible = v;
	emit this->visibleChanged();
}

void HyprlandWindow::setMask(QObject* mask) {
	if (this->mMask == mask) return;
	this->mMask = mask;
	emit this->maskChanged();
}

HyprlandWindow* HyprlandWindow::qmlAttachedProperties(QObject* object) {
	return new HyprlandWindow(object);
}

// ---- HyprState ----------------------------------------------------------------------------
HyprState* HyprState::instance() {
	if (!gState) gState = new HyprState(QCoreApplication::instance());
	return gState;
}

HyprState::HyprState(QObject* parent): QObject(parent) {
	auto* model = DesktopModel::instance();
	desktop::hyprlandToplevelLookup() = [](quintptr h) -> QObject* { return gState ? gState->toplevel(h) : nullptr; };

	QObject::connect(model, &DesktopModel::monitorsChanged, this, [this] {
		this->syncMonitors();
		this->syncFocus();
	});
	QObject::connect(model, &DesktopModel::focusedMonitorChanged, this, &HyprState::syncFocus);
	QObject::connect(model, &DesktopModel::workspacesChanged, this, [this] {
		this->syncWorkspaces();
		this->syncToplevels();
		this->syncFocus();
	});
	QObject::connect(model, &DesktopModel::currentWorkspaceChanged, this, &HyprState::syncFocus);
	QObject::connect(model, &DesktopModel::windowAdded, this, &HyprState::syncToplevels);
	QObject::connect(model, &DesktopModel::windowRemoved, this, &HyprState::syncToplevels);
	QObject::connect(model, &DesktopModel::windowChanged, this, [this](quintptr h) {
		this->syncToplevel(h);
		this->updateWorkspaceToplevels();
		this->syncFocus();
	});
	QObject::connect(model, &DesktopModel::activeWindowChanged, this, &HyprState::syncFocus);
	QObject::connect(model, &DesktopModel::rawEvent, this, [this](const QString& name, const QString& data) {
		this->pendingEvents.append({name, data});
		if (!this->flushQueued) {
			this->flushQueued = true;
			// After the state signals of the same change have been applied (upstream order).
			QTimer::singleShot(0, this, &HyprState::flushEvents);
		}
	});
	this->syncAll();
}

void HyprState::flushEvents() {
	this->flushQueued = false;
	auto events = std::exchange(this->pendingEvents, {});
	for (const auto& [name, data]: events) emit this->rawEvent(name, data);
}

void HyprState::syncAll() {
	this->syncMonitors();
	this->syncWorkspaces();
	this->syncToplevels();
	this->syncFocus();
}

HyprlandToplevel* HyprState::toplevel(quintptr hwnd) const {
	for (auto* t: this->toplevels.valueList())
		if (t->hwnd == hwnd) return t;
	return nullptr;
}

HyprlandWorkspace* HyprState::workspace(int id) const {
	for (auto* w: this->workspaces.valueList())
		if (w->id() == id) return w;
	return nullptr;
}

void HyprState::syncMonitors() {
	const auto& list = DesktopModel::instance()->monitors();
	QList<HyprlandMonitor*> next;
	next.reserve(list.size());
	for (const auto& info: list) {
		HyprlandMonitor* m = nullptr;
		for (auto* existing: this->monitors.valueList()) {
			if (existing->name() == info.name) {
				m = existing;
				break;
			}
		}
		if (!m) {
			m = new HyprlandMonitor(this);
			m->setName(info.name);
		}
		const QRect phys = info.physicalGeometry.isValid() ? info.physicalGeometry : info.geometry;
		m->setId(info.id);
		m->setDescription(info.description);
		m->setX(phys.x());
		m->setY(phys.y());
		m->setWidth(phys.width());
		m->setHeight(phys.height());
		m->setScale(info.scale);
		next.append(m);
	}
	auto old = this->monitors.valueList();
	this->monitors.diffUpdate(next);
	for (auto* m: old) {
		if (next.contains(m)) continue;
		for (auto* t: this->toplevels.valueList()) {
			if (t->monitor() == m) t->setMonitor(nullptr);
		}
		for (auto* w: this->workspaces.valueList()) {
			if (w->monitor() == m) w->setMonitor(nullptr);
		}
		if (this->mFocusedMonitor == m) this->mFocusedMonitor = nullptr;
		m->deleteLater();
	}
	this->syncToplevels();
}

void HyprState::syncWorkspaces() {
	auto* model = DesktopModel::instance();
	const auto& list = model->workspaces();
	QList<HyprlandWorkspace*> next;
	for (const auto& info: list) {
		auto* w = this->workspace(info.id);
		if (!w) {
			w = new HyprlandWorkspace(this);
			w->setId(info.id);
		}
		w->setName(info.name);
		// Hyprland 0.58+ identifies normal workspaces by their numeric address string ("1", "2", …).
		// caelestia @872554e compares monitor.activeWorkspace.address with the bar's ws addresses.
		w->setAddress(QString::number(info.id));
		next.append(w);
	}
	auto old = this->workspaces.valueList();
	this->workspaces.diffUpdate(next);
	for (auto* w: old)
		if (!next.contains(w)) w->deleteLater();
}

void HyprState::syncToplevel(quintptr hwnd) {
	auto* model = DesktopModel::instance();
	const auto* info = model->window(hwnd);
	auto* t = this->toplevel(hwnd);
	if (!info || !t) return;
	t->setAddress(desktop::hwndAddress(hwnd));
	t->setTitle(info->title);
	t->setUrgent(info->urgent);
	auto wsId = info->workspace > 0 ? info->workspace : model->currentWorkspace();
	auto* ws = this->workspace(wsId);
	t->setWorkspace(ws);
	HyprlandMonitor* mon = nullptr;
	for (auto* m: this->monitors.valueList()) {
		if (!info->monitor.isEmpty() && m->name() == info->monitor) {
			mon = m;
			break;
		}
		if (m->id() == info->monitorId) mon = m;
	}
	t->setMonitor(mon);
	auto wsName = ws ? ws->name() : QString::number(wsId);
	auto wsAddress = ws ? ws->address() : QString::number(wsId);
	// Tiling (src/wm) knows the real floating / pseudo / fullscreen state; without it every
	// window floats (maximized and full-screen ones count as fullscreen 1 / 2).
	bool floating = !info->maximized && !info->fullscreen;
	bool pseudo = false;
	int fullscreen = info->fullscreen ? 2 : (info->maximized ? 1 : 0);
	desktop::TilingWindowState tiling;
	if (auto& lookup = desktop::tilingState(); lookup && lookup(hwnd, tiling)) {
		floating = tiling.floating;
		pseudo = tiling.pseudo;
		fullscreen = std::max(fullscreen, tiling.fullscreen);
	}
	t->setLastIpcObject(QVariantMap {
	    {"address", addr0x(hwnd)},
	    {"mapped", true},
	    {"hidden", info->minimized},
	    {"at", QVariantList {info->rect.x(), info->rect.y()}},
	    {"size", QVariantList {info->rect.width(), info->rect.height()}},
	    {"workspace", QVariantMap {{"id", wsId}, {"name", wsName}, {"address", wsAddress}}},
	    {"floating", floating},
	    {"pseudo", pseudo},
	    {"monitor", info->monitorId},
	    {"class", info->appClass},
	    {"title", info->title},
	    {"initialClass", info->appClass},
	    {"initialTitle", info->title},
	    {"pid", info->pid},
	    {"xwayland", false},
	    {"pinned", info->workspace == -1},
	    {"fullscreen", fullscreen},
	    {"fullscreenClient", fullscreen},
	    {"grouped", QVariantList {}},
	    {"tags", QVariantList {}},
	    {"swallowing", "0x0"},
	    {"focusHistoryID", static_cast<int>(model->windowOrder().indexOf(hwnd))},
	    {"inhibitingIdle", false},
	    {"xdgTag", ""},
	    {"xdgDescription", ""},
	    // Windows extras
	    {"windowClass", info->winClass},
	    {"exe", info->exePath},
	    {"minimized", info->minimized},
	    {"maximized", info->maximized},
	});
}

void HyprState::syncToplevels() {
	auto* model = DesktopModel::instance();
	QList<HyprlandToplevel*> next;
	for (auto h: model->windowOrder()) {
		auto* t = this->toplevel(h);
		if (!t) {
			t = new HyprlandToplevel(this);
			t->hwnd = h;
		}
		next.append(t);
	}
	auto old = this->toplevels.valueList();
	this->toplevels.diffUpdate(next);
	for (auto* t: next) this->syncToplevel(t->hwnd);
	this->updateWorkspaceToplevels();
	for (auto* t: old) {
		if (next.contains(t)) continue;
		for (auto* w: this->workspaces.valueList()) w->toplevelModel().removeObject(t);
		if (this->mActiveToplevel == t) {
			this->mActiveToplevel = nullptr;
			emit this->activeToplevelChanged();
		}
		t->deleteLater();
	}
}

void HyprState::updateWorkspaceToplevels() {
	for (auto* w: this->workspaces.valueList()) {
		QList<HyprlandToplevel*> mine;
		for (auto* t: this->toplevels.valueList())
			if (t->workspace() == w) mine.append(t);
		w->toplevelModel().diffUpdate(mine);
	}
	// Windows added / removed / moved between monitors: the per-monitor views follow.
	auto* current = this->workspace(DesktopModel::instance()->currentWorkspace());
	for (auto* m: this->monitors.valueList()) syncMonitorView(m, current);
}

void HyprState::syncMonitorView(HyprlandMonitor* monitor, HyprlandWorkspace* ws) {
	if (!monitor) return;
	if (!ws) {
		monitor->setActiveWorkspace(nullptr);
		return;
	}
	auto* view = monitor->findChild<HyprlandWorkspace*>(QStringLiteral("_dsMonitorView"), Qt::FindDirectChildrenOnly);
	if (!view) {
		view = new HyprlandWorkspace(monitor);
		view->setObjectName(QStringLiteral("_dsMonitorView"));
	}
	view->setId(ws->id());
	view->setName(ws->name());
	view->setAddress(ws->address());
	view->setActive(ws->active());
	view->setFocused(ws->focused() && monitor->focused());
	view->setUrgent(ws->urgent());
	view->setMonitor(monitor);
	QList<HyprlandToplevel*> mine;
	bool fullscreen = false;
	HyprlandToplevel* lastWindow = nullptr;
	for (auto* t: ws->toplevelModel().valueList()) {
		if (t->monitor() != monitor) continue;
		mine.append(t);
		if (t->lastIpcObject().value("fullscreen").toInt() > 1) fullscreen = true;
		if (t->activated() || !lastWindow) lastWindow = t;
	}
	view->toplevelModel().diffUpdate(mine);
	view->setHasFullscreen(fullscreen);
	auto ipc = ws->lastIpcObject();
	ipc.insert("monitor", monitor->name());
	ipc.insert("monitorID", monitor->id());
	ipc.insert("windows", static_cast<int>(mine.size()));
	ipc.insert("hasfullscreen", fullscreen);
	ipc.insert("lastwindow", lastWindow ? addr0x(lastWindow->hwnd) : QString("0x0"));
	ipc.insert("lastwindowtitle", lastWindow ? lastWindow->title() : QString());
	view->setLastIpcObject(ipc);
	monitor->setActiveWorkspace(view);
}

void HyprState::syncFocus() {
	auto* model = DesktopModel::instance();
	HyprlandMonitor* focusedMon = nullptr;
	for (auto* m: this->monitors.valueList())
		if (m->id() == model->focusedMonitor()) focusedMon = m;
	if (!focusedMon && !this->monitors.valueList().isEmpty()) focusedMon = this->monitors.valueList().first();
	auto* focusedWs = this->workspace(model->currentWorkspace());
	auto* active = this->toplevel(model->activeWindow());

	for (auto* m: this->monitors.valueList()) {
		m->setFocused(m == focusedMon);
		const desktop::MonitorInfo* monInfo = nullptr;
		for (const auto& info: model->monitors()) {
			if (info.name == m->name() || info.id == m->id()) {
				monInfo = &info;
				break;
			}
		}
		const QRect phys = monInfo && monInfo->physicalGeometry.isValid() ? monInfo->physicalGeometry
		                 : (monInfo ? monInfo->geometry : QRect(m->x(), m->y(), m->width(), m->height()));
		QVariantMap ws {
		    {"id", focusedWs ? focusedWs->id() : 0},
		    {"name", focusedWs ? focusedWs->name() : QString()},
		    {"address", focusedWs ? focusedWs->address() : QString()},
		};
		m->setLastIpcObject(QVariantMap {
		    {"id", m->id()},
		    {"name", m->name()},
		    {"description", m->description()},
		    {"make", ""},
		    {"model", m->description()},
		    {"serial", ""},
		    {"width", phys.width()},
		    {"height", phys.height()},
		    {"refreshRate", monInfo ? monInfo->refreshRate : 60.0},
		    {"x", phys.x()},
		    {"y", phys.y()},
		    {"activeWorkspace", ws},
		    {"specialWorkspace", QVariantMap {{"id", 0}, {"name", ""}, {"address", ""}, {"type", ""}}},
		    {"reserved", reservedForMonitor(monInfo, model->isFake())},
		    {"scale", m->scale()},
		    {"transform", 0},
		    {"focused", m == focusedMon},
		    {"dpmsStatus", true},
		    {"vrr", false},
		    {"disabled", false},
		});
	}
	for (auto* w: this->workspaces.valueList()) {
		bool isCurrent = w == focusedWs;
		w->setActive(isCurrent);
		w->setFocused(isCurrent);
		w->setMonitor(focusedMon);
		bool fullscreen = false;
		HyprlandToplevel* lastWindow = nullptr;
		for (auto* t: w->toplevelModel().valueList()) {
			const auto* info = model->window(t->hwnd);
			if (info && info->fullscreen) fullscreen = true;
			if (t == active || !lastWindow) lastWindow = t;
		}
		w->setHasFullscreen(fullscreen);
		if (isCurrent) w->setUrgent(false);
		w->setLastIpcObject(QVariantMap {
		    {"id", w->id()},
		    {"name", w->name()},
		    {"address", w->address()},
		    {"type", "workspace"},
		    {"monitor", focusedMon ? focusedMon->name() : QString()},
		    {"monitorID", focusedMon ? focusedMon->id() : 0},
		    {"windows", static_cast<int>(w->toplevelModel().valueList().size())},
		    {"hasfullscreen", fullscreen},
		    {"lastwindow", lastWindow ? addr0x(lastWindow->hwnd) : QString("0x0")},
		    {"lastwindowtitle", lastWindow ? lastWindow->title() : QString()},
		    {"ispersistent", true},
		});
	}
	for (auto* t: this->toplevels.valueList()) t->setActivated(t == active);
	for (auto* m: this->monitors.valueList()) syncMonitorView(m, focusedWs);

	if (this->mFocusedMonitor != focusedMon) {
		this->mFocusedMonitor = focusedMon;
		emit this->focusedMonitorChanged();
	}
	if (this->mFocusedWorkspace != focusedWs) {
		this->mFocusedWorkspace = focusedWs;
		emit this->focusedWorkspaceChanged();
	}
	if (this->mActiveToplevel != active) {
		this->mActiveToplevel = active;
		emit this->activeToplevelChanged();
	}
}

// ---- Hyprland singleton -------------------------------------------------------------------
HyprlandIpcQml::HyprlandIpcQml(QObject* parent): QObject(parent) {
	auto* state = HyprState::instance();
	QObject::connect(state, &HyprState::focusedMonitorChanged, this, &HyprlandIpcQml::focusedMonitorChanged);
	QObject::connect(state, &HyprState::focusedWorkspaceChanged, this, &HyprlandIpcQml::focusedWorkspaceChanged);
	QObject::connect(state, &HyprState::activeToplevelChanged, this, &HyprlandIpcQml::activeToplevelChanged);
	QObject::connect(state, &HyprState::rawEvent, this, [this](const QString& name, const QString& data) {
		auto* event = new HyprlandIpcEvent(name, data, this);
		emit this->rawEvent(event);
		delete event;
	});
	desktop::logOnce(
	    "hyprland-backend", "Quickshell.Hyprland: " + DesktopModel::instance()->backendStatus()
	);
}

QString HyprlandIpcQml::backend() const { return DesktopModel::instance()->backendKind(); }
QString HyprlandIpcQml::backendStatus() const { return DesktopModel::instance()->backendStatus(); }

void HyprlandIpcQml::dispatch(const QString& request) { dispatchRequest(request); }

HyprlandMonitor* HyprlandIpcQml::monitorFor(QObject* screen) {
	auto* state = HyprState::instance();
	if (screen) {
		auto name = screen->property("name").toString();
		for (auto* m: state->monitors.valueList())
			if (m->name() == name) return m;
	}
	if (state->focusedMonitor()) return state->focusedMonitor();
	return state->monitors.valueList().isEmpty() ? nullptr : state->monitors.valueList().first();
}

void HyprlandIpcQml::refreshMonitors() {
	DesktopModel::instance()->refreshMonitors();
	HyprState::instance()->syncAll();
}

void HyprlandIpcQml::refreshWorkspaces() {
	DesktopModel::instance()->refreshWorkspaces();
	HyprState::instance()->syncAll();
}

void HyprlandIpcQml::refreshToplevels() {
	DesktopModel::instance()->refreshWindows();
	HyprState::instance()->syncAll();
}

} // namespace qmlhost::hyprland
