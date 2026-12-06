#pragma once
// Quickshell.Services.SystemTray on Windows, fed by Desktop Studio's Explorer tray hook
// (desktop/trayfeed.hpp). Each notification-area icon becomes a SystemTrayItem:
//   id                  lowercase exe base name (or the icon GUID), unique per item
//   title / tooltip*    first tooltip line / remaining lines
//   icon                image://qsimage/... serving the icon's HICON (copied when it arrived)
//   status              Passive when the icon is hidden (NIS_HIDDEN), else Active
//   activate()          left click; secondaryActivate() and display() (right click: caelestia
//                       binds the right button to secondaryActivate) refresh the menu read below.
//                       The app's own menu is never shown visibly unless
//                       QMLHOST_TRAY_NATIVE_FALLBACK=1; scroll() logged once
//   menu                a QsMenuHandle with the app's REAL menu: when a QsMenuOpener opens it
//                       (caelestia's hover popout), the menu is read invisibly
//                       (desktop/traymenu.hpp: #32768 menus through MN_GETHMENU, custom-drawn
//                       Chromium/Electron/WinForms/WPF/Qt menus through UI Automation; cached 15 s)
//                       and its entries replace the placeholder (text, enabled, check/radio state,
//                       separators, submenus); triggering one runs it inside the invisible menu.
//                       Until then, and for apps whose menu cannot be read (Steam's VGUI), the menu
//                       is built from the tooltip: its lines (disabled entries), a separator and
//                       "Open <title>" (left click); "App menu" (visible) only with the env var.
// Extras (not upstream): SystemTray.available / SystemTray.status (feed state) and
// SystemTrayItem.exe (process image path).

#include <qimage.h>
#include <qobject.h>
#include <qpointer.h>
#include <qqmlintegration.h>
#include <qstring.h>
#include <qtimer.h>

#include "core/imageprovider.hpp"
#include "core/model.hpp"
#include "core/qsmenu.hpp"
#include "modules/desktop/traymenu.hpp"
#include "modules/desktop/trayquit.hpp"

namespace qmlhost::sni {

namespace Status { // NOLINT
Q_NAMESPACE;
QML_ELEMENT;
enum Enum : quint8 { Passive = 0, Active = 1, NeedsAttention = 2 };
Q_ENUM_NS(Enum);
} // namespace Status

namespace Category { // NOLINT
Q_NAMESPACE;
QML_ELEMENT;
enum Enum : quint8 { Hardware = 0, SystemServices = 1, ApplicationStatus = 2, Communications = 3 };
Q_ENUM_NS(Enum);
} // namespace Category

class StatusNotifierItem;

class TrayIconImage: public QsIndexedImageHandle {
public:
	TrayIconImage(): QsIndexedImageHandle(QQmlImageProviderBase::Image) {}
	QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override;
	QImage image;
};

// One entry of an item's menu: a tooltip line, a separator, or an action on the app's icon.
class TrayMenuEntry: public qs::menu::QsMenuEntry {
	Q_OBJECT;

public:
	using Kind = desktop::TrayFallbackKind;
	TrayMenuEntry(StatusNotifierItem* item, Kind kind, QString text, QObject* parent);
	[[nodiscard]] QString text() const override { return this->mText; }
	[[nodiscard]] bool enabled() const override { return this->kind != Kind::Label && this->kind != Kind::Separator; }
	[[nodiscard]] bool isSeparator() const override { return this->kind == Kind::Separator; }
	[[nodiscard]] QString icon() const override;

	Kind kind;

private:
	QPointer<StatusNotifierItem> item;
	QString mText;
};

// One entry of the app's native menu (read by desktop/traymenu.hpp).
class TrayNativeEntry: public qs::menu::QsMenuEntry {
	Q_OBJECT;

public:
	TrayNativeEntry(StatusNotifierItem* item, desktop::TrayMenuNode node, QList<int> path, QStringList texts, QObject* parent);
	[[nodiscard]] QString text() const override { return this->node.text; }
	[[nodiscard]] bool enabled() const override;
	[[nodiscard]] bool isSeparator() const override { return this->node.separator; }
	[[nodiscard]] qs::menu::QsMenuButtonType::Enum buttonType() const override;
	[[nodiscard]] Qt::CheckState checkState() const override { return this->node.checked ? Qt::Checked : Qt::Unchecked; }
	[[nodiscard]] bool hasChildren() const override { return !this->mChildren.valueList().isEmpty(); }
	[[nodiscard]] ObjectModel<qs::menu::QsMenuEntry>* children() override { return &this->mChildren; }

