// --check <configDir> [--json <out.json>]: static diagnostics (no engine). Scans every .qml/.js/.mjs
// file for module imports, known Quickshell types and Process/execDetached commands, rates them
// with the capability table (src/capabilities.json, compiled in as :/qmlhost/capabilities.json)
// and prints a text report. Exit 0 = clean, 1 = problems found (still usable), 2 = bad args.
#include <algorithm>

#include <qdir.h>
#include <qdiriterator.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qjsonarray.h>
#include <qjsondocument.h>
#include <qjsonobject.h>
#include <qmap.h>
#include <qprocess.h>
#include <qregularexpression.h>
#include <qset.h>

#include "hostcommon.hpp"
#include "launch.hpp"
#include "commands/commands.hpp"
#include "win/process_win.hpp"

namespace qmlhost {

namespace {

struct Tally {
	QString support;
	QString note;
	int count = 0;
	QSet<QString> files;
};

QJsonObject loadCapabilities() {
	QFile f(":/qmlhost/capabilities.json");
	if (!f.open(QFile::ReadOnly)) return {};
	return QJsonDocument::fromJson(f.readAll()).object();
}

QJsonArray sortedFiles(const QSet<QString>& files) {
	auto list = QStringList(files.begin(), files.end());
	list.sort(Qt::CaseInsensitive);
	QJsonArray arr;
	for (const auto& f: list) arr.append(f);
	return arr;
}

// State-machine comment stripper: removes `//...` and `/*...*/` outside `"..."`, `'...'`, and `` `...` ``
// while keeping string literals (including `"/*"` or `"//"`) and line breaks intact.
QString stripComments(const QString& src) {
	QString out;
	out.reserve(src.size());
	const qsizetype n = src.size();
	qsizetype i = 0;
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
				if (src.at(i) == '\n') out.append('\n');
				++i;
			}
			out.append(' ');
			continue;
		}
		if (c == '"' || c == '\'' || c == '`') {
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
			continue;
		}
		out.append(c);
		++i;
	}
	return out;
}

QString unescapeJsLiteral(const QString& raw) {
	QString out;
	out.reserve(raw.size());
	for (qsizetype i = 0; i < raw.size(); ++i) {
		const QChar c = raw.at(i);
		if (c == '\\' && i + 1 < raw.size()) {
			const QChar next = raw.at(++i);
			switch (next.unicode()) {
			case 'n': out.append('\n'); break;
			case 'r': out.append('\r'); break;
			case 't': out.append('\t'); break;
			case '\\': out.append('\\'); break;
			case '"': out.append('"'); break;
			case '\'': out.append('\''); break;
			case '`': out.append('`'); break;
			default: out.append(next); break;
			}
		} else {
			out.append(c);
		}
	}
	return out;
}

// Extracts leading string literal arguments from `[ "a", 'b', `c`, ... ]` starting at `[`,
// stopping at `]` or at the first non-string-literal element (e.g. a variable expression).
QStringList parseStringArrayPrefix(const QString& text, qsizetype openBracketIdx) {
	QStringList items;
	const qsizetype n = text.size();
	qsizetype i = openBracketIdx + 1;
	while (i < n) {
		while (i < n && text.at(i).isSpace()) ++i;
		if (i >= n || text.at(i) == ']') break;
		const QChar q = text.at(i);
		if (q != '"' && q != '\'' && q != '`') break;
		++i;
		QString raw;
		bool closed = false;
		while (i < n) {
			if (text.at(i) == '\\' && i + 1 < n) {
				raw.append(text.at(i));
				raw.append(text.at(i + 1));
				i += 2;
			} else if (text.at(i) == q) {
				++i;
				closed = true;
				break;
			} else {
				raw.append(text.at(i++));
			}
		}
		if (!closed) break;
		items.append(unescapeJsLiteral(raw));
		while (i < n && text.at(i).isSpace()) ++i;
		if (i < n && text.at(i) == ',') ++i;
		else break;
	}
	return items;
}

