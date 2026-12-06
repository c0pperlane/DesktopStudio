#include "dbusmenu.hpp"

#include "modules/support/stubhost.hpp"

namespace qmlhost::dbusmenu {

DBusMenuItem::DBusMenuItem(QObject* parent): qs::menu::QsMenuEntry(parent) {
	StubHost::warnUsed("Quickshell.DBusMenu", "DBusMenuItem");
}

DBusMenuHandle::DBusMenuHandle(QObject* parent): qs::menu::QsMenuHandle(parent) {
	StubHost::warnUsed("Quickshell.DBusMenu", "DBusMenuHandle");
}

} // namespace qmlhost::dbusmenu
