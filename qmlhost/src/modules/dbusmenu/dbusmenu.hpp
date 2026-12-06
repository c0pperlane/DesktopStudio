#pragma once
// Quickshell.DBusMenu on Windows: C++ subclasses of Quickshell's QsMenuHandle / QsMenuEntry so
// `QsMenuOpener { menu: dbusMenuHandle }` type-checks cleanly.

#include <qobject.h>
#include <qpointer.h>
#include <qqmlintegration.h>
#include <qstring.h>

#include "core/qsmenu.hpp"

namespace qmlhost::dbusmenu {

class DBusMenuHandle;

class DBusMenuItem: public qs::menu::QsMenuEntry {
	Q_OBJECT;
	QML_ELEMENT;
	QML_UNCREATABLE("DBusMenuItem cannot be created directly.");
	Q_PROPERTY(qmlhost::dbusmenu::DBusMenuHandle* menuHandle READ menuHandle CONSTANT);

public:
	explicit DBusMenuItem(QObject* parent = nullptr);
	[[nodiscard]] DBusMenuHandle* menuHandle() const { return this->mHandle; }

	Q_INVOKABLE void updateLayout() {}

signals:
	void layoutUpdated();

private:
	QPointer<DBusMenuHandle> mHandle;
};

class DBusMenuHandle: public qs::menu::QsMenuHandle {
	Q_OBJECT;
	QML_ELEMENT;
	QML_UNCREATABLE("DBusMenuHandle cannot be created directly.");
	Q_PROPERTY(qmlhost::dbusmenu::DBusMenuItem* menu READ dbusMenu NOTIFY menuChanged);

public:
	explicit DBusMenuHandle(QObject* parent = nullptr);
	[[nodiscard]] qs::menu::QsMenuEntry* menu() override { return nullptr; }
	[[nodiscard]] DBusMenuItem* dbusMenu() const { return nullptr; }
};

} // namespace qmlhost::dbusmenu
