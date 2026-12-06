#include "scan.hpp"
#include <cmath>
#include <limits>
#include <utility>

#include <qcontainerfwd.h>
#include <qcryptographichash.h>
#include <qdir.h>
#include <qfileinfo.h>
#include <qjsengine.h>
#include <qjsonarray.h>
#include <qjsondocument.h>
#include <qjsonobject.h>
#include <qjsonvalue.h>
#include <qlogging.h>
#include <qloggingcategory.h>
#include <qpair.h>
#include <qregularexpression.h>
#include <qset.h>
#include <qstring.h>
#include <qtextstream.h>
#include <qtversionchecks.h>

#include "logcat.hpp"
#include "scanenv.hpp"

QS_LOGGING_CATEGORY(logQmlScanner, "quickshell.qmlscanner", QtWarningMsg);

namespace {

// DS-PATCH: Helpers for lexical scanning, Qt 6.10 source compatibility, and safe JSON->QML synthesis.
enum class LexMode {
	Normal,
	BlockComment,
	TemplateLiteral,
};

// Advances multi-line lexical state across a single unmasked line so `//@ if` inside
// block comments or JS template literals is never mistaken for a preprocessor directive.
void advanceLineLexMode(const QString& line, LexMode& mode) {
	const qsizetype n = line.size();
	qsizetype i = 0;
	while (i < n) {
		const QChar c = line.at(i);
		if (mode == LexMode::BlockComment) {
			if (c == '*' && i + 1 < n && line.at(i + 1) == '/') {
				mode = LexMode::Normal;
				i += 2;
			} else {
				++i;
			}
		} else if (mode == LexMode::TemplateLiteral) {
			if (c == '\\' && i + 1 < n) {
				i += 2;
			} else if (c == '`') {
				mode = LexMode::Normal;
				++i;
			} else {
				++i;
			}
		} else {
			if (c == '/' && i + 1 < n && line.at(i + 1) == '/') {
				break; // rest of line is a line comment
			} else if (c == '/' && i + 1 < n && line.at(i + 1) == '*') {
				mode = LexMode::BlockComment;
				i += 2;
			} else if (c == '"' || c == '\'') {
				const QChar quote = c;
				++i;
				while (i < n) {
					if (line.at(i) == '\\' && i + 1 < n) i += 2;
					else if (line.at(i) == quote) { ++i; break; }
					else ++i;
				}
			} else if (c == '`') {
				mode = LexMode::TemplateLiteral;
				++i;
			} else {
				++i;
			}
		}
	}
}

bool isIdentChar(QChar c) {
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '$';
}

// Rewrites standalone identifier `char` (not preceded by `.` and outside comments/strings) to `_qs_id_char`
// when a QML component declares `id: char` (accepted by Qt 6.11+, rejected as reserved word by Qt 6.10).
QString rewriteIdCharIdentifier(const QString& src, bool& changed) {
	static const QRegularExpression idCharRe(R"(\bid\s*:\s*char\b)");
	if (!idCharRe.match(src).hasMatch()) return src;

	QString out;
	out.reserve(src.size() + 32);
	const qsizetype n = src.size();
	qsizetype i = 0;
	while (i < n) {
		const QChar c = src.at(i);
		if (c == '/' && i + 1 < n && src.at(i + 1) == '/') {
			while (i < n && src.at(i) != '\n') out.append(src.at(i++));
		} else if (c == '/' && i + 1 < n && src.at(i + 1) == '*') {
			out.append(c);
			out.append(src.at(i + 1));
			i += 2;
			while (i < n) {
				if (src.at(i) == '*' && i + 1 < n && src.at(i + 1) == '/') {
					out.append('*');
					out.append('/');
					i += 2;
					break;
				}
				out.append(src.at(i++));
			}
		} else if (c == '"' || c == '\'' || c == '`') {
			const QChar q = c;
			out.append(src.at(i++));
			while (i < n) {
				if (src.at(i) == '\\' && i + 1 < n) {
					out.append(src.at(i));
					out.append(src.at(i + 1));
					i += 2;
				} else if (src.at(i) == q) {
					out.append(src.at(i++));
					break;
				} else {
					out.append(src.at(i++));
				}
			}
		} else if (c == 'c' && i + 4 <= n && QStringView(src).sliced(i, 4) == u"char"
		           && (i == 0 || (!isIdentChar(src.at(i - 1)) && src.at(i - 1) != '.'))
		           && (i + 4 == n || !isIdentChar(src.at(i + 4))))
		{
			// Do not rewrite property declarations like `property string char:` unless it's `id: char` usage;
			// in QML `char` cannot be a property name either, so `_qs_id_char` is safe everywhere it appears as an identifier.
			out.append(QStringLiteral("_qs_id_char"));
			changed = true;
			i += 4;
		} else {
			out.append(c);
			++i;
		}
	}
	return out;
}

#if QT_VERSION < QT_VERSION_CHECK(6, 11, 0)
// Qt 6.11 added individual corner radii (topLeftRadius, etc.) to QtQuick.Effects RectangularShadow.
// Comment out those property bindings inside RectangularShadow { ... } blocks on Qt 6.10 while preserving line numbers.
QString rewriteRectangularShadowRadii(const QString& src, bool& changed) {
	if (!src.contains(QStringLiteral("RectangularShadow"))) return src;

	static const QRegularExpression rsOpenRe(R"(^\s*(?:[\w.]+\.)?RectangularShadow\s*\{)");
	static const QRegularExpression cornerPropRe(
	    R"(^(\s*)(topLeftRadius|topRightRadius|bottomLeftRadius|bottomRightRadius)\s*:([^\n]*)$)"
	);

	auto lines = src.split('\n');
	QVector<bool> shadowBraceStack;
	bool pendingShadowBrace = false;
	static const QRegularExpression rsNameOnlyRe(R"(^\s*(?:[\w.]+\.)?RectangularShadow\s*$)");

	for (qsizetype li = 0; li < lines.size(); ++li) {
		auto& line = lines[li];
		const auto trimmed = line.trimmed();
		if (trimmed.startsWith(QStringLiteral("//"))) continue;

		const bool inDirectShadow = !shadowBraceStack.isEmpty() && shadowBraceStack.last();
		if (inDirectShadow) {
			auto m = cornerPropRe.match(line);
			if (m.hasMatch() && !m.captured(3).contains('{') && !m.captured(3).contains('}')) {
				line = m.captured(1) % QStringLiteral("// qt6.10-compat: ") % m.captured(2) % ':' % m.captured(3);
				changed = true;
				continue;
			}
		}

		bool startsShadow = rsOpenRe.match(line).hasMatch();
		if (!startsShadow && rsNameOnlyRe.match(line).hasMatch()) {
			pendingShadowBrace = true;
			continue;
		}

		// Count braces outside strings and single-line comments.
		for (qsizetype i = 0; i < line.size(); ++i) {
			const QChar c = line.at(i);
			if (c == '/' && i + 1 < line.size() && line.at(i + 1) == '/') break;
			if (c == '"' || c == '\'' || c == '`') {
				const QChar q = c;
				++i;
				while (i < line.size()) {
					if (line.at(i) == '\\' && i + 1 < line.size()) i += 2;
					else if (line.at(i) == q) break;
					else ++i;
				}
				continue;
			}
			if (c == '{') {
				const bool isShadow = startsShadow || pendingShadowBrace;
				shadowBraceStack.push_back(isShadow);
				startsShadow = false;
				pendingShadowBrace = false;
			} else if (c == '}') {
				if (!shadowBraceStack.isEmpty()) shadowBraceStack.pop_back();
			}
		}
	}

	return changed ? lines.join('\n') : src;
}
#endif

QString escapeQmlString(const QString& str) {
	QString out;
	out.reserve(str.size() + 8);
	for (QChar ch: str) {
		const ushort u = ch.unicode();
		switch (u) {
		case '\\': out += QStringLiteral("\\\\"); break;
		case '"': out += QStringLiteral("\\\""); break;
		case '\n': out += QStringLiteral("\\n"); break;
		case '\r': out += QStringLiteral("\\r"); break;
		case '\t': out += QStringLiteral("\\t"); break;
		case '\b': out += QStringLiteral("\\b"); break;
		case '\f': out += QStringLiteral("\\f"); break;
		default:
			if (u < 0x20) {
				out += QStringLiteral("\\u%1").arg(u, 4, 16, QChar('0'));
			} else {
				out += ch;
			}
			break;
		}
	}
	return out;
}

bool isValidQmlPropertyKey(const QString& key) {
	if (key.isEmpty()) return false;
	const QChar first = key.at(0);
	// QML property names must begin with an ASCII lowercase letter or '_' (uppercase fails QML parser).
	if (!((first >= 'a' && first <= 'z') || first == '_')) return false;
	for (qsizetype i = 1; i < key.size(); ++i) {
		const QChar c = key.at(i);
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) {
			return false;
		}
	}
	static const QSet<QString> reserved {
	    QStringLiteral("id"),       QStringLiteral("property"), QStringLiteral("readonly"),
	    QStringLiteral("signal"),   QStringLiteral("function"), QStringLiteral("import"),
	    QStringLiteral("pragma"),   QStringLiteral("default"),  QStringLiteral("required"),
	    QStringLiteral("alias"),    QStringLiteral("var"),      QStringLiteral("int"),
	    QStringLiteral("bool"),     QStringLiteral("real"),     QStringLiteral("double"),
	    QStringLiteral("string"),   QStringLiteral("url"),      QStringLiteral("color"),
	    QStringLiteral("date"),     QStringLiteral("point"),    QStringLiteral("size"),
	    QStringLiteral("rect"),     QStringLiteral(" list"),    QStringLiteral("enum"),
	    QStringLiteral("return"),   QStringLiteral("class"),    QStringLiteral("const"),
	    QStringLiteral("let"),      QStringLiteral("true"),     QStringLiteral("false"),
	    QStringLiteral("null"),     QStringLiteral("if"),       QStringLiteral("else"),
	    QStringLiteral("for"),      QStringLiteral("while"),    QStringLiteral("switch"),
	    QStringLiteral("case"),     QStringLiteral("break"),    QStringLiteral("continue"),
	    QStringLiteral("new"),      QStringLiteral("delete"),   QStringLiteral("typeof"),
	    QStringLiteral("in"),       QStringLiteral("of"),       QStringLiteral("char"),
	};
	return !reserved.contains(key);
}

