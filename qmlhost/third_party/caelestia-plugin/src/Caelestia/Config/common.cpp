#include "common.hpp"

#include <qstandardpaths.h>

#include "dscompat/xdg.hpp" // DS-PATCH

namespace caelestia::shell::config {

using Qt::StringLiterals::operator""_s;

Q_LOGGING_CATEGORY(lcConfig, "caelestia.config", QtInfoMsg)

QString configDir() {
    return dscompat::xdgDir(dscompat::Xdg::Config) + u"/caelestia"_s; // DS-PATCH: $XDG_CONFIG_HOME, as the QML side
}

QString monitorConfigDir() {
    return configDir() + u"/monitors"_s;
}

} // namespace caelestia::shell::config
