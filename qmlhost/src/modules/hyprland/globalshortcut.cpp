#include "globalshortcut.hpp"

#include <qdatetime.h>
#include <qdir.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qjsonarray.h>
#include <qjsondocument.h>
#include <qjsonobject.h>
#include <qlist.h>
#include <qmap.h>
#include <qpointer.h>
#include <qcoreapplication.h>
#include <qhash.h>
#include <qset.h>
#include <qtimer.h>

#include "core/generation.hpp"
#include "io/ipchandler.hpp"
#include "modules/desktop/common.hpp"
#include "modules/desktop/hotkeys.hpp"
#include "modules/desktop/shortcutdefaults.hpp"

namespace qmlhost::hyprland {

namespace {

QList<GlobalShortcut*>& live() {
	static QList<GlobalShortcut*> list; // NOLINT
	return list;
}

QString configDir() { return desktop::homeDir() + "/.config/qmlhost"; }

// Compat defaults for the running config (computed once) and what they skipped.
const QList<desktop::ShortcutDefaults>& compatDefaults() {
	static const QList<desktop::ShortcutDefaults> defaults = [] {
		auto list = desktop::compatShortcutDefaults(desktop::runningConfigDir());
		for (const auto& d: list) {
			desktop::logOnce("gs-defaults:" + d.id, QString("GlobalShortcut: %1 default binds for %2 (%3)").arg(d.shortcuts.size()).arg(d.id, d.source));
			for (auto it = d.skipped.begin(); it != d.skipped.end(); ++it)
				desktop::logOnce("gs-skip:" + it.key(), QString("GlobalShortcut %1 default bind note: %2").arg(it.key(), it.value()));
		}
		return list;
	}();
	return defaults;
}

// Defaults for reference: <HOME>/.config/qmlhost/shortcuts.defaults.json (shortcuts.json is the user's).
void writeDefaultsFile(const desktop::ShortcutMap& defaults) {
	static bool written = false; // NOLINT
	if (written || desktop::renderMode() || defaults.isEmpty()) return;
	written = true;
	QJsonObject sc;
	for (auto it = defaults.begin(); it != defaults.end(); ++it)
		sc.insert(it.key(), it.value().size() == 1 ? QJsonValue(it.value().first()) : QJsonValue(QJsonArray::fromStringList(it.value())));
	QJsonObject skipped;
	QStringList sources;
	for (const auto& d: compatDefaults()) {
		sources << d.id + ": " + d.source;
		for (auto it = d.skipped.begin(); it != d.skipped.end(); ++it) skipped.insert(it.key(), it.value());
	}
	QJsonObject root {
	    {"version", 1},
	    {"_comment", "Written by QmlHost at start: the default binds for this config. Override or disable (\"\") any of them in shortcuts.json next to this file."},
	    {"sources", QJsonArray::fromStringList(sources)},
	    {"shortcuts", sc},
	    {"skipped", skipped},
	};
	QDir().mkpath(configDir());
	QFile f(configDir() + "/shortcuts.defaults.json");
	if (f.open(QFile::WriteOnly | QFile::Truncate)) f.write(QJsonDocument(root).toJson());
}

// Effective map: compat + `.config/hypr` defaults overlaid by shortcuts.json (reloaded when timestamps change).
desktop::ShortcutMap mapping() {
	static desktop::ShortcutMap cached; // NOLINT
	static QString cachedStamp;         // NOLINT
	static QString cachedPath;          // NOLINT
	static bool first = true;           // NOLINT
	auto path = configDir() + "/shortcuts.json";
	auto hyprDir = desktop::homeDir() + "/.config/hypr";
	QStringList stampParts;
	for (const auto& candidate: {
	         path,
	         hyprDir + "/hyprland.conf",
	         hyprDir + "/hyprland.lua",
	         hyprDir + "/hyprland/keybinds.lua",
	         hyprDir + "/custom/keybinds.lua",
	         hyprDir + "/variables.lua",
	         desktop::homeDir() + "/.config/caelestia/hypr-user.lua",
	         desktop::homeDir() + "/.config/caelestia/hypr-vars.lua",
	     }) {
		QFileInfo cfi(candidate);
		stampParts << (cfi.exists() ? QString("%1:%2").arg(cfi.lastModified().toMSecsSinceEpoch()).arg(cfi.size()) : QString("-"));
	}
	const auto curStamp = stampParts.join('|');
	if (!first && path == cachedPath && curStamp == cachedStamp) return cached;
	first = false;
	cachedPath = path;
	cachedStamp = curStamp;

	(void)compatDefaults();
	desktop::ShortcutMap defaults = desktop::effectiveShortcutDefaults(desktop::runningConfigDir(), hyprDir);
	writeDefaultsFile(defaults);

	desktop::ShortcutMap user;
	QSet<QString> disabled;
	QFile f(path);
	if (f.open(QFile::ReadOnly)) {
		QJsonParseError err {};
		auto doc = QJsonDocument::fromJson(f.readAll(), &err);
		if (err.error != QJsonParseError::NoError) {
			desktop::warnOnce("shortcuts-json:" + curStamp, "GlobalShortcut: cannot parse " + QDir::toNativeSeparators(path) + ": " + err.errorString());
		} else {
			user = desktop::parseShortcutMap(doc.object(), &disabled);
		}
	}
	for (const auto& key: disabled)
		if (defaults.contains(key)) desktop::logOnce("gs-disabled:" + key, "GlobalShortcut " + key + ": default bind disabled by shortcuts.json");
	cached = desktop::mergeShortcutMaps(defaults, user, disabled);
	return cached;
}

// "ipc:<target> <function> [args]" entries: hotkeys that call an IpcHandler of the running shell
// (end_4's Win tap is `qs ipc call search toggle`, not a GlobalShortcut).
class IpcBindings: public QObject {
public:
	static IpcBindings* instance() {
		static auto* self = new IpcBindings(QCoreApplication::instance()); // NOLINT
		return self;
	}