QString sanitizeQmlPropertyKey(const QString& key) {
	QString clean;
	clean.reserve(key.size() + 2);
	for (QChar c: key) {
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_') {
			clean.append(c);
		} else {
			clean.append('_');
		}
	}
	if (clean.isEmpty() || !((clean.at(0) >= 'a' && clean.at(0) <= 'z') || clean.at(0) == '_')) {
		clean.prepend('_');
	}
	if (!isValidQmlPropertyKey(clean)) clean.prepend('_');
	return clean;
}

void parseHeaderStatement(
    const QString& stmtIn,
    const QDir& rootPath,
    bool& singleton,
    QVector<QString>& imports
) {
	const auto stmt = stmtIn.trimmed();
	if (stmt.isEmpty()) return;

	if (stmt == QStringLiteral("pragma Singleton")) {
		singleton = true;
		return;
	}

	if (!stmt.startsWith(QStringLiteral("import")) || (stmt.size() > 6 && !stmt.at(6).isSpace() && stmt.at(6) != '"' && stmt.at(6) != '\'')) {
		return;
	}

	auto rest = stmt.sliced(6).trimmed();
	if (rest.isEmpty()) return;

	if (rest.startsWith('"') || rest.startsWith('\'')) {
		const QChar q = rest.at(0);
		const auto endQuot = rest.indexOf(q, 1);
		if (endQuot > 1) {
			imports.push_back(rest.sliced(1, endQuot - 1));
		}
		return;
	}

	// Module import: `import qs.foo.bar 1.0 as Foo`
	qsizetype endMod = 0;
	while (endMod < rest.size() && !rest.at(endMod).isSpace() && rest.at(endMod) != ';') {
		++endMod;
	}
	const auto mod = rest.sliced(0, endMod);
	if (mod.startsWith(QStringLiteral("qs."))) {
		const auto sub = mod.sliced(3);
		if (sub.isEmpty()) return;
		QString relPath;
		relPath.reserve(sub.size());
		for (QChar c: sub) {
			if (c == '.') relPath.append('/');
			else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_') {
				relPath.append(c);
			} else {
				qCWarning(logQmlScanner) << "Import line contains invalid characters:" << stmt;
				return;
			}
		}
		imports.append(rootPath.filePath(relPath));
	}
}