	// Adds entries for `nodes` (text-less owner-drawn items dropped, separators collapsed).
	static void fill(ObjectModel<qs::menu::QsMenuEntry>& model, StatusNotifierItem* item, const QList<desktop::TrayMenuNode>& nodes,
	                 const QList<int>& path, const QStringList& texts, QObject* parent);

private:
	QPointer<StatusNotifierItem> item;
	desktop::TrayMenuNode node;
	QList<int> path;
	QStringList texts;
	ObjectModel<qs::menu::QsMenuEntry> mChildren {this};
};

class TrayMenuRoot: public qs::menu::QsMenuEntry {
	Q_OBJECT;

public:
	TrayMenuRoot(StatusNotifierItem* item, QObject* parent);
	[[nodiscard]] bool hasChildren() const override { return true; }
	[[nodiscard]] ObjectModel<qs::menu::QsMenuEntry>* children() override { return &this->mChildren; }
	// Rebuilds the placeholder entries from the tooltip (no-op when unchanged or while the
	// native menu is shown).
	void rebuild(const QStringList& lines, const QString& title);
	// Shows the app's native entries (no-op when unchanged); clearNative() goes back to the tooltip.
	void setNative(const QList<desktop::TrayMenuNode>& items);
	void clearNative();
	// Rebuilds the shell's own entries from the app's current state (windows, pending quit).
	void refresh();
	[[nodiscard]] bool showsNative() const { return this->native; }

private:
	void clear();
	void buildFallback();
	void buildNative(bool force);
	QList<desktop::TrayFallbackEntry> entries(bool readOk) const;
	QList<desktop::TrayFallbackEntry> builtExtras;
	QPointer<StatusNotifierItem> item;
	QStringList builtFrom;
	QStringList lines;
	QString title;
	bool native = false;
	QList<desktop::TrayMenuNode> nativeItems;
	ObjectModel<qs::menu::QsMenuEntry> mChildren {this};
};

class StatusNotifierItem: public QObject {
	Q_OBJECT;
	QML_NAMED_ELEMENT(SystemTrayItem);
	QML_UNCREATABLE("SystemTrayItems can only be acquired from SystemTray");
	Q_PROPERTY(QString id READ id NOTIFY idChanged);
	Q_PROPERTY(QString title READ title NOTIFY titleChanged);
	Q_PROPERTY(qmlhost::sni::Status::Enum status READ status NOTIFY statusChanged);
	Q_PROPERTY(qmlhost::sni::Category::Enum category READ category NOTIFY categoryChanged);
	Q_PROPERTY(QString icon READ icon NOTIFY iconChanged);
	Q_PROPERTY(QString tooltipTitle READ tooltipTitle NOTIFY tooltipTitleChanged);
	Q_PROPERTY(QString tooltipDescription READ tooltipDescription NOTIFY tooltipDescriptionChanged);
	Q_PROPERTY(bool hasMenu READ hasMenu NOTIFY hasMenuChanged);
	Q_PROPERTY(qs::menu::QsMenuHandle* menu READ menu NOTIFY hasMenuChanged);
	Q_PROPERTY(bool onlyMenu READ onlyMenu NOTIFY onlyMenuChanged);
	Q_PROPERTY(QString exe READ exe NOTIFY exeChanged);

public:
	explicit StatusNotifierItem(QString key, QObject* parent = nullptr);

