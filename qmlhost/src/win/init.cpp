// Engine plugin that overlays the Windows PanelWindow backend onto `import Quickshell`,
// the same way upstream's X11 backend does (Quickshell._X11Overlay).
#include <qqml.h>
#include <qstring.h>

#include "core/plugin.hpp"
#include "panelwindow.hpp"

namespace {

class WindowsPanelPlugin: public QsEnginePlugin {
	QString name() override { return "windows-panel"; }
	QList<QString> dependencies() override { return {"window"}; }
	bool applies() override { return true; }

	void registerTypes() override {
		qmlRegisterType<qmlhost::win::WinPanelInterface>("Quickshell._WindowsOverlay", 1, 0, "PanelWindow");
		qmlRegisterModuleImport(
		    "Quickshell",
		    QQmlModuleImportModuleAny,
		    "Quickshell._WindowsOverlay",
		    QQmlModuleImportLatest
		);
	}
};

QS_REGISTER_PLUGIN(WindowsPanelPlugin);

} // namespace
