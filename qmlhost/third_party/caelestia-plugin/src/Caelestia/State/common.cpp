#include "common.hpp"

#include <qstandardpaths.h>

#include "dscompat/xdg.hpp" // DS-PATCH

namespace caelestia::shell::state {

using Qt::StringLiterals::operator""_s;

Q_LOGGING_CATEGORY(lcState, "caelestia.state", QtInfoMsg)

QString stateDir() {
    return dscompat::xdgDir(dscompat::Xdg::State) + u"/caelestia"_s; // DS-PATCH
}

QString monitorStateDir() {
    return stateDir() + u"/monitors"_s;
}

QString runtimeDir() {
    return dscompat::xdgDir(dscompat::Xdg::Runtime) + u"/caelestia"_s; // DS-PATCH
}

QString monitorRuntimeDir() {
    return runtimeDir() + u"/monitors"_s;
}

} // namespace caelestia::shell::state
