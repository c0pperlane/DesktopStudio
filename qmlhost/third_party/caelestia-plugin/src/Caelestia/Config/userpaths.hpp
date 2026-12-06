#pragma once

#include <qstandardpaths.h>
#include <qstring.h>

#include "settings/objectnode.hpp"
#include "common.hpp"

namespace caelestia::shell::config {

using Qt::StringLiterals::operator""_s;

class UserPaths : public settings::ObjectNode {
    CONFIG_NODE(UserPaths, settings::ObjectNode)

    // DS-PATCH: "~/Pictures/Wallpapers" (utils/Paths.qml expands ~ to $HOME) like caelestia on Linux
    // and the caelestia CLI, instead of the Windows Pictures folder. The default is captured at
    // static init, before QmlHost sets HOME, so it must stay symbolic. Under QmlHost ~ is the fake
    // home, whose Pictures\Wallpapers links Windows' wallpaper folders.
    CONFIG_GLOBAL_PROPERTY(QString, wallpaperDir, u"~/Pictures/Wallpapers"_s)
    CONFIG_GLOBAL_PROPERTY(
        QString, lyricsDir, QStandardPaths::writableLocation(QStandardPaths::MusicLocation) + u"/Lyrics/"_s)
    CONFIG_PROPERTY(QString, sessionGif, u"root:/assets/kurukuru.gif"_s)
    CONFIG_PROPERTY(QString, mediaGif, u"root:/assets/bongocat.gif"_s)
    CONFIG_PROPERTY(QString, noNotifsPic, u"root:/assets/dino.png"_s)
    CONFIG_PROPERTY(QString, lockNoNotifsPic, u"root:/assets/dino.png"_s)
};

} // namespace caelestia::shell::config
