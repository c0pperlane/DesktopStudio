#include "plugin.hpp"
#include <algorithm>

#include <qvector.h> // NOLINT (what??)

#include "generation.hpp"

// DS-PATCH: function-local static, so registrations made from other TUs' static initializers
// (the MSVC QS_REGISTER_PLUGIN variant) cannot run before the list is constructed.
static QVector<QsEnginePlugin*>& qsPluginList() {
	static QVector<QsEnginePlugin*> list; // NOLINT
	return list;
}
#define plugins qsPluginList()

void QsEnginePlugin::registerPlugin(QsEnginePlugin& plugin) { plugins.push_back(&plugin); }

void QsEnginePlugin::preinitPluginsOnly() {
	plugins.removeIf([](QsEnginePlugin* plugin) { return !plugin->applies(); });

	std::ranges::sort(plugins, [](QsEnginePlugin* a, QsEnginePlugin* b) {
		return b->dependencies().contains(a->name());
	});

	for (QsEnginePlugin* plugin: plugins) {
		plugin->preinit();
	}
}

void QsEnginePlugin::initPlugins() {
	plugins.removeIf([](QsEnginePlugin* plugin) { return !plugin->applies(); });

	std::ranges::sort(plugins, [](QsEnginePlugin* a, QsEnginePlugin* b) {
		return b->dependencies().contains(a->name());
	});

	for (QsEnginePlugin* plugin: plugins) {
		plugin->preinit();
	}

	for (QsEnginePlugin* plugin: plugins) {
		plugin->init();
	}

	for (QsEnginePlugin* plugin: plugins) {
		plugin->registerTypes();
	}
}

void QsEnginePlugin::runConstructGeneration(EngineGeneration& generation) {
	for (QsEnginePlugin* plugin: plugins) {
		plugin->constructGeneration(generation);
	}
}

void QsEnginePlugin::runOnReload() {
	for (QsEnginePlugin* plugin: plugins) {
		plugin->onReload();
	}
}
