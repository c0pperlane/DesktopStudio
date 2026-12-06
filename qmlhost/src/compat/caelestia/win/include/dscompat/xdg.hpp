#pragma once
// DS-PATCH helper (Desktop Studio QmlHost): XDG base directories on Windows.
//
// QStandardPaths ignores XDG_* on Windows (GenericConfigLocation is %LOCALAPPDATA%), while the
// shell's QML reads $HOME/.config via Quickshell.env. QmlHost points HOME and XDG_* at the
// CONTRACT fake home (<shell>\home), so the C++ side follows the same variables here and only
// falls back to QStandardPaths when they are unset (plain Qt use outside QmlHost).

#include <qdir.h>
#include <qstandardpaths.h>
#include <qstring.h>
#include <qtenvironmentvariables.h>

namespace dscompat {

enum class Xdg { Config, State, Cache, Data, Runtime, Pictures, Music, Videos };

inline QString homeDir() {
	auto home = qEnvironmentVariable("HOME");
	return home.isEmpty() ? QDir::homePath() : QDir::fromNativeSeparators(home);
}

inline QString xdgDir(Xdg kind) {
	auto fromEnv = [](const char* var, const QString& fallbackUnderHome) -> QString {
		auto v = qEnvironmentVariable(var);
		if (!v.isEmpty()) return QDir::fromNativeSeparators(v);
		if (qEnvironmentVariableIsSet("HOME") && !fallbackUnderHome.isEmpty()) return homeDir() + fallbackUnderHome;
		return {};
	};
	QString v;
	switch (kind) {
	case Xdg::Config: v = fromEnv("XDG_CONFIG_HOME", QStringLiteral("/.config")); break;
	case Xdg::State: v = fromEnv("XDG_STATE_HOME", QStringLiteral("/.local/state")); break;
	case Xdg::Cache: v = fromEnv("XDG_CACHE_HOME", QStringLiteral("/.cache")); break;
	case Xdg::Data: v = fromEnv("XDG_DATA_HOME", QStringLiteral("/.local/share")); break;
	case Xdg::Runtime: v = fromEnv("XDG_RUNTIME_DIR", QString()); break;
	case Xdg::Pictures: v = fromEnv("XDG_PICTURES_DIR", QString()); break;
	case Xdg::Music: v = fromEnv("XDG_MUSIC_DIR", QString()); break;
	case Xdg::Videos: v = fromEnv("XDG_VIDEOS_DIR", QString()); break;
	}
	if (!v.isEmpty()) return v;
	switch (kind) {
	case Xdg::Config: return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
	case Xdg::State: return QStandardPaths::writableLocation(QStandardPaths::GenericStateLocation);
	case Xdg::Cache: return QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
	case Xdg::Data: return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
	case Xdg::Runtime: {
		// Under QmlHost: <state>/../runtime inside the fake home; else Qt's runtime dir.
		auto state = qEnvironmentVariable("XDG_STATE_HOME");
		if (!state.isEmpty()) return QDir::fromNativeSeparators(state) + QStringLiteral("/../runtime");
		return QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
	}
	case Xdg::Pictures: return QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
	case Xdg::Music: return QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
	case Xdg::Videos: return QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
	}
	return {};
}

// $XDG_PICTURES_DIR, else $HOME/Pictures (Linux semantics; under QmlHost the fake home), else
// the Windows Pictures folder.
inline QString picturesDir() {
	auto v = qEnvironmentVariable("XDG_PICTURES_DIR");
	if (!v.isEmpty()) return QDir::fromNativeSeparators(v);
	if (qEnvironmentVariableIsSet("HOME")) return homeDir() + QStringLiteral("/Pictures");
	return QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
}

} // namespace dscompat