	void sync(const desktop::ShortcutMap& map) {
		desktop::ShortcutMap wanted;
		for (auto it = map.begin(); it != map.end(); ++it)
			if (it.key().startsWith("ipc:")) wanted.insert(it.key(), it.value());
		if (wanted == this->bound) return;
		auto* hk = desktop::HotkeyManager::instance();
		for (auto it = this->ids.begin(); it != this->ids.end(); ++it) hk->release(it.key());
		this->ids.clear();
		this->bound = wanted;
		if (desktop::renderMode()) return;
		for (auto it = wanted.begin(); it != wanted.end(); ++it) {
			for (const auto& chord: it.value()) {
				QString error;
				QString how;
				auto id = hk->acquire(chord, &error, &how);
				if (!id) {
					desktop::warnOnce("gs-ipc-fail:" + it.key() + chord, QString("GlobalShortcut %1 -> %2 not registered: %3").arg(it.key(), chord, error));
					continue;
				}
				this->ids.insert(id, it.key().mid(4).trimmed());
				desktop::logOnce("gs-ipc:" + it.key() + chord, QString("GlobalShortcut %1 bound to %2 via %3").arg(it.key(), chord, how));
			}
		}
	}

private:
	explicit IpcBindings(QObject* parent): QObject(parent) {
		QObject::connect(desktop::HotkeyManager::instance(), &desktop::HotkeyManager::released, this, [this](int id) {
			auto call = this->ids.value(id);
			if (!call.isEmpty()) IpcBindings::invoke(call);
		});
	}

	static void invoke(const QString& call) {
		auto parts = call.split(' ', Qt::SkipEmptyParts);
		auto* generation = EngineGeneration::currentGeneration();
		if (parts.size() < 2 || !generation) return;
		auto* registry = qs::io::ipc::IpcHandlerRegistry::forGeneration(generation);
		auto* handler = registry ? registry->findHandler(parts[0]) : nullptr;
		auto* func = handler ? handler->findFunction(parts[1]) : nullptr;
		if (!func || func->argumentTypes.length() != parts.size() - 2) {
			desktop::logOnce("gs-ipc-miss:" + call, "GlobalShortcut: no IpcHandler function for \"" + call + "\"");
			return;
		}
		auto storage = qs::io::ipc::IpcCallStorage(*func);
		for (qsizetype i = 2; i < parts.size(); i++)
			if (!storage.setArgumentStr(static_cast<size_t>(i - 2), parts[i])) return;
		func->invoke(handler, storage);
	}