void collectQmlHeaderAndDynamicImports(
    const QString& text,
    const QDir& rootPath,
    bool& singleton,
    QVector<QString>& imports,
    QVector<QString>& dynamicQmlPaths
) {
	bool inHeader = true;
	QString currentStmt;
	const qsizetype n = text.size();
	qsizetype i = 0;

	auto flushStmt = [&]() {
		if (!currentStmt.isEmpty()) {
			if (inHeader) parseHeaderStatement(currentStmt, rootPath, singleton, imports);
			currentStmt.clear();
		}
	};

	while (i < n) {
		const QChar c = text.at(i);
		if (c == '/' && i + 1 < n && text.at(i + 1) == '/') {
			i += 2;
			while (i < n && text.at(i) != '\n') ++i;
			continue;
		}
		if (c == '/' && i + 1 < n && text.at(i + 1) == '*') {
			i += 2;
			while (i < n) {
				if (text.at(i) == '*' && i + 1 < n && text.at(i + 1) == '/') {
					i += 2;
					break;
				}
				++i;
			}
			if (inHeader) currentStmt.append(' ');
			continue;
		}
		if (c == '"' || c == '\'' || c == '`') {
			const QChar q = c;
			const qsizetype start = i;
			++i;
			QString lit;
			while (i < n) {
				if (text.at(i) == '\\' && i + 1 < n) {
					lit.append(text.at(i + 1));
					i += 2;
				} else if (text.at(i) == q) {
					++i;
					break;
				} else {
					lit.append(text.at(i++));
				}
			}
			if (inHeader && q != '`') {
				currentStmt.append(QStringView(text).sliced(start, i - start));
			} else if (q != '`' && lit.endsWith(QStringLiteral(".qml"), Qt::CaseInsensitive) && !lit.contains(QStringLiteral("://"))) {
				// Dynamic Loader / Qt.resolvedUrl("subdir/Card.qml") discovery
				auto clean = lit;
				if (clean.startsWith(QStringLiteral("root:"))) {
					clean = clean.sliced(5);
					if (clean.startsWith('/')) clean = clean.sliced(1);
					clean = QStringLiteral("root:/") % clean;
				}
				if (clean.contains('/') && !clean.startsWith('/')) {
					dynamicQmlPaths.push_back(clean);
				}
			}
			continue;
		}

		if (inHeader) {
			if (c == ';' || c == '\n' || c == '\r') {
				flushStmt();
			} else if (c == '{') {
				flushStmt();
				inHeader = false;
			} else {
				currentStmt.append(c);
			}
		}
		++i;
	}
	if (inHeader) flushStmt();
}

} // namespace