QVector<QStringList> extractCommandArrays(const QString& strippedText) {
	QVector<QStringList> results;
	static const QRegularExpression prefixRe(
	    R"RE((?:\bcommand\s*:\s*|\bexecDetached\s*\(\s*(?:\{\s*command\s*:\s*)?|\bexec\s*\(\s*(?:\{\s*command\s*:\s*)?)\[)RE"
	);
	auto it = prefixRe.globalMatch(strippedText);
	while (it.hasNext()) {
		const auto m = it.next();
		const qsizetype bracketPos = m.capturedEnd() - 1;
		auto arr = parseStringArrayPrefix(strippedText, bracketPos);
		if (!arr.isEmpty()) results.push_back(std::move(arr));
	}
	return results;
}

struct ParsedQmlImports {
	QStringList modules;
	QStringList quotedPaths;
};

ParsedQmlImports extractQmlHeaderImports(const QString& strippedText) {
	ParsedQmlImports out;
	const qsizetype n = strippedText.size();
	qsizetype i = 0;
	QString stmt;

	auto flush = [&]() {
		const auto s = stmt.trimmed();
		stmt.clear();
		if (!s.startsWith(QStringLiteral("import"))
		    || (s.size() > 6 && !s.at(6).isSpace() && s.at(6) != '"' && s.at(6) != '\''))
		{
			return;
		}
		const auto rest = s.sliced(6).trimmed();
		if (rest.isEmpty()) return;
		if (rest.startsWith('"') || rest.startsWith('\'')) {
			const QChar q = rest.at(0);
			const auto endQ = rest.indexOf(q, 1);
			if (endQ > 1) out.quotedPaths.append(rest.sliced(1, endQ - 1));
			return;
		}
		static const QRegularExpression modRe(R"(^([A-Za-z_][\w.]*))");
		const auto m = modRe.match(rest);
		if (m.hasMatch()) out.modules.append(m.captured(1));
	};

	while (i < n) {
		const QChar c = strippedText.at(i);
		if (c == '"' || c == '\'' || c == '`') {
			const QChar q = c;
			stmt.append(strippedText.at(i++));
			while (i < n) {
				if (strippedText.at(i) == '\\' && i + 1 < n) {
					stmt.append(strippedText.at(i));
					stmt.append(strippedText.at(i + 1));
					i += 2;
				} else if (strippedText.at(i) == q) {
					stmt.append(strippedText.at(i++));
					break;
				} else {
					stmt.append(strippedText.at(i++));
				}
			}
			continue;
		}
		if (c == ';' || c == '\n' || c == '\r') {
			flush();
		} else if (c == '{') {
			flush();
			break;
		} else {
			stmt.append(c);
		}
		++i;
	}
	flush();
	return out;
}

} // namespace