	[[nodiscard]] QString id() const { return this->mId; }
	[[nodiscard]] QString title() const { return this->mTitle; }
	[[nodiscard]] Status::Enum status() const { return this->mStatus; }
	[[nodiscard]] Category::Enum category() const { return this->mCategory; }
	[[nodiscard]] QString icon() const;
	[[nodiscard]] QString tooltipTitle() const { return this->mTooltipTitle; }
	[[nodiscard]] QString tooltipDescription() const { return this->mTooltipDescription; }
	[[nodiscard]] bool hasMenu() const { return true; }
	[[nodiscard]] qs::menu::QsMenuHandle* menu() { return &this->mMenu; }
	[[nodiscard]] bool onlyMenu() const { return false; }
	[[nodiscard]] QString exe() const { return this->mExe; }

	Q_INVOKABLE void activate();
	Q_INVOKABLE void secondaryActivate();
	Q_INVOKABLE void scroll(qint32 delta, bool horizontal);
	Q_INVOKABLE void display(QObject* parentWindow, qint32 relativeX, qint32 relativeY);

	// From the feed (or fake data).
	void update(const QString& id, const QString& tip, quint32 state, const QString& exe, const QImage* icon);
	void setFake(const QString& id, const QString& title, Category::Enum category, const QString& description);
	// The app's own menu, visible (right click, display(), "App menu"). `fromMenu`: triggered from
	// the shell's popup, so wait for it to close and release the mouse first.
	void openNativeMenu(QPoint screenPos, bool fromMenu = false);
	// A native entry was triggered: select it in the app's live menu (invisible).
	void activateNative(const QList<int>& path, const QStringList& texts, quint32 commandId);
	void applyParse(const desktop::TrayMenuResult& result);
	// Fallback entries: app state for desktop::trayFallbackEntries, and their actions.
	void fallbackState(desktop::TrayFallbackState* state) const;
	void closeWindows();
	void quitApp();
	void forceQuit();
	[[nodiscard]] bool menuLabelHasIcon(const QObject* entry) const;
	QString key;
	bool fake = false;

signals:
	void ready();
	void idChanged();
	void titleChanged();
	void statusChanged();
	void categoryChanged();
	void iconChanged();
	void tooltipTitleChanged();
	void tooltipDescriptionChanged();
	void hasMenuChanged();
	void onlyMenuChanged();
	void exeChanged();

private:
	void click(int kind, QPoint at);
	void menuOpened();
	void refreshMenu();
	void startParse();
	bool menuShown = false;
	bool parsing = false;
	qint64 parsedAt = 0;
	int misses = 0;
	bool customMenu = false;
	QTimer parseDelay;
	[[nodiscard]] quint32 appPid() const;
	quint32 quitPid = 0;
	quint64 quitCreated = 0;
	qint64 quitAskedAt = 0;

	QString mId;
	QString mTitle;
	Status::Enum mStatus = Status::Active;
	Category::Enum mCategory = Category::ApplicationStatus;
	QString mTooltipTitle;
	QString mTooltipDescription;
	QString mExe;
	bool hasIcon = false;
	TrayIconImage iconImage;
	TrayMenuRoot mMenu {this, this};
};

class TrayState: public QObject {
	Q_OBJECT;

public:
	static TrayState* instance();
	ObjectModel<StatusNotifierItem> items {this};
	[[nodiscard]] bool available() const;
	[[nodiscard]] QString status() const;

signals:
	void statusChanged();

private:
	explicit TrayState(QObject* parent = nullptr);
	void sync(const QString& key);
	void remove(const QString& key);

public:
	[[nodiscard]] StatusNotifierItem* find(const QString& key) const;

private:
	QString uniqueId(const QString& base, const StatusNotifierItem* self) const;
};

class SystemTray: public QObject {
	Q_OBJECT;
	QML_ELEMENT;
	QML_SINGLETON;
	Q_PROPERTY(UntypedObjectModel* items READ items CONSTANT);
	Q_PROPERTY(bool available READ available NOTIFY statusChanged);
	Q_PROPERTY(QString status READ status NOTIFY statusChanged);

public:
	explicit SystemTray(QObject* parent = nullptr);
	[[nodiscard]] UntypedObjectModel* items() const { return &TrayState::instance()->items; }
	[[nodiscard]] bool available() const { return TrayState::instance()->available(); }
	[[nodiscard]] QString status() const { return TrayState::instance()->status(); }

signals:
	void statusChanged();
};

} // namespace qmlhost::sni