bool QmlScanner::readAndHashFile(const QString& path, QByteArray& data) {
	auto file = QFile(path);
	if (!file.open(QFile::ReadOnly)) return false;
	data = file.readAll();
	this->fileHashes.insert(path, QCryptographicHash::hash(data, QCryptographicHash::Md5));
	return true;
}

bool QmlScanner::hasFileContentChanged(const QString& path) const {
	auto it = this->fileHashes.constFind(path);
	if (it == this->fileHashes.constEnd()) return true;

	auto file = QFile(path);
	if (!file.open(QFile::ReadOnly)) return true;

	auto newHash = QCryptographicHash::hash(file.readAll(), QCryptographicHash::Md5);
	return newHash != it.value();
}

void QmlScanner::scanDir(const QDir& dir) {
	if (this->scannedDirs.contains(dir)) return;
	this->scannedDirs.push_back(dir);

	const auto& path = dir.path();

	qCDebug(logQmlScanner) << "Scanning directory" << path;

	struct Entry {
		QString name;
		bool singleton = false;
		bool internal = false;
	};

	bool seenQmldir = false;
	auto entries = QVector<Entry>();

	for (auto& name: dir.entryList(QDir::Files | QDir::NoDotAndDotDot)) {
		if (name == "qmldir") {
			qCDebug(
			    logQmlScanner
			) << "Found qmldir file, qmldir synthesization will be disabled for directory"
			  << path;
			seenQmldir = true;
		} else if (name.at(0).isUpper() && name.endsWith(".qml")) {
			auto& entry = entries.emplaceBack();

			if (this->scanQmlFile(dir.filePath(name), entry.singleton, entry.internal)) {
				entry.name = name;
			} else {
				entries.pop_back();
			}
		} else if (name.at(0).isUpper() && name.endsWith(".qml.json")) {
			if (this->scanQmlJson(dir.filePath(name))) {
				entries.push_back({
				    .name = name.first(name.length() - 5),
				    .singleton = true,
				});
			}
		}
	}

	if (!seenQmldir) {
		qCDebug(logQmlScanner) << "Synthesizing qmldir for directory" << path;

		QString qmldir;
		auto stream = QTextStream(&qmldir);

		// DS-PATCH: boundary-safe check so sibling folders (e.g. config-extra) don't match config.
		const auto rootStr = this->rootPath.path();
		if (path == rootStr || path.startsWith(rootStr + '/')) {
			auto end = path.sliced(rootStr.length());

			// verify we have a valid module name.
			for (auto& c: end) {
				if (c == '/') c = '.';
				else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
				         || c == '_')
				{
				} else {
					qCWarning(logQmlScanner) << "Module path contains invalid characters for a module name: "
					                         << path.sliced(rootStr.length());
					goto skipadd;
				}
			}

			stream << "module qs" << end << '\n';
		skipadd:;
		} else {
			qCWarning(logQmlScanner) << "Module path" << path << "is outside of the config folder.";
		}

		for (const auto& entry: entries) {
			if (entry.internal) stream << "internal ";
			if (entry.singleton) stream << "singleton ";
			stream << entry.name.sliced(0, entry.name.length() - 4) << " 1.0 " << entry.name << '\n';
		}

		qCDebug(logQmlScanner) << "Synthesized qmldir for" << path << qPrintable("\n" + qmldir);
		this->fileIntercepts.insert(QDir(path).filePath("qmldir"), qmldir);
	}
}

