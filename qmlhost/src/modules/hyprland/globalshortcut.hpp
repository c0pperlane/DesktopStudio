#pragma once
// Quickshell.Hyprland GlobalShortcut on Windows.
//
// Hyprland binds keys to `global, <appid>:<name>` in its own config; on Windows the binding comes
// from the compat defaults of a known config (desktop/shortcutdefaults.hpp: caelestia, end_4 mirror
// their Hyprland binds, e.g. caelestia:launcher = "Win" tap) overlaid by
// <HOME>\.config\qmlhost\shortcuts.json (HOME is the shell's fake home):
//   { "caelestia:launcher": "Win+Alt+K", "dashboard": ["Win+Alt+D", "Ctrl+F12"], "caelestia:sidebar": "" }
// keyed by "appid:name" (or just "name"), values in the chord syntax of desktop/hotkeys.hpp (one or
// a list; "" disables a default); a "shortcuts" sub-object with the same content is accepted too. Mapped shortcuts are registered
// with RegisterHotKey; unmapped ones are logged once as available-but-unbound and listed in
// <HOME>\.config\qmlhost\shortcuts.available.json. Nothing is registered under --render.
// `Hyprland.dispatch("global appid:name")` / `hl.dsp.global("appid:name")` fire shortcuts too.

#include <qlist.h>
#include <qobject.h>
#include <qqmlintegration.h>
#include <qqmlparserstatus.h>
#include <qstring.h>

namespace qmlhost::hyprland {

class GlobalShortcut: public QObject, public QQmlParserStatus {
	Q_OBJECT;
	Q_INTERFACES(QQmlParserStatus);
	QML_ELEMENT;
	/// If the keybind is currently pressed.
	Q_PROPERTY(bool pressed READ isPressed NOTIFY pressedChanged);
	Q_PROPERTY(QString appid READ appid WRITE setAppid NOTIFY appidChanged);
	Q_PROPERTY(QString name READ name WRITE setName NOTIFY nameChanged);
	Q_PROPERTY(QString description READ description WRITE setDescription NOTIFY descriptionChanged);
	Q_PROPERTY(QString triggerDescription READ triggerDescription WRITE setTriggerDescription NOTIFY triggerDescriptionChanged);
	// Desktop Studio extra: the Windows chord this shortcut is bound to, or "".
	Q_PROPERTY(QString binding READ binding NOTIFY bindingChanged);

public:
	explicit GlobalShortcut(QObject* parent = nullptr): QObject(parent) {}
	~GlobalShortcut() override;
	Q_DISABLE_COPY_MOVE(GlobalShortcut);

	void classBegin() override {}
	void componentComplete() override;

	[[nodiscard]] bool isPressed() const { return this->mPressed; }
	[[nodiscard]] QString appid() const { return this->mAppid; }
	void setAppid(const QString& v);
	[[nodiscard]] QString name() const { return this->mName; }
	void setName(const QString& v);
	[[nodiscard]] QString description() const { return this->mDescription; }
	void setDescription(const QString& v);
	[[nodiscard]] QString triggerDescription() const { return this->mTriggerDescription; }
	void setTriggerDescription(const QString& v);
	[[nodiscard]] QString binding() const { return this->mBinding; }

	// Fires every live shortcut matching "appid:name" (or "name" with the default appid).
	static bool trigger(const QString& id);

signals:
	void pressed();
	void released();
	void pressedChanged();
	void appidChanged();
	void nameChanged();
	void descriptionChanged();
	void triggerDescriptionChanged();
	void bindingChanged();

private:
	void bind();
	void unbind();
	void setPressedState(bool down);
	[[nodiscard]] QString key() const { return this->mAppid + ':' + this->mName; }

	bool complete = false;
	bool mPressed = false;
	QList<int> hotkeyIds;
	QString mAppid = "quickshell";
	QString mName;
	QString mDescription;
	QString mTriggerDescription;
	QString mBinding;
	QMetaObject::Connection pressConn;
	QMetaObject::Connection releaseConn;
};

} // namespace qmlhost::hyprland
