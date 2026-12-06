// Engine plugin: when the deployed Qt lacks a type that a newer Qt provides, import
// DesktopStudio.Compat.Qt611 alongside the owning module, so `import QtQuick.Templates` also
// sees DoubleSpinBox. Skipped on Qt >= 6.11, where the real type exists.
#include <qqml.h>
#include <qstring.h>
#include <qtversion.h>

#include "core/plugin.hpp"

namespace {

class QtCompatPlugin: public QsEnginePlugin {
	QString name() override { return "qmlhost-qtcompat"; }
	void registerTypes() override {
#if QT_VERSION < QT_VERSION_CHECK(6, 11, 0)
		for (const char* uri: {
		         "QtQuick.Templates",
		         "QtQuick.Controls",
		         "QtQuick.Controls.Basic",
		         "QtQuick.Controls.Fusion",
		         "QtQuick.Controls.Material",
		         "QtQuick.Controls.FluentWinUI3",
		     }) {
			qmlRegisterModuleImport(uri, QQmlModuleImportModuleAny, "DesktopStudio.Compat.Qt611", QQmlModuleImportLatest);
		}
#endif
	}
};

QS_REGISTER_PLUGIN(QtCompatPlugin);

} // namespace