bool QmlScanner::preprocessSource(
    const QString& path,
    const QByteArray& rawData,
    QString& outText,
    bool& isOverridden
) {
	isOverridden = false;
	auto decoded = QString::fromUtf8(rawData);
	if (!decoded.isEmpty() && decoded.at(0) == QChar(0xFEFF)) {
		decoded.remove(0, 1);
		isOverridden = true;
	}

	struct IfScope {
		bool parentMasked = false;
		bool branchTaken = false;
		bool currentMasked = true;
		bool seenElse = false;
	};

	auto ifScopes = QVector<IfScope>();
	bool sourceMasked = false;
	int lineNum = 0;
	LexMode lexMode = LexMode::Normal;
	outText.clear();
	outText.reserve(decoded.size() + 64);

	auto& pragmaEngine = *QmlScanner::preprocEngine();
	auto postError = [&, this](QString error) {
		this->scanErrors.append({.file = path, .message = std::move(error), .line = lineNum});
	};

	auto evalCond = [&](const QString& code, const char* kw) -> bool {
		auto value = pragmaEngine.evaluate(code, path, lineNum);
		if (value.isError()) {
			postError(QString("Evaluating %1: %2").arg(kw, value.toString()));
			return false;
		}
		if (!value.isBool()) {
			postError(QString("%1 expression \"%2\" is not a boolean").arg(kw, value.toString()));
			return false;
		}
		return value.toBool();
	};

	QTextStream stream(&decoded, QIODevice::ReadOnly);
	while (!stream.atEnd()) {
		++lineNum;
		const auto rawLine = stream.readLine();
		const auto line = rawLine.trimmed();
		bool isDirective = false;

		if (lexMode == LexMode::Normal) {
			if (line.startsWith(QStringLiteral("//@ if "))) {
				isDirective = true;
				const bool parentMasked = !ifScopes.isEmpty() && ifScopes.last().currentMasked;
				bool cond = false;
				if (!parentMasked) {
					cond = evalCond(line.sliced(7), "if");
				}
				const bool mask = parentMasked || !cond;
				ifScopes.push_back({
				    .parentMasked = parentMasked,
				    .branchTaken = parentMasked || cond,
				    .currentMasked = mask,
				    .seenElse = false,
				});
				if (mask) isOverridden = true;
				sourceMasked = mask;
			} else if (line.startsWith(QStringLiteral("//@ elif "))) {
				isDirective = true;
				if (ifScopes.isEmpty() || ifScopes.last().seenElse) {
					postError("elif without matching if");
				} else {
					auto& top = ifScopes.last();
					if (top.parentMasked || top.branchTaken) {
						top.currentMasked = true;
					} else {
						const bool cond = evalCond(line.sliced(9), "elif");
						top.branchTaken = cond;
						top.currentMasked = !cond;
					}
					isOverridden = true;
					sourceMasked = top.currentMasked;
				}
			} else if (line == QStringLiteral("//@ else") || line.startsWith(QStringLiteral("//@ else "))) {
				isDirective = true;
				if (ifScopes.isEmpty() || ifScopes.last().seenElse) {
					postError("else without matching if");
				} else {
					auto& top = ifScopes.last();
					top.seenElse = true;
					top.currentMasked = top.parentMasked || top.branchTaken;
					top.branchTaken = true;
					isOverridden = true;
					sourceMasked = top.currentMasked;
				}
			} else if (line == QStringLiteral("//@ endif") || line.startsWith(QStringLiteral("//@ endif "))) {
				isDirective = true;
				if (ifScopes.isEmpty()) {
					postError("endif without matching if");
				} else {
					ifScopes.pop_back();
					sourceMasked = ifScopes.isEmpty() ? false : ifScopes.last().currentMasked;
				}
			}
		}

		if (!isDirective && !sourceMasked) {
			advanceLineLexMode(rawLine, lexMode);
		}

		if (!isDirective && sourceMasked) {
			outText.append(QStringLiteral("// MASKED: ") % rawLine % '\n');
		} else {
			outText.append(rawLine % '\n');
		}
	}

	if (!ifScopes.isEmpty()) {
		postError("unclosed preprocessor if block");
	}

	if (path.endsWith(QStringLiteral(".qml"), Qt::CaseInsensitive)) {
		bool compatChanged = false;
		outText = rewriteIdCharIdentifier(outText, compatChanged);
#if QT_VERSION < QT_VERSION_CHECK(6, 11, 0)
		bool rsChanged = false;
		outText = rewriteRectangularShadowRadii(outText, rsChanged);
		compatChanged = compatChanged || rsChanged;
#endif
		if (compatChanged) isOverridden = true;
	}

	return true;
}

