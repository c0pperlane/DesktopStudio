#pragma once

#include <qbytearray.h>
#include <qcontainerfwd.h>
#include <qdir.h>
#include <qhash.h>
#include <qjsengine.h>
#include <qloggingcategory.h>
#include <qvector.h>

#include "logcat.hpp"

QS_DECLARE_LOGGING_CATEGORY(logQmlScanner);

// expects canonical paths
class QmlScanner {
public:
	QmlScanner() = default;
	QmlScanner(const QDir& rootPath): rootPath(rootPath) {}

	void scanDir(const QDir& dir);
	void scanQmlRoot(const QString& path);

	QVector<QDir> scannedDirs;
	QVector<QString> scannedFiles;
	QHash<QString, QByteArray> fileHashes;
	QHash<QString, QString> fileIntercepts;

	struct ScanError {
		QString file;
		QString message;
		int line;
	};

	QVector<ScanError> scanErrors;

	bool readAndHashFile(const QString& path, QByteArray& data);
	[[nodiscard]] bool hasFileContentChanged(const QString& path) const;

	QDir rootPath; // DS-PATCH: public so FileView / host interceptors can resolve qs:@/qs/

private:
	bool scanQmlFile(const QString& path, bool& singleton, bool& internal);
	void scanJsFile(const QString& path); // DS-PATCH
	void processDiscoveredImports(const QDir& currentdir, const QString& sourceFile, const QVector<QString>& imports, const QVector<QString>& dynamicQmlPaths); // DS-PATCH
	bool preprocessSource(const QString& path, const QByteArray& rawData, QString& outText, bool& isOverridden); // DS-PATCH
	bool scanQmlJson(const QString& path);
	[[nodiscard]] static QPair<QString, QString> jsonToQml(const QJsonValue& value, int indent = 0);

	static QJSEngine* preprocEngine();
};
