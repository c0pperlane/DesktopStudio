// qmlls / qmllint support for `import qs.<dir>` (docs/quickshell-plan.md section 8).
//
// Quickshell synthesises a `qs.<dir>` module for every folder of the config at run time; editors
// cannot see that. Upstream writes a symlink tree for qmlls; Windows symlinks need privileges,
// so QmlHost writes plain qmldir files instead, whose entries point back at the config files with
// relative paths:
//   <vfs>\qs\qmldir                 module qs              (files in the config root)
//   <vfs>\qs\components\qmldir      module qs.components   Pill 1.0 ../../../config/components/Pill.qml
//   (`pragma Singleton` and `.qml.json` files are declared `singleton`; `//@ pragma Internal` as `internal`)
// <vfs> is <shellDir>\home\.cache\qmlls, which Studio's .qmlls.ini lists in importPaths (next to
// <QmlHost dir>\qt\qml with our modules' qmldir/.qmltypes). Refreshed by --check and on --run.
#include <qdir.h>
#include <qdiriterator.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qjsondocument.h>
#include <qjsonobject.h>
#include <qmap.h>
#include <qsavefile.h>
#include <qtextstream.h>

#include "hostcommon.hpp"

namespace qmlhost {

namespace {

struct QmlHeaderFlags {
	bool singleton = false;
	bool internal = false;
};

QmlHeaderFlags scanHeaderFlags(const QString& file) {
	QmlHeaderFlags flags;
	QFile f(file);
	if (!f.open(QFile::ReadOnly | QFile::Text)) return flags;
	auto src = QString::fromUtf8(f.readAll());
	if (!src.isEmpty() && src.at(0) == QChar(0xFEFF)) src.remove(0, 1);

	// Check `//@ pragma Internal` in header lines before stripping comments.
	{
		QTextStream lines(&src, QIODevice::ReadOnly);
		while (!lines.atEnd()) {
			const auto t = lines.readLine().trimmed();
			if (t == QStringLiteral("//@ pragma Internal")) {
				flags.internal = true;
				break;
			}
			if (t.contains('{') && !t.startsWith(QStringLiteral("//"))) break;
		}
	}

	// Scan header statements outside comments and strings until the root object's `{`.
	QString stmt;
	const qsizetype n = src.size();
	qsizetype i = 0;
	auto checkStmt = [&]() {
		const auto s = stmt.trimmed();
		if (s == QStringLiteral("pragma Singleton")) flags.singleton = true;
		stmt.clear();
	};
	while (i < n) {
		const QChar c = src.at(i);
		if (c == '/' && i + 1 < n && src.at(i + 1) == '/') {
			i += 2;
			while (i < n && src.at(i) != '\n') ++i;
			continue;
		}
		if (c == '/' && i + 1 < n && src.at(i + 1) == '*') {
			i += 2;
			while (i < n) {
				if (src.at(i) == '*' && i + 1 < n && src.at(i + 1) == '/') {
					i += 2;
					break;
				}
				++i;
			}
			stmt.append(' ');
			continue;
		}
		if (c == '"' || c == '\'' || c == '`') {
			const QChar q = c;
			stmt.append(src.at(i++));
			while (i < n) {
				if (src.at(i) == '\\' && i + 1 < n) {
					stmt.append(src.at(i));
					stmt.append(src.at(i + 1));
					i += 2;
				} else if (src.at(i) == q) {
					stmt.append(src.at(i++));
					break;
				} else {
					stmt.append(src.at(i++));
				}
			}
			continue;
		}
		if (c == ';' || c == '\n' || c == '\r') {
			checkStmt();
		} else if (c == '{') {
			checkStmt();
			break;
		} else {
			stmt.append(c);
		}
		++i;
	}
	checkStmt();
	return flags;
}

QString synthesizeJsonStub(const QString& jsonPath) {
	QFile f(jsonPath);
	if (!f.open(QFile::ReadOnly)) return QStringLiteral("pragma Singleton\nimport QtQuick\nQtObject {}\n");
	const auto doc = QJsonDocument::fromJson(f.readAll());
	QString stub = QStringLiteral("pragma Singleton\nimport QtQuick\nQtObject {\n");
	if (doc.isObject()) {
		const auto obj = doc.object();
		for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
			const auto& k = it.key();
			if (k.isEmpty() || !((k[0] >= 'a' && k[0] <= 'z') || k[0] == '_')) continue;
			bool okKey = true;
			for (QChar ch: k) {
				if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_')) {
					okKey = false;
					break;
				}
			}
			if (!okKey) continue;
			QString qmlType = QStringLiteral("var");
			QString defVal = QStringLiteral("null");
			if (it.value().isBool()) { qmlType = QStringLiteral("bool"); defVal = QStringLiteral("false"); }
			else if (it.value().isDouble()) { qmlType = QStringLiteral("real"); defVal = QStringLiteral("0"); }
			else if (it.value().isString()) { qmlType = QStringLiteral("string"); defVal = QStringLiteral("\"\""); }
			stub += QStringLiteral("  readonly property %1 %2: %3\n").arg(qmlType, k, defVal);
		}
	}
	stub += QStringLiteral("}\n");
	return stub;
}