void QmlScanner::scanJsFile(const QString& path) {
	if (this->scannedFiles.contains(path)) return;
	this->scannedFiles.push_back(path);

	QByteArray jsData;
	if (!this->readAndHashFile(path, jsData)) return;

	QString outText;
	bool isOverridden = false;
	this->preprocessSource(path, jsData, outText, isOverridden);
	if (isOverridden) {
		this->fileIntercepts.insert(path, outText);
	}

	QVector<QString> imports;
	static const QRegularExpression qtJsImportRe(
	    R"RE(^\s*\.import\s+(?:"([^"]+)"|'([^']+)'|(qs\.[\w.]+)))RE",
	    QRegularExpression::MultilineOption
	);
	static const QRegularExpression esmImportRe(
	    R"RE(\b(?:import|export)\b[^;\n]*?\bfrom\s*(?:"([^"]+)"|'([^']+)')|\bimport\s*(?:"([^"]+)"|'([^']+)'))RE"
	);

	auto m1 = qtJsImportRe.globalMatch(outText);
	while (m1.hasNext()) {
		auto m = m1.next();
		if (!m.captured(1).isEmpty()) imports.push_back(m.captured(1));
		else if (!m.captured(2).isEmpty()) imports.push_back(m.captured(2));
		else if (!m.captured(3).isEmpty()) {
			auto sub = m.captured(3).sliced(3).replace('.', '/');
			if (!sub.isEmpty()) imports.push_back(this->rootPath.filePath(sub));
		}
	}
	auto m2 = esmImportRe.globalMatch(outText);
	while (m2.hasNext()) {
		auto m = m2.next();
		for (int cap = 1; cap <= 4; ++cap) {
			if (!m.captured(cap).isEmpty()) imports.push_back(m.captured(cap));
		}
	}

	if (!imports.isEmpty()) {
		this->processDiscoveredImports(QDir(QFileInfo(path).absolutePath()), path, imports, {});
	}
}