int runCheck(const QStringList& args) {
	if (args.isEmpty() || args.first().startsWith("--")) {
		printErr("usage: QmlHost --check <configDir> [--json <out.json>]");
		return ExitBadArgs;
	}
	auto dir = normPath(args.first());
	auto jsonOut = argValue(args, "--json");
	if (!QFileInfo(dir).isDir()) {
		printErr("QmlHost --check: not a directory: " + QDir::toNativeSeparators(dir));
		return ExitBadArgs;
	}

	// Accept a CONTRACT shell folder as well (config\ holds the QML).
	QString homeBin;
	if (QFileInfo(dir + "/shell.json").isFile() && QFileInfo(dir + "/config").isDir()) {
		homeBin = dir + "/home/bin";
		dir += "/config";
	} else if (QFileInfo(dir + "/../shell.json").isFile()) {
		homeBin = normPath(dir + "/../home/bin");
	}

	// Apply per-shell compat overlays idempotently on imported shell copies before static checking.
	if (!homeBin.isEmpty()) {
		applyCompatOverlays(dir);
		writeQmllsTooling(dir, QFileInfo(homeBin).absolutePath() + "/.cache/qmlls");
	}

	auto caps = loadCapabilities();
	auto modules = caps["modules"].toObject();
	auto prefixes = caps["modulePrefixes"].toArray();
	auto types = caps["types"].toObject();
	auto bashCmds = caps["commands"].toObject()["bash"].toArray().toVariantList();

	QMap<QString, Tally> importTally;
	QMap<QString, Tally> typeTally;
	QMap<QString, Tally> cmdTally;
	QMap<QString, QPair<QString, QString>> localImportRating; // quoted import key -> (support, note)
	int qmlFiles = 0;

	QHash<QString, QRegularExpression> typeRes;
	for (auto it = types.begin(); it != types.end(); ++it) {
		// Match `Type {`, `Alias.Type {`, `Type.prop`, `Type.EnumVal`, or `property Type x`.
		typeRes.insert(
		    it.key(),
		    QRegularExpression(
		        "(?:(?<![\\w.])|(?:\\b[A-Za-z_]\\w*\\.))"
		        + QRegularExpression::escape(it.key())
		        + R"((?:\s*\{|\.[A-Za-z_]|\s+[a-z_]\w*\s*[:;]))"
		    )
		);
	}

	auto env = QProcessEnvironment::systemEnvironment();
	auto rateCommand = [&](const QString& cmdIn) -> QPair<QString, QString> {
		auto cmd = cmdIn.trimmed();
		if (cmd.startsWith("/usr/bin/env ")) cmd = cmd.sliced(13).trimmed();
		auto base = QFileInfo(cmd).fileName();
		if (base.isEmpty()) return {"missing", "empty command"};
		if (bashCmds.contains(base)) {
			if (!commands::gitBash().isEmpty()) return {"bash", "runs through Git for Windows bash (shim dir first on PATH)"};
			return {"shim", "no Git bash: QmlHost's built-in shell runs simple one-liners"};
		}
		auto kind = commands::classifyCommand(base);
		if (const auto* e = commands::find(base)) {
			if (kind == "bash") return {"bash", "Git usr\\bin (" + e->note + ")"};
			return {"shim", "QmlHost handler: " + e->note};
		}
		if (kind == "bash") return {"bash", "Git for Windows usr\\bin"};
		if (!homeBin.isEmpty()) {
			for (const auto& ext: {"", ".exe", ".cmd", ".bat", ".ps1"}) {
				if (QFileInfo(homeBin + "/" + base + ext).isFile()) return {"shim", "home\\bin shim"};
			}
		}
		auto found = process::findExecutable(base, env);
		if (!found.isEmpty()) return {"shim", "found on PATH: " + QDir::toNativeSeparators(found)};
		return {"missing", "not found on Windows"};
	};
	QStringList shellProblems;

	QDirIterator it(dir, {"*.qml", "*.js", "*.mjs"}, QDir::Files, QDirIterator::Subdirectories);
	while (it.hasNext()) {
		auto path = it.next();
		auto rel = relativePath(dir, path);
		if (rel.startsWith(".git/") || rel.contains("/.git/")) continue;
		const bool isQml = path.endsWith(".qml", Qt::CaseInsensitive);
		if (isQml) qmlFiles++;

		QFile f(path);
		if (!f.open(QFile::ReadOnly | QFile::Text)) continue;
		auto rawText = QString::fromUtf8(f.readAll());
		if (!rawText.isEmpty() && rawText.at(0) == QChar(0xFEFF)) rawText.remove(0, 1);
		auto text = stripComments(rawText);

		if (isQml) {
			const auto parsedImports = extractQmlHeaderImports(text);
			for (const auto& mod: parsedImports.modules) {
				auto& t = importTally[mod];
				t.count++;
				t.files.insert(rel);
			}
			const QDir fileDir(QFileInfo(path).absolutePath());
			for (const auto& qimp: parsedImports.quotedPaths) {
				QString resolved;
				if (qimp.startsWith("root:")) {
					auto sub = qimp.sliced(5);
					if (sub.startsWith('/')) sub = sub.sliced(1);
					resolved = dir + "/" + sub;
				} else {
					resolved = fileDir.filePath(qimp);
				}
				const bool ok = QFileInfo::exists(resolved);
				if (!ok) {
					const QString key = QStringLiteral("\"") + qimp + QStringLiteral("\"");
					auto& t = importTally[key];
					t.count++;
					t.files.insert(rel);
					localImportRating.insert(key, {"missing", "local import not found: " + qimp});
				}
			}

			for (auto tr = typeRes.begin(); tr != typeRes.end(); ++tr) {
				auto tm = tr.value().globalMatch(text);
				int n = 0;
				while (tm.hasNext()) {
					tm.next();
					n++;
				}
				if (n > 0) {
					auto& t = typeTally[tr.key()];
					t.count += n;
					t.files.insert(rel);
				}
			}
		}

		for (auto argv: extractCommandArrays(text)) {
			if (argv.isEmpty()) continue;

			// Unwrap `/usr/bin/env [-S] [VAR=val ...] <cmd> ...` so the real command is rated.
			auto firstBase = QFileInfo(argv.first()).fileName();
			if (firstBase == "env") {
				int idx = 1;
				while (idx < argv.size()) {
					const auto& a = argv.at(idx);
					if (a == "-S" || a == "--split-string" || a == "-i" || a == "--ignore-environment") {
						++idx;
					} else if (a.contains('=') && !a.startsWith('-')) {
						++idx;
					} else {
						break;
					}
				}
				if (idx < argv.size()) {
					argv = argv.mid(idx);
					firstBase = QFileInfo(argv.first()).fileName();
				} else {
					continue;
				}
			}

			QStringList found {argv.first()};
			static const QStringList shells {"sh", "bash", "zsh", "fish", "dash"};
			if (shells.contains(firstBase) && argv.size() >= 3
			    && (argv.at(1) == "-c" || argv.at(1) == "-lc" || argv.at(1) == "-ic"))
			{
				const auto script = argv.at(2);
				if (!script.trimmed().isEmpty()) {
					for (const auto& inner: commands::commandsInShellString(script)) {
						if (QRegularExpression(R"(^[\w.+-]+$)").match(inner).hasMatch()) found.append(inner);
					}
					if (commands::gitBash().isEmpty()) {
						auto why = commands::minishUnsupported(script);
						if (!why.isEmpty()) shellProblems << rel + ": " + why + ": " + script.trimmed().left(100);
					}
				}
			}

			for (const auto& c: found) {
				static const QSet<QString> builtins {
				    "cd", "command", "export", "exec", "eval", "source", "set",
				    "if", "for", "while", "true", "false", "[", ".", "echo", "printf", "read", "test"
				};
				if (c.isEmpty() || c.contains('$') || c.contains('{') || builtins.contains(c)) continue;
				auto& t = cmdTally[c];
				t.count++;
				t.files.insert(rel);
			}
		}
	}

	// ---- rate ------------------------------------------------------------------------
	QMap<QString, int> summary {{"supported", 0}, {"partial", 0}, {"stub", 0}, {"missing", 0}};
	bool problems = false;

	QJsonArray importsJson;
	for (auto i = importTally.begin(); i != importTally.end(); ++i) {
		const auto& mod = i.key();
		QString support;
		QString note;
		if (localImportRating.contains(mod)) {
			support = localImportRating[mod].first;
			note = localImportRating[mod].second;
		} else if (mod == "qs" || mod.startsWith("qs.")) {
			auto sub = mod == "qs" ? QString() : mod.sliced(3).replace('.', '/');
			auto exists = QFileInfo(sub.isEmpty() ? dir : dir + "/" + sub).isDir();
			support = exists ? "supported" : "missing";
			note = exists ? "local module (qs.* maps to the config folder)" : "folder not found: " + sub;
		} else if (modules.contains(mod)) {
			auto o = modules[mod].toObject();
			support = o["support"].toString();
			note = o["note"].toString();
		} else {
			support = "missing";
			note = "unknown module";
			for (const auto& p: prefixes) {
				auto po = p.toObject();
				if (mod.startsWith(po["prefix"].toString())) {
					support = po["support"].toString();
					note = po["note"].toString();
					break;
				}
			}
		}
		i->support = support;
		summary[support]++;
		if (support == "missing" || support == "stub") problems = true;
		QJsonObject o {{"module", mod}, {"support", support}, {"count", i->count}, {"note", note}};
		importsJson.append(o);
	}

	QJsonArray typesJson;
	for (auto i = typeTally.begin(); i != typeTally.end(); ++i) {
		auto o = types[i.key()].toObject();
		auto support = o["support"].toString();
		i->support = support;
		summary[support]++;
		if (support == "missing" || support == "stub") problems = true;
		typesJson.append(QJsonObject {
		    {"name", i.key()},
		    {"support", support},
		    {"count", i->count},
		    {"files", sortedFiles(i->files)},
		    {"note", o["note"].toString()},
		});
	}

	QJsonArray cmdsJson;
	for (auto i = cmdTally.begin(); i != cmdTally.end(); ++i) {
		auto [support, note] = rateCommand(i.key());
		i->support = support;
		i->note = note;
		if (support == "missing") {
			problems = true;
			summary["missing"]++;
		}
		cmdsJson.append(QJsonObject {
		    {"command", i.key()},
		    {"support", support},
		    {"count", i->count},
		    {"files", sortedFiles(i->files)},
		    {"note", note},
		});
	}

	QJsonObject root {
	    {"version", 1},
	    {"configDir", QDir::toNativeSeparators(dir)},
	    {"qmlFiles", qmlFiles},
	    {"imports", importsJson},
	    {"types", typesJson},
	    {"commands", cmdsJson},
	    {"shellProblems", QJsonArray::fromStringList(shellProblems)},
	    {"summary", QJsonObject {
	        {"supported", summary["supported"]},
	        {"partial", summary["partial"]},
	        {"stub", summary["stub"]},
	        {"missing", summary["missing"]},
	    }},
	};

	// ---- text report -------------------------------------------------------------------
	printOut(QString("QmlHost check: %1 (%2 QML files)").arg(QDir::toNativeSeparators(dir)).arg(qmlFiles));
	printOut("Imports:");
	for (auto i = importTally.begin(); i != importTally.end(); ++i) {
		if (i.key().startsWith("qs.") && i->support == "supported") continue;
		printOut(QString("  %1 %2 (%3)").arg(i->support, -9).arg(i.key()).arg(i->count));
	}
	printOut("Types:");
	for (auto i = typeTally.begin(); i != typeTally.end(); ++i) {
		if (i->support == "supported") continue;
		printOut(QString("  %1 %2 (%3)").arg(i->support, -9).arg(i.key()).arg(i->count));
	}
	printOut("Commands:");
	for (auto i = cmdTally.begin(); i != cmdTally.end(); ++i) {
		printOut(QString("  %1 %2 (%3)").arg(i->support, -9).arg(i.key()).arg(i->count));
	}
	if (!shellProblems.isEmpty()) {
		printOut("Shell strings the built-in interpreter cannot run (no Git bash):");
		for (const auto& l: shellProblems) printOut("  " + l);
	}
	printOut(QString("Summary: %1 supported, %2 partial, %3 stub, %4 missing")
	             .arg(summary["supported"])
	             .arg(summary["partial"])
	             .arg(summary["stub"])
	             .arg(summary["missing"]));

	if (!jsonOut.isEmpty()) {
		if (!writeJson(jsonOut, QJsonDocument(root))) {
			printErr("QmlHost --check: could not write " + QDir::toNativeSeparators(jsonOut));
			return ExitBadArgs;
		}
	}
	return problems ? ExitProblems : ExitOk;
}

} // namespace qmlhost