bool skipDir(const QString& name) {
	return name.startsWith('.') || name == "node_modules" || name == "__pycache__";
}

} // namespace

// Returns the number of qmldir files written ("" vfs: nothing).
int writeQmllsTooling(const QString& configDirIn, const QString& vfsDirIn) {
	auto configDir = QDir::cleanPath(configDirIn);
	auto vfsDir = QDir::cleanPath(vfsDirIn);
	if (vfsDir.isEmpty() || !QFileInfo(configDir).isDir()) return 0;

	// dir relative to config ("" = root) -> qml / qml.json files in it
	QMap<QString, QStringList> dirs;
	QDirIterator it(configDir, {"*.qml", "*.qml.json"}, QDir::Files, QDirIterator::Subdirectories);
	while (it.hasNext()) {
		auto path = it.next();
		auto rel = QDir(configDir).relativeFilePath(path);
		auto parts = rel.split('/');
		parts.removeLast();
		bool skip = false;
		for (const auto& p: parts) skip = skip || skipDir(p);
		if (skip) continue;
		dirs[parts.join('/')] << path;
	}

	auto qsRoot = vfsDir + "/qs";
	QDir(qsRoot).removeRecursively();
	int written = 0;
	for (auto d = dirs.begin(); d != dirs.end(); ++d) {
		auto outDir = d.key().isEmpty() ? qsRoot : qsRoot + "/" + d.key();
		QDir().mkpath(outDir);
		QString text = "module qs" + (d.key().isEmpty() ? QString() : "." + QString(d.key()).replace('/', '.')) + "\n";
		auto files = d.value();
		files.sort();
		for (const auto& f: files) {
			const auto fileName = QFileInfo(f).fileName();
			if (fileName.endsWith(QStringLiteral(".qml.json"))) {
				const auto typeName = fileName.chopped(9);
				if (typeName.isEmpty() || !typeName[0].isUpper()) continue;
				const auto stubFile = typeName + QStringLiteral(".qml");
				QSaveFile stubOut(outDir + "/" + stubFile);
				if (stubOut.open(QFile::WriteOnly)) {
					stubOut.write(synthesizeJsonStub(f).toUtf8());
					stubOut.commit();
				}
				text += QString("singleton %1 1.0 %2\n").arg(typeName, stubFile);
				continue;
			}
			auto name = QFileInfo(f).completeBaseName();
			if (name.isEmpty() || !name[0].isUpper()) continue; // only types (Upper-case files)
			auto relPath = QDir(outDir).relativeFilePath(f);
			const auto flags = scanHeaderFlags(f);
			QString prefix;
			if (flags.internal) prefix += QStringLiteral("internal ");
			if (flags.singleton) prefix += QStringLiteral("singleton ");
			text += QString("%1%2 1.0 %3\n").arg(prefix, name, relPath);
		}
		QSaveFile out(outDir + "/qmldir");
		if (out.open(QFile::WriteOnly) && out.write(text.toUtf8()) >= 0 && out.commit()) written++;
	}
	return written;
}

} // namespace qmlhost