void QmlScanner::processDiscoveredImports(
    const QDir& currentdir,
    const QString& sourceFile,
    const QVector<QString>& imports,
    const QVector<QString>& dynamicQmlPaths
) {
	auto resolveImportPath = [&](const QString& import) -> QString {
		if (import.startsWith(QStringLiteral("root:"))) {
			auto rel = import.sliced(5);
			if (rel.startsWith('/')) rel = rel.sliced(1);
			return this->rootPath.filePath(rel);
		}
		if (QFileInfo(import).isAbsolute()) return import;
		return currentdir.filePath(import);
	};

	for (const auto& import: imports) {
		const auto ipath = resolveImportPath(import);
		const auto pathInfo = QFileInfo(ipath);
		const auto cpath = pathInfo.absoluteFilePath();

		if (!pathInfo.exists()) {
			qCWarning(logQmlScanner) << "Ignoring unresolvable import" << ipath << "from" << sourceFile;
			continue;
		}

		// DS-PATCH: check JS/MJS/QML file imports BEFORE isDir() (upstream had unreachable .js code after !isDir()).
		if (pathInfo.isFile()) {
			if (cpath.endsWith(QStringLiteral(".js"), Qt::CaseInsensitive)
			    || cpath.endsWith(QStringLiteral(".mjs"), Qt::CaseInsensitive))
			{
				this->scanJsFile(cpath);
			} else if (cpath.endsWith(QStringLiteral(".qml"), Qt::CaseInsensitive)) {
				this->scanDir(QDir(pathInfo.absolutePath()));
			} else {
				qCDebug(logQmlScanner) << "Ignoring non-directory import" << ipath << "from" << sourceFile;
			}
			continue;
		}

		if (pathInfo.isDir()) {
			this->scanDir(QDir(cpath));
		}
	}

	const auto rootStr = this->rootPath.path();
	for (const auto& dynPath: dynamicQmlPaths) {
		const auto resolved = resolveImportPath(dynPath);
		const auto info = QFileInfo(resolved);
		const auto dirPath = info.isDir() ? info.absoluteFilePath() : info.absolutePath();
		if (QFileInfo(dirPath).isDir() && (dirPath == rootStr || dirPath.startsWith(rootStr + '/'))) {
			this->scanDir(QDir(dirPath));
		}
	}
}

bool QmlScanner::scanQmlFile(const QString& path, bool& singleton, bool& internal) {
	if (this->scannedFiles.contains(path)) return false;
	this->scannedFiles.push_back(path);

	qCDebug(logQmlScanner) << "Scanning qml file" << path;

	QByteArray fileData;
	if (!this->readAndHashFile(path, fileData)) {
		qCWarning(logQmlScanner) << "Failed to open file" << path;
		return false;
	}

	QString overrideText;
	bool isOverridden = false;
	this->preprocessSource(path, fileData, overrideText, isOverridden);

	// Check `//@ pragma Internal` on unmasked lines before stripping comments.
	QTextStream checkStream(&overrideText, QIODevice::ReadOnly);
	while (!checkStream.atEnd()) {
		const auto trimmed = checkStream.readLine().trimmed();
		if (trimmed == QStringLiteral("//@ pragma Internal")) {
			internal = true;
			break;
		}
		if (trimmed.contains('{') && !trimmed.startsWith(QStringLiteral("//"))) break;
	}

	QVector<QString> imports;
	QVector<QString> dynamicQmlPaths;
	collectQmlHeaderAndDynamicImports(overrideText, this->rootPath, singleton, imports, dynamicQmlPaths);

	if (isOverridden) {
		this->fileIntercepts.insert(path, overrideText);
	}

	if (logQmlScanner().isDebugEnabled() && !imports.isEmpty()) {
		qCDebug(logQmlScanner) << "Found imports" << imports;
	}

	auto currentdir = QDir(QFileInfo(path).absolutePath());

	// the root can never be a singleton so it doesn't matter if we skip it
	this->scanDir(currentdir);
	this->processDiscoveredImports(currentdir, path, imports, dynamicQmlPaths);

	return true;
}