	desktop::ShortcutMap bound;
	QHash<int, QString> ids;
};

// Unbound shortcuts listed for the user (and for Studio) in shortcuts.available.json.
void noteAvailable(const QString& key, const QString& description, const QString& binding) {
	static QMap<QString, QPair<QString, QString>> available; // NOLINT
	static bool queued = false;                              // NOLINT
	available.insert(key, {description, binding});
	if (queued) return;
	queued = true;
	QTimer::singleShot(500, [] {
		queued = false;
		QJsonArray list;
		for (auto it = available.begin(); it != available.end(); ++it) {
			list.append(QJsonObject {{"id", it.key()}, {"description", it.value().first}, {"binding", it.value().second}});
		}
		QDir().mkpath(configDir());
		QFile f(configDir() + "/shortcuts.available.json");
		if (f.open(QFile::WriteOnly | QFile::Truncate))
			f.write(QJsonDocument(QJsonObject {{"version", 1}, {"shortcuts", list}}).toJson());
	});
}

} // namespace

GlobalShortcut::~GlobalShortcut() {
	live().removeAll(this);
	this->unbind();
}

void GlobalShortcut::componentComplete() {
	this->complete = true;
	live().append(this);
	this->bind();
}

void GlobalShortcut::setAppid(const QString& v) {
	if (v == this->mAppid) return;
	if (this->complete) {
		desktop::logOnce("gs-runtime-appid", "GlobalShortcut: appid cannot change at runtime (ignored)");
		return;
	}
	this->mAppid = v;
	emit this->appidChanged();
}

void GlobalShortcut::setName(const QString& v) {
	if (v == this->mName) return;
	if (this->complete) {
		desktop::logOnce("gs-runtime-name", "GlobalShortcut: name cannot change at runtime (ignored)");
		return;
	}
	this->mName = v;
	emit this->nameChanged();
}

void GlobalShortcut::setDescription(const QString& v) {
	if (v == this->mDescription) return;
	this->mDescription = v;
	emit this->descriptionChanged();
}

void GlobalShortcut::setTriggerDescription(const QString& v) {
	if (v == this->mTriggerDescription) return;
	this->mTriggerDescription = v;
	emit this->triggerDescriptionChanged();
}

void GlobalShortcut::bind() {
	if (this->mName.isEmpty()) return;
	auto map = mapping();
	IpcBindings::instance()->sync(map);
	auto chords = map.value(this->key());
	if (chords.isEmpty() && this->mAppid == "quickshell") chords = map.value(this->mName);
	if (chords.isEmpty()) chords = map.value(this->mName);

	if (desktop::renderMode() || qEnvironmentVariableIntValue("QMLHOST_APP_MODE") == 1) {
		desktop::logOnce("gs-render", "GlobalShortcut: hotkeys are not registered under --render / --app");
		return;
	}
	if (chords.isEmpty()) {
		desktop::logOnce(
		    "gs-unbound:" + this->key(),
		    QString("GlobalShortcut %1 is available but unbound (map it in %2, e.g. \"%1\": \"Win+Alt+K\")")
		        .arg(this->key(), QDir::toNativeSeparators(configDir() + "/shortcuts.json"))
		);
		noteAvailable(this->key(), this->mDescription, QString());
		return;
	}
	auto* hk = desktop::HotkeyManager::instance();
	QStringList bound;
	for (const auto& chord: chords) {
		QString error;
		QString how;
		auto id = hk->acquire(chord, &error, &how);
		if (!id) {
			desktop::warnOnce("gs-fail:" + this->key() + chord, QString("GlobalShortcut %1 -> %2 not registered: %3").arg(this->key(), chord, error));
			continue;
		}
		this->hotkeyIds.append(id);
		auto text = desktop::HotkeyManager::chordText(desktop::HotkeyManager::parseChord(chord));
		bound << text;
		desktop::logOnce("gs-bound:" + this->key() + text, QString("GlobalShortcut %1 bound to %2 via %3").arg(this->key(), text, how));
	}
	this->mBinding = bound.join(", ");
	emit this->bindingChanged();
	noteAvailable(this->key(), this->mDescription, this->mBinding);
	if (this->hotkeyIds.isEmpty()) return;
	this->pressConn = QObject::connect(hk, &desktop::HotkeyManager::pressed, this, [this](int which) {
		if (this->hotkeyIds.contains(which)) this->setPressedState(true);
	});
	this->releaseConn = QObject::connect(hk, &desktop::HotkeyManager::released, this, [this](int which) {
		if (this->hotkeyIds.contains(which)) this->setPressedState(false);
	});
}

void GlobalShortcut::unbind() {
	QObject::disconnect(this->pressConn);
	QObject::disconnect(this->releaseConn);
	for (auto id: this->hotkeyIds) desktop::HotkeyManager::instance()->release(id);
	this->hotkeyIds.clear();
}

void GlobalShortcut::setPressedState(bool down) {
	if (down == this->mPressed) return;
	this->mPressed = down;
	emit this->pressedChanged();
	if (down) emit this->pressed();
	else emit this->released();
}

bool GlobalShortcut::trigger(const QString& idIn) {
	auto id = idIn.trimmed();
	if (id.startsWith('"') && id.endsWith('"') && id.size() >= 2) id = id.mid(1, id.size() - 2);
	if (!id.contains(':')) id = "quickshell:" + id;
	bool any = false;
	QList<QPointer<GlobalShortcut>> targets;
	for (auto* s: live())
		if (s->key() == id) targets.append(s);
	for (const auto& s: targets) {
		any = true;
		if (s) s->setPressedState(true);
		if (s) s->setPressedState(false);
	}
	if (!any) desktop::logOnce("gs-trigger-miss:" + id, "Hyprland.dispatch global: no GlobalShortcut named " + id);
	return any;
}

} // namespace qmlhost::hyprland
