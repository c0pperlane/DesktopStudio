#include "systemtray.hpp"

#include <qcoreapplication.h>
#include <qcursor.h>
#include <qdatetime.h>
#include <qset.h>
#include <qfileinfo.h>
#include <qquickitem.h>
#include <qquickwindow.h>
#include <qwindow.h>

#include <thread>

#include <windows.h>

#include "modules/desktop/common.hpp"
#include "modules/desktop/launchfollow.hpp"
#include "modules/desktop/trayfeed.hpp"

namespace qmlhost::sni {

using desktop::TrayFeedBackend;

namespace {
TrayState* gState = nullptr; // NOLINT
// Apps (lowercase exe path) whose menu could be read neither as #32768 nor through UI Automation
// (Steam's VGUI, owner-drawn menus): not right-clicked again this run.
QSet<QString>& customMenuApps() {
	static QSet<QString> apps;
	return apps;
}
// A read menu is shown at once from the cache; it is read again (invisibly) when older than this.
constexpr qint64 kMenuCacheMs = 15000;

QPoint cursorPos() {
	POINT p {};
	GetCursorPos(&p);
	return {p.x, p.y};
}

// relative (logical) position inside a Quickshell window or item -> physical screen position.
QPoint screenPoint(QObject* parentWindow, qint32 x, qint32 y) {
	QWindow* window = nullptr;
	QPointF local(x, y);
	if (auto* item = qobject_cast<QQuickItem*>(parentWindow)) {
		window = item->window();
		local = item->mapToScene(local);
	} else if (auto* w = qobject_cast<QWindow*>(parentWindow)) {
		window = w;
	} else if (parentWindow) {
		if (auto* content = parentWindow->property("contentItem").value<QQuickItem*>()) window = content->window();
	}
	if (!window || !window->handle()) return cursorPos();
	auto dpr = window->devicePixelRatio();
	POINT p {static_cast<LONG>(local.x() * dpr), static_cast<LONG>(local.y() * dpr)};
	ClientToScreen(reinterpret_cast<HWND>(window->winId()), &p);
	return {p.x, p.y};
}
} // namespace

// ---- icon / menu --------------------------------------------------------------------------
QImage TrayIconImage::requestImage(const QString& /*id*/, QSize* size, const QSize& requestedSize) {
	auto img = this->image;
	if (!img.isNull() && requestedSize.isValid() && !requestedSize.isEmpty() && requestedSize != img.size())
		img = img.scaled(requestedSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
	if (size) *size = img.size();
	return img;
}

TrayMenuEntry::TrayMenuEntry(StatusNotifierItem* item, Kind kind, QString text, QObject* parent)
    : QsMenuEntry(parent)
    , kind(kind)
    , item(item)
    , mText(std::move(text)) {
	QObject::connect(this, &QsMenuEntry::triggered, this, [this] {
		if (!this->item) return;
		switch (this->kind) {
		case Kind::AppMenu: this->item->openNativeMenu(cursorPos(), true); break;
		case Kind::Open: this->item->activate(); break;
		case Kind::CloseWindow: this->item->closeWindows(); break;
		case Kind::Quit: this->item->quitApp(); break;
		case Kind::ForceQuit: this->item->forceQuit(); break;
		default: break;
		}
	});
}

QString TrayMenuEntry::icon() const {
	// The first line carries the app's own icon, as a tooltip header.
	if (this->kind == Kind::Label && this->item && this->item->menuLabelHasIcon(this)) return this->item->icon();
	return {};
}

TrayNativeEntry::TrayNativeEntry(StatusNotifierItem* item, desktop::TrayMenuNode node, QList<int> path, QStringList texts, QObject* parent)
    : QsMenuEntry(parent)
    , item(item)
    , node(std::move(node))
    , path(std::move(path))
    , texts(std::move(texts)) {
	if (this->node.submenu) fill(this->mChildren, item, this->node.children, this->path, this->texts, this);
	QObject::connect(this, &QsMenuEntry::triggered, this, [this] {
		if (this->item && this->enabled() && !this->node.submenu) this->item->activateNative(this->path, this->texts, this->node.id);
	});
}

bool TrayNativeEntry::enabled() const {
	// A submenu the app fills only when it opens (WM_INITMENUPOPUP) reads as empty: not usable here.
	return this->node.enabled && (!this->node.submenu || this->hasChildren());
}

qs::menu::QsMenuButtonType::Enum TrayNativeEntry::buttonType() const {
	using B = qs::menu::QsMenuButtonType;
	// Win32 menus only say "checked" (there is no checkable flag), except radio items.
	if (this->node.radio) return B::RadioButton;
	return this->node.checked ? B::CheckBox : B::None;
}

void TrayNativeEntry::fill(ObjectModel<qs::menu::QsMenuEntry>& model, StatusNotifierItem* item, const QList<desktop::TrayMenuNode>& nodes,
                           const QList<int>& path, const QStringList& texts, QObject* parent) {
	bool lastSeparator = true; // no leading separator
	QList<qs::menu::QsMenuEntry*> added;
	for (qsizetype i = 0; i < nodes.size(); i++) {
		const auto& n = nodes[i];
		if (n.separator) {
			if (lastSeparator) continue;
			lastSeparator = true;
		} else {
			if (n.text.isEmpty()) continue; // owner-drawn without text
			lastSeparator = false;
		}
		added << new TrayNativeEntry(item, n, QList<int>(path) << static_cast<int>(i), QStringList(texts) << n.text, parent);
	}
	while (!added.isEmpty() && added.last()->isSeparator()) delete added.takeLast();
	for (auto* e: added) model.insertObject(e);
}

TrayMenuRoot::TrayMenuRoot(StatusNotifierItem* item, QObject* parent): QsMenuEntry(parent), item(item) {
	this->rebuild({}, QString());
}

void TrayMenuRoot::clear() {
	const auto olds = this->mChildren.valueList();
	for (auto* old: olds) {
		this->mChildren.removeObject(old);
		old->deleteLater();
	}
}

void TrayMenuRoot::rebuild(const QStringList& lines, const QString& title) {
	this->lines = lines;
	this->title = title;
	if (!this->native) this->buildFallback();
}

QList<desktop::TrayFallbackEntry> TrayMenuRoot::entries(bool readOk) const {
	desktop::TrayFallbackState st;
	st.lines = this->lines;
	st.title = this->title;
	st.readOk = readOk;
	st.nativeFallbackEnv = desktop::trayNativeFallback();
	if (this->item) this->item->fallbackState(&st);
	return desktop::trayFallbackEntries(st);
}

// Tooltip lines, "Open X", "Close window", "Quit X" (or "Force quit X" once a quit was asked and
// the app still runs) and, only when the app's menu could not be read, "Show app's own menu".
void TrayMenuRoot::buildFallback() {
	auto es = this->entries(false);
	QStringList key;
	for (const auto& e: es) key << QString::number(static_cast<int>(e.kind)) + e.text;
	if (key == this->builtFrom && !this->mChildren.valueList().isEmpty()) return;
	this->builtFrom = key;
	this->clear();
	for (const auto& e: es) this->mChildren.insertObject(new TrayMenuEntry(this->item, e.kind, e.text, this));
}

// The app's own entries, plus "Force quit X" while a quit is pending.
void TrayMenuRoot::buildNative(bool force) {
	auto extras = this->entries(true);
	if (!force && extras == this->builtExtras) return;
	this->builtExtras = extras;
	this->builtFrom.clear();
	this->clear();
	TrayNativeEntry::fill(this->mChildren, this->item, this->nativeItems, {}, {}, this);
	for (const auto& e: extras) this->mChildren.insertObject(new TrayMenuEntry(this->item, e.kind, e.text, this));
}

void TrayMenuRoot::setNative(const QList<desktop::TrayMenuNode>& items) {
	if (this->native && items == this->nativeItems) {
		this->buildNative(false);
		return;
	}
	this->native = true;
	this->nativeItems = items;
	this->buildNative(true);
}

void TrayMenuRoot::clearNative() {
	if (!this->native) {
		this->buildFallback();
		return;
	}
	this->native = false;
	this->nativeItems.clear();
	this->builtExtras.clear();
	this->builtFrom.clear();
	this->buildFallback();
}

void TrayMenuRoot::refresh() {
	if (this->native) this->buildNative(false);
	else this->buildFallback();
}

// ---- item ---------------------------------------------------------------------------------
StatusNotifierItem::StatusNotifierItem(QString key, QObject* parent): QObject(parent), key(std::move(key)) {
	this->parseDelay.setSingleShot(true);
	this->parseDelay.setInterval(120); // hovering across icons does not right-click each of them
	QObject::connect(&this->parseDelay, &QTimer::timeout, this, &StatusNotifierItem::startParse);
	QObject::connect(&this->mMenu, &qs::menu::QsMenuEntry::opened, this, &StatusNotifierItem::menuOpened);
	QObject::connect(&this->mMenu, &qs::menu::QsMenuEntry::closed, this, [this] {
		this->menuShown = false;
		this->parseDelay.stop();
	});
}

QString StatusNotifierItem::icon() const { return this->hasIcon ? this->iconImage.url() : QString(); }

bool StatusNotifierItem::menuLabelHasIcon(const QObject* entry) const {
	auto entries = const_cast<TrayMenuRoot&>(this->mMenu).children()->valueList();
	return this->hasIcon && !entries.isEmpty() && entries.first() == entry;
}

void StatusNotifierItem::update(const QString& id, const QString& tip, quint32 state, const QString& exe, const QImage* icon) {
	auto split = desktop::splitTrayTooltip(tip, exe);
	auto first = split.tipTitle;
	auto rest = split.description;
	auto title = split.title;
	if (id != this->mId) {
		this->mId = id;
		emit this->idChanged();
	}
	if (title != this->mTitle) {
		this->mTitle = title;
		emit this->titleChanged();
	}
	if (first != this->mTooltipTitle) {
		this->mTooltipTitle = first;
		emit this->tooltipTitleChanged();
	}
	if (rest != this->mTooltipDescription) {
		this->mTooltipDescription = rest;
		emit this->tooltipDescriptionChanged();
	}
	auto status = (state & 1) ? Status::Passive : Status::Active; // NIS_HIDDEN
	if (status != this->mStatus) {
		this->mStatus = status;
		emit this->statusChanged();
	}
	if (exe != this->mExe) {
		this->mExe = exe;
		emit this->exeChanged();
	}
	if (icon) {
		this->iconImage.image = *icon;
		this->hasIcon = !icon->isNull();
		this->iconImage.imageChanged();
		emit this->iconChanged();
	}
	this->mMenu.rebuild(split.lines.isEmpty() ? QStringList {title} : split.lines, title);
}

void StatusNotifierItem::setFake(const QString& id, const QString& title, Category::Enum category, const QString& description) {
	this->fake = true;
	this->mId = id;
	this->mTitle = title;
	this->mTooltipTitle = title;
	this->mTooltipDescription = description;
	this->mCategory = category;
	this->mMenu.rebuild(description.isEmpty() ? QStringList {title} : QStringList {title, description}, title);
}

void StatusNotifierItem::click(int kind, QPoint at) {
	if (this->fake) return;
	if (kind == static_cast<int>(TrayFeedBackend::Click::Left)) desktop::LaunchFollow::noteTrayClick(this->mExe);
	TrayFeedBackend::instance()->deliverClick(this->key, static_cast<TrayFeedBackend::Click>(kind), at);
}

void StatusNotifierItem::activate() { this->click(static_cast<int>(TrayFeedBackend::Click::Left), cursorPos()); }
// Windows tray icons have no middle-click action; the secondary action is the context menu, which
// the shell shows itself (its popout reads the app's menu invisibly). Here it only refreshes that
// read; the app's own menu appears only with QMLHOST_TRAY_NATIVE_FALLBACK=1.
void StatusNotifierItem::secondaryActivate() {
	if (desktop::trayNativeFallback()) {
		this->openNativeMenu(cursorPos());
		return;
	}
	this->refreshMenu();
}

void StatusNotifierItem::refreshMenu() {
	this->parsedAt = 0;
	if (this->menuShown && !this->parsing && !this->customMenu) this->parseDelay.start();
}

void StatusNotifierItem::scroll(qint32 /*delta*/, bool /*horizontal*/) {
	desktop::logOnce("tray-scroll", "SystemTrayItem.scroll: Windows tray icons have no scroll action (ignored)");
}

void StatusNotifierItem::display(QObject* parentWindow, qint32 relativeX, qint32 relativeY) {
	if (!desktop::trayNativeFallback()) {
		desktop::logOnce("tray-display", "SystemTrayItem.display(): the app's own menu is not shown (its entries are in item.menu; "
		                                  "QMLHOST_TRAY_NATIVE_FALLBACK=1 shows it)");
		this->refreshMenu();
		return;
	}
	this->openNativeMenu(screenPoint(parentWindow, relativeX, relativeY));
}

namespace {
// Runs `fn(item)` on the GUI thread if the item still exists (engine callbacks run on its thread).
void onItem(const QString& key, std::function<void(StatusNotifierItem*)> fn) {
	QMetaObject::invokeMethod(
	    TrayState::instance(),
	    [key, fn = std::move(fn)] {
		    if (auto* item = TrayState::instance()->find(key)) fn(item);
	    },
	    Qt::QueuedConnection);
}
} // namespace

void StatusNotifierItem::openNativeMenu(QPoint screenPos, bool fromMenu) {
	// Shown only when the menu could not be read ("Show app's own menu") or on request.
	if (this->fake || !(desktop::trayNativeFallback() || this->customMenu)) return;
	desktop::TrayMenuTarget target;
	if (!TrayFeedBackend::instance()->menuTarget(this->key, screenPos, &target)) return;
	// Our own popup or bar may still hold the mouse; the app's TrackPopupMenu needs it.
	ReleaseCapture();
	desktop::TrayMenuJob job;
	job.mode = desktop::TrayMenuJob::Show;
	job.target = target;
	job.delayMs = fromMenu ? 80 : 0;
	auto id = this->mId;
	desktop::TrayMenuEngine::instance().submit(job, [id](desktop::TrayMenuResult r) {
		qCInfo(logDesktop).noquote() << "systemtray:" << id << "app menu:" << r.detail << QString("(%1 ms)").arg(r.elapsedMs);
	});
	this->parsedAt = 0; // the app may change its menu while it is open
}

void StatusNotifierItem::menuOpened() {
	this->menuShown = true;
	if (this->fake) return;
	if (!this->customMenu && !this->mExe.isEmpty() && customMenuApps().contains(this->mExe.toLower())) this->customMenu = true;
	this->mMenu.refresh(); // windows opened or closed, a quit pending
	if (this->customMenu || this->parsing) return;
	if (this->parsedAt && QDateTime::currentMSecsSinceEpoch() - this->parsedAt < kMenuCacheMs) return;
	this->parseDelay.start();
}

void StatusNotifierItem::startParse() {
	if (!this->menuShown || this->parsing || this->customMenu) return;
	desktop::TrayMenuTarget target;
	if (!TrayFeedBackend::instance()->menuTarget(this->key, cursorPos(), &target)) return;
	desktop::TrayMenuJob job;
	job.mode = desktop::TrayMenuJob::Parse;
	job.target = target;
	// Second try after "no menu opened": the app may open its menu only once it got the
	// foreground (Electron / Chromium icons always get it, see TrayMenuJob::grantForeground).
	job.grantForeground = this->misses > 0;
	this->parsing = true;
	auto key = this->key;
	desktop::TrayMenuEngine::instance().submit(job, [key](desktop::TrayMenuResult r) {
		onItem(key, [r = std::move(r)](StatusNotifierItem* item) { item->applyParse(r); });
	});
}

void StatusNotifierItem::applyParse(const desktop::TrayMenuResult& r) {
	this->parsing = false;
	this->parsedAt = QDateTime::currentMSecsSinceEpoch();
	auto log = [&](const QString& what) {
		qCInfo(logDesktop).noquote() << "systemtray:" << this->mId << "menu" << what << "-" << r.detail << QString("(%1 ms)").arg(r.elapsedMs);
	};
	if (r.ok) {
		if (!this->mMenu.showsNative()) log(r.viaUia ? "read (UI Automation)" : "read");
		this->misses = 0;
		this->mMenu.setNative(r.items);
		return;
	}
	// Transient (the user's own menu of the app is open, engine stopping): keep what we have.
	if (r.detail.contains("already open") || r.detail.contains("engine")) {
		this->parsedAt = 0;
		return;
	}
	// An owner-drawn #32768 menu has no text to read: definitive. A custom popup without UIA
	// items, or no menu at all, gets a second try (Chromium builds its accessibility tree late).
	bool definitive = r.nativeMenu && !r.late && !r.customWindow;
	this->misses++;
	if (definitive || this->misses >= 2) {
		this->customMenu = true;
		if (!this->mExe.isEmpty()) customMenuApps().insert(this->mExe.toLower());
		log("not readable, using Open / Close window / Quit / Show app's own menu");
		this->mMenu.clearNative();
	} else {
		log("not read yet");
	}
}

void StatusNotifierItem::activateNative(const QList<int>& path, const QStringList& texts, quint32 commandId) {
	if (this->fake) return;
	desktop::TrayMenuTarget target;
	if (!TrayFeedBackend::instance()->menuTarget(this->key, cursorPos(), &target)) return;
	ReleaseCapture();
	desktop::TrayMenuJob job;
	job.mode = desktop::TrayMenuJob::Activate;
	job.target = target;
	job.path = path;
	job.texts = texts;
	job.commandId = commandId;
	job.delayMs = 60; // the shell closes its popup first
	auto id = this->mId;
	auto what = texts.join(" > ");
	desktop::TrayMenuEngine::instance().submit(job, [id, what](desktop::TrayMenuResult r) {
		if (r.ok) qCInfo(logDesktop).noquote() << "systemtray:" << id << "ran" << what << "-" << r.detail;
		else qCWarning(logDesktop).noquote() << "systemtray:" << id << "could not run" << what << "-" << r.detail;
	});
	this->parsedAt = 0; // check marks and labels may change
}

quint32 StatusNotifierItem::appPid() const {
	if (this->fake) return 0;
	const auto* data = TrayFeedBackend::instance()->item(this->key);
	if (!data) return 0;
	DWORD pid = 0;
	GetWindowThreadProcessId(reinterpret_cast<HWND>(static_cast<qintptr>(static_cast<qint32>(data->hwnd))), &pid);
	return pid;
}

void StatusNotifierItem::fallbackState(desktop::TrayFallbackState* st) const {
	st->unreadable = this->customMenu;
	auto pid = this->appPid();
	auto info = desktop::trayAppInfo(pid);
	st->protectedApp = !pid || info.protectedApp;
	st->hasWindows = info.visibleWindows > 0;
	st->quitPending = this->quitAskedAt && QDateTime::currentMSecsSinceEpoch() - this->quitAskedAt >= 3000
	               && desktop::trayProcessAlive(this->quitPid, this->quitCreated);
}

void StatusNotifierItem::closeWindows() {
	auto pid = this->appPid();
	int n = desktop::trayCloseWindows(pid);
	qCInfo(logDesktop).noquote() << "systemtray:" << this->mId << "close window:" << n << "window(s) asked to close";
}

// Asks the app to exit (off the GUI thread: hidden windows get a synchronous close request); 3 s
// later, if it still runs, its menu offers "Force quit".
void StatusNotifierItem::quitApp() {
	auto pid = this->appPid();
	auto info = desktop::trayAppInfo(pid);
	if (!pid || !info.running || info.protectedApp) return;
	this->quitPid = pid;
	this->quitCreated = info.created;
	this->quitAskedAt = QDateTime::currentMSecsSinceEpoch();
	auto id = this->mId;
	std::thread([pid, id] {
		auto detail = desktop::trayQuitApp(pid);
		qCInfo(logDesktop).noquote() << "systemtray:" << id << "quit requested -" << detail;
	}).detach();
	QTimer::singleShot(3100, this, [this] { this->mMenu.refresh(); });
}

void StatusNotifierItem::forceQuit() {
	if (!this->quitAskedAt || !desktop::trayProcessAlive(this->quitPid, this->quitCreated)) {
		this->quitAskedAt = 0;
		this->mMenu.refresh();
		return;
	}
	auto pid = this->quitPid;
	auto created = this->quitCreated;
	this->quitAskedAt = 0;
	auto id = this->mId;
	std::thread([pid, created, id] {
		auto detail = desktop::trayForceQuit(pid, created);
		qCWarning(logDesktop).noquote() << "systemtray:" << id << "force quit -" << detail;
	}).detach();
}

// ---- state --------------------------------------------------------------------------------
TrayState* TrayState::instance() {
	if (!gState) gState = new TrayState(QCoreApplication::instance());
	return gState;
}

TrayState::TrayState(QObject* parent): QObject(parent) {
	if (desktop::fakeData()) {
		auto* a = new StatusNotifierItem("sample-app", this);
		a->setFake("sample-app", "Sample App", Category::ApplicationStatus, QString());
		auto* b = new StatusNotifierItem("sample-updates", this);
		b->setFake("sample-updates", "Updates", Category::SystemServices, "System is up to date");
		this->items.insertObject(a);
		this->items.insertObject(b);
		return;
	}
	auto* feed = TrayFeedBackend::instance();
	QObject::connect(feed, &TrayFeedBackend::itemAdded, this, &TrayState::sync);
	QObject::connect(feed, &TrayFeedBackend::itemChanged, this, &TrayState::sync);
	QObject::connect(feed, &TrayFeedBackend::itemRemoved, this, &TrayState::remove);
	QObject::connect(feed, &TrayFeedBackend::statusChanged, this, &TrayState::statusChanged);
	for (const auto& i: feed->items()) this->sync(i.key);
}

bool TrayState::available() const { return desktop::fakeData() || TrayFeedBackend::instance()->available(); }

QString TrayState::status() const {
	return desktop::fakeData() ? QString("fake data") : TrayFeedBackend::instance()->status();
}

StatusNotifierItem* TrayState::find(const QString& key) const {
	for (auto* i: this->items.valueList())
		if (i->key == key) return i;
	return nullptr;
}

QString TrayState::uniqueId(const QString& base, const StatusNotifierItem* self) const {
	auto id = base.isEmpty() ? QString("tray-icon") : base;
	auto candidate = id;
	for (int n = 2;; n++) {
		bool taken = false;
		for (auto* i: this->items.valueList())
			if (i != self && i->id() == candidate) taken = true;
		if (!taken) return candidate;
		candidate = QString("%1-%2").arg(id).arg(n);
	}
}

void TrayState::sync(const QString& key) {
	const auto* data = TrayFeedBackend::instance()->item(key);
	if (!data) return;
	auto* item = this->find(key);
	bool fresh = item == nullptr;
	if (fresh) item = new StatusNotifierItem(key, this);
	auto base = desktop::trayItemBaseId(data->exePath, data->guid, data->hasGuid, [](const QString& f) { return QFileInfo::exists(f); });
	auto id = fresh || item->id().isEmpty() ? this->uniqueId(base, item) : item->id();
	item->update(id, data->tip, data->state, data->exePath, &data->icon);
	if (fresh) {
		this->items.insertObject(item);
		emit item->ready();
	}
}

void TrayState::remove(const QString& key) {
	auto* item = this->find(key);
	if (!item) return;
	this->items.removeObject(item);
	item->deleteLater();
}

// ---- singleton ----------------------------------------------------------------------------
SystemTray::SystemTray(QObject* parent): QObject(parent) {
	QObject::connect(TrayState::instance(), &TrayState::statusChanged, this, &SystemTray::statusChanged);
}

} // namespace qmlhost::sni