void QmlScanner::scanQmlRoot(const QString& path) {
	bool singleton = false;
	bool internal = false;
	this->scanQmlFile(path, singleton, internal);
}

bool QmlScanner::scanQmlJson(const QString& path) {
	qCDebug(logQmlScanner) << "Scanning qml.json file" << path;

	QByteArray data;
	if (!this->readAndHashFile(path, data)) {
		qCWarning(logQmlScanner) << "Failed to open file" << path;
		return false;
	}

	// Importing this makes CI builds fail for some reason.
	QJsonParseError error; // NOLINT (misc-include-cleaner)
	auto json = QJsonDocument::fromJson(data, &error);

	if (error.error != QJsonParseError::NoError) {
		qCCritical(logQmlScanner).nospace()
		    << "Failed to parse qml.json file at " << path << ": " << error.errorString();
		return false;
	}

	const QString body =
	    "pragma Singleton\nimport QtQuick as Q\n\n" % QmlScanner::jsonToQml(json.object()).second;

	qCDebug(logQmlScanner) << "Synthesized qml file for" << path << qPrintable("\n" + body);

	this->fileIntercepts.insert(path.first(path.length() - 5), body);
	this->scannedFiles.push_back(path);
	return true;
}

QPair<QString, QString> QmlScanner::jsonToQml(const QJsonValue& value, int indent) {
	if (value.isObject()) {
		const auto object = value.toObject();

		// DS-PATCH: nested objects with non-identifier keys (e.g. "kebab-key", "0numeric") cannot be
		// QML QtObject property declarations; emit a JS object literal (`var`) so bracket access works.
		if (indent > 0) {
			for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
				if (!isValidQmlPropertyKey(it.key())) {
					const auto compact = QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
					return qMakePair(QStringLiteral("var"), '(' % compact % ')');
				}
			}
		}

		QString accum = "Q.QtObject {\n";
		for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
			const auto propKey = isValidQmlPropertyKey(it.key()) ? it.key() : sanitizeQmlPropertyKey(it.key());
			auto [type, repr] = QmlScanner::jsonToQml(it.value(), indent + 2);
			accum += QString(' ').repeated(indent + 2) % "readonly property " % type % ' ' % propKey % ": "
			       % repr % ";\n";
		}

		accum += QString(' ').repeated(indent) % '}';
		return qMakePair(QStringLiteral("Q.QtObject"), accum);
	} else if (value.isArray()) {
		return qMakePair(
		    QStringLiteral("var"),
		    QString::fromUtf8(QJsonDocument(value.toArray()).toJson(QJsonDocument::Compact))
		);
	} else if (value.isString()) {
		const auto& str = value.toString();

		if (str.startsWith('#') && (str.length() == 4 || str.length() == 7 || str.length() == 9)) {
			for (auto c: str.sliced(1)) {
				if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
					goto noncolor;
				}
			}

			return qMakePair(QStringLiteral("Q.color"), '"' % str % '"');
		}

	noncolor:
		return qMakePair(QStringLiteral("string"), '"' % escapeQmlString(str) % '"');
	} else if (value.isDouble()) {
		const auto num = value.toDouble();
		double whole = 0;
		if (std::isfinite(num) && std::modf(num, &whole) == 0.0
		    && whole >= static_cast<double>(std::numeric_limits<int>::min())
		    && whole <= static_cast<double>(std::numeric_limits<int>::max()))
		{
			return qMakePair(QStringLiteral("int"), QString::number(static_cast<int>(whole)));
		} else {
			return qMakePair(QStringLiteral("real"), QString::number(num, 'g', 17));
		}
	} else if (value.isBool()) {
		return qMakePair(QStringLiteral("bool"), value.toBool() ? "true" : "false");
	} else {
		return qMakePair(QStringLiteral("var"), "null");
	}
}

QJSEngine* QmlScanner::preprocEngine() {
	static auto* engine = [] {
		auto* engine = new QJSEngine();
		engine->globalObject().setPrototype(engine->newQObject(new qs::scan::env::PreprocEnv()));
		return engine;
	}();

	return engine;
}
