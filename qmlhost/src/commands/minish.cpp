// minish: the built-in interpreter for `bash -c` one-liners when Git for Windows is absent.
//
// Supported: lists with ; && || and newlines, pipes |, background & (run synchronously),
// 'single' / "double" quotes and backslash escapes, $VAR ${VAR} $? $HOME, $(cmd) and `cmd`
// substitution, VAR=value (alone or as a command prefix), redirections > >> < 2> 2>&1 &> (and
// /dev/null), and the builtins echo, printf, test / [ ], true, false, :, cd, export, exit,
// command -v, sleep. Everything else is an external command (exec callback): our handlers or a
// Windows executable.
// Not supported (minishUnsupported() says why): if/for/while/case/functions, ( subshells ),
// here-documents, process substitution, globbing, arithmetic $(( )).
#include <qcoreapplication.h>
#include <qdir.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qhash.h>
#include <qregularexpression.h>
#include <qthread.h>

#include "commands.hpp"

namespace qmlhost::commands {

namespace {

struct Redir {
	int fd = 1;       // 0, 1, 2
	QString target;   // path, or "&1" / "&2"
	bool append = false;
};

struct Command {
	QList<QPair<QString, QString>> assigns;
	QStringList argv;
	QList<Redir> redirs;
};

struct Pipeline {
	QList<Command> cmds;
	QString op; // operator that FOLLOWS: ";", "&&", "||", "&", ""
};

class Shell {
public:
	Shell(const Exec& exec, const QProcessEnvironment& env): exec(exec) {
		for (const auto& k: env.keys()) this->vars.insert(k, env.value(k));
	}

	Result runScript(const QString& script, const QByteArray& input) {
		QList<Pipeline> list;
		QString error;
		if (!this->parse(script, list, error)) {
			Result r;
			r.code = 2;
			r.err = ("sh: " + error + "\n").toUtf8();
			return r;
		}
		Result total;
		int last = 0;
		for (int i = 0; i < list.size(); i++) {
			// POSIX: `a && b` runs b only when a succeeded, `a || b` only when it failed; a skipped
			// pipeline keeps the previous status, so chains like `a && b || c` behave.
			auto prev = i > 0 ? list[i - 1].op : QString();
			if ((prev == "&&" && last != 0) || (prev == "||" && last == 0)) continue;
			auto r = this->runPipeline(list[i], i == 0 ? input : QByteArray());
			total.out += r.out;
			total.err += r.err;
			last = r.code;
			this->vars.insert("?", QString::number(last));
			if (this->exited) break;
		}
		total.code = this->exited ? this->exitCode : last;
		return total;
	}

private:
	Exec exec;
	QHash<QString, QString> vars;
	bool exited = false;
	int exitCode = 0;

	// ---- lexer / parser ----------------------------------------------------------------------
	bool parse(const QString& s, QList<Pipeline>& out, QString& error) {
		Pipeline pl;
		Command cmd;
		QString word;
		bool hasWord = false;
		auto endWord = [&] {
			if (!hasWord) return;
			if (cmd.argv.isEmpty() && cmd.redirs.isEmpty()) {
				static const QRegularExpression assign(R"(^([A-Za-z_][A-Za-z0-9_]*)=(.*)$)", QRegularExpression::DotMatchesEverythingOption);
				auto m = assign.match(word);
				if (m.hasMatch() && !word.startsWith('\x01')) {
					cmd.assigns.append({m.captured(1), m.captured(2)});
					word.clear();
					hasWord = false;
					return;
				}
			}
			cmd.argv.append(word);
			word.clear();
			hasWord = false;
		};
		auto endCmd = [&] {
			endWord();
			if (!cmd.argv.isEmpty() || !cmd.assigns.isEmpty() || !cmd.redirs.isEmpty()) pl.cmds.append(cmd);
			cmd = Command();
		};
		auto endPipeline = [&](const QString& op) {
			endCmd();
			pl.op = op;
			if (!pl.cmds.isEmpty()) out.append(pl);
			else if (op == "&&" || op == "||" || op == "|") {
				error = "syntax error near '" + op + "'";
				return false;
			}
			pl = Pipeline();
			return true;
		};

		for (int i = 0; i < s.size(); i++) {
			auto ch = s[i];
			if (ch == '\\' && i + 1 < s.size()) {
				if (s[i + 1] == '\n') {
					i++;
					continue;
				}
				word += s[++i];
				hasWord = true;
				continue;
			}
			if (ch == '\'') {
				auto end = s.indexOf('\'', i + 1);
				if (end < 0) {
					error = "unterminated quote";
					return false;
				}
				word += s.mid(i + 1, end - i - 1);
				hasWord = true;
				i = static_cast<int>(end);
				continue;
			}
			if (ch == '"') {
				QString inner;
				int j = i + 1;
				for (; j < s.size() && s[j] != '"'; j++) {
					if (s[j] == '\\' && j + 1 < s.size() && QString("\"\\$`").contains(s[j + 1])) {
						inner += s[++j];
						continue;
					}
					if (s[j] == '$' || s[j] == '`') {
						auto consumed = 0;
						inner += this->expandAt(s, j, &consumed);
						j += consumed - 1;
						continue;
					}
					inner += s[j];
				}
				if (j >= s.size()) {
					error = "unterminated quote";
					return false;
				}
				word += inner;
				hasWord = true;
				i = j;
				continue;
			}
			if (ch == '$' || ch == '`') {
				auto consumed = 0;
				word += this->expandAt(s, i, &consumed);
				hasWord = true;
				i += consumed - 1;
				continue;
			}
			if (ch == '#' && !hasWord) {
				while (i < s.size() && s[i] != '\n') i++;
				continue;
			}
			if (ch == ' ' || ch == '\t') {
				endWord();
				continue;
			}
			if (ch == '\n' || ch == ';') {
				if (!endPipeline(";")) return false;
				continue;
			}
			if (ch == '&' && i + 1 < s.size() && s[i + 1] == '&') {
				if (!endPipeline("&&")) return false;
				i++;
				continue;
			}
			if (ch == '|' && i + 1 < s.size() && s[i + 1] == '|') {
				if (!endPipeline("||")) return false;
				i++;
				continue;
			}
			if (ch == '|') {
				endCmd();
				continue;
			}
			if (ch == '&' && i + 1 < s.size() && s[i + 1] == '>') {
				endWord();
				i += 2;
				auto t = this->readTarget(s, i);
				cmd.redirs.append({1, t, false});
				cmd.redirs.append({2, "&1", false});
				continue;
			}
			if (ch == '&') {
				if (!endPipeline("&")) return false;
				continue;
			}
			if (ch == '>' || ch == '<') {
				int fd = ch == '<' ? 0 : 1;
				if (hasWord && (word == "1" || word == "2") && cmd.argv.size() >= 0) {
					fd = word.toInt();
					word.clear();
					hasWord = false;
				} else endWord();
				bool append = false;
				if (ch == '>' && i + 1 < s.size() && s[i + 1] == '>') {
					append = true;
					i++;
				}
				i++;
				if (i < s.size() && s[i] == '&') {
					cmd.redirs.append({fd, "&" + QString(s[i + 1]), false});
					i += 1;
					continue;
				}
				auto t = this->readTarget(s, i);
				cmd.redirs.append({fd, t, append});
				continue;
			}
			if (ch == '(' || ch == ')') {
				error = "subshells and groups are not supported";
				return false;
			}
			word += ch;
			hasWord = true;
		}
		return endPipeline("");
	}

	QString readTarget(const QString& s, int& i) {
		while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) i++;
		QString t;
		for (; i < s.size(); i++) {
			auto ch = s[i];
			if (ch == ' ' || ch == '\t' || ch == ';' || ch == '|' || ch == '&' || ch == '\n') break;
			if (ch == '\'' || ch == '"') {
				auto end = s.indexOf(ch, i + 1);
				t += s.mid(i + 1, end - i - 1);
				i = static_cast<int>(end);
				continue;
			}
			if (ch == '$') {
				int consumed = 0;
				t += this->expandAt(s, i, &consumed);
				i += consumed - 1;
				continue;
			}
			t += ch;
		}
		i--;
		return t;
	}

	// $VAR ${VAR} $? $(cmd) `cmd` at s[i]; returns the expansion and the characters consumed.
	QString expandAt(const QString& s, int i, int* consumed) {
		if (s[i] == '`') {
			auto end = s.indexOf('`', i + 1);
			if (end < 0) end = s.size();
			*consumed = static_cast<int>(end - i + 1);
			return this->substitute(s.mid(i + 1, end - i - 1));
		}
		if (i + 1 >= s.size()) {
			*consumed = 1;
			return "$";
		}
		auto n = s[i + 1];
		if (n == '(') {
			int depth = 0;
			int j = i + 1;
			QChar quote;
			for (; j < s.size(); j++) {
				if (!quote.isNull()) {
					if (s[j] == quote) quote = QChar();
					continue;
				}
				if (s[j] == '\'' || s[j] == '"') quote = s[j];
				else if (s[j] == '(') depth++;
				else if (s[j] == ')' && --depth == 0) break;
			}
			*consumed = j - i + 1;
			return this->substitute(s.mid(i + 2, j - i - 2));
		}
		if (n == '{') {
			auto end = s.indexOf('}', i + 2);
			if (end < 0) end = s.size();
			*consumed = static_cast<int>(end - i + 1);
			auto expr = s.mid(i + 2, end - i - 2);
			auto dflt = expr.indexOf(":-");
			if (dflt >= 0) {
				auto v = this->vars.value(expr.left(dflt));
				return v.isEmpty() ? expr.mid(dflt + 2) : v;
			}
			return this->vars.value(expr);
		}
		if (n == '?' || n == '$' || n == '#' || n.isDigit()) {
			*consumed = 2;
			if (n == '?') return this->vars.value("?", "0");
			if (n == '$') return QString::number(QCoreApplication::applicationPid());
			return n == '#' ? "0" : QString();
		}
		int j = i + 1;
		while (j < s.size() && (s[j].isLetterOrNumber() || s[j] == '_')) j++;
		if (j == i + 1) {
			*consumed = 1;
			return "$";
		}
		*consumed = j - i;
		return this->vars.value(s.mid(i + 1, j - i - 1));
	}

	QString substitute(const QString& script) {
		Shell sub(this->exec, QProcessEnvironment());
		sub.vars = this->vars;
		auto r = sub.runScript(script, {});
		auto out = QString::fromUtf8(r.out);
		while (out.endsWith('\n')) out.chop(1);
		this->vars.insert("?", QString::number(r.code));
		return out;
	}

	// ---- execution -----------------------------------------------------------------------------
	Result runPipeline(const Pipeline& pl, const QByteArray& input) {
		QByteArray data = input;
		Result r;
		QByteArray err;
		for (int i = 0; i < pl.cmds.size(); i++) {
			r = this->runCommand(pl.cmds[i], data);
			err += r.err;
			data = r.out;
		}
		r.err = err;
		return r;
	}

	Result runCommand(const Command& c, QByteArray input) {
		Result r;
		if (c.argv.isEmpty()) {
			for (const auto& [k, v]: c.assigns) this->vars.insert(k, v);
			return r;
		}
		for (const auto& rd: c.redirs) {
			if (rd.fd == 0 && rd.target != "/dev/null") {
				QFile f(rd.target);
				if (f.open(QFile::ReadOnly)) input = f.readAll();
			}
		}
		r = this->builtin(c, input);
		// Redirections.
		bool errToOut = false;
		for (const auto& rd: c.redirs)
			if (rd.fd == 2 && rd.target == "&1") errToOut = true;
		if (errToOut) {
			r.out += r.err;
			r.err.clear();
		}
		for (const auto& rd: c.redirs) {
			if (rd.fd == 0 || rd.target.startsWith('&')) continue;
			auto& stream = rd.fd == 2 ? r.err : r.out;
			if (rd.target != "/dev/null") {
				QFile f(rd.target);
				if (f.open(rd.append ? QFile::Append : QFile::WriteOnly | QFile::Truncate)) f.write(stream);
				else r.err += ("sh: " + rd.target + ": cannot create\n").toUtf8();
			}
			stream.clear();
		}
		for (const auto& rd: c.redirs)
			if (rd.fd == 1 && rd.target == "&2") {
				r.err += r.out;
				r.out.clear();
			}
		return r;
	}

	static bool testExpr(QStringList a) {
		if (!a.isEmpty() && a.last() == "]") a.removeLast();
		if (a.isEmpty()) return false;
		if (a.first() == "!") return !testExpr(a.mid(1));
		if (a.size() == 1) return !a[0].isEmpty();
		if (a.size() == 2) {
			const auto& op = a[0];
			const auto& v = a[1];
			if (op == "-f") return QFileInfo(v).isFile();
			if (op == "-d") return QFileInfo(v).isDir();
			if (op == "-e" || op == "-a") return QFileInfo::exists(v);
			if (op == "-s") return QFileInfo(v).size() > 0;
			if (op == "-r" || op == "-w" || op == "-x") return QFileInfo::exists(v);
			if (op == "-z") return v.isEmpty();
			if (op == "-n") return !v.isEmpty();
			return false;
		}
		if (a.size() >= 3) {
			const auto &l = a[0], &op = a[1], &rr = a[2];
			if (op == "=" || op == "==") return l == rr;
			if (op == "!=") return l != rr;
			bool ok1 = false, ok2 = false;
			auto x = l.toLongLong(&ok1), y = rr.toLongLong(&ok2);
			if (op == "-eq") return ok1 && ok2 && x == y;
			if (op == "-ne") return !(ok1 && ok2) || x != y;
			if (op == "-lt") return x < y;
			if (op == "-le") return x <= y;
			if (op == "-gt") return x > y;
			if (op == "-ge") return x >= y;
		}
		return false;
	}

	Result builtin(const Command& c, const QByteArray& input) {
		Result r;
		const auto& a = c.argv;
		const auto& name = a.first();
		if (name == "true" || name == ":") return r;
		if (name == "false") {
			r.code = 1;
			return r;
		}
		if (name == "test" || name == "[") {
			r.code = testExpr(a.mid(1)) ? 0 : 1;
			return r;
		}
		if (name == "cd") {
			QDir::setCurrent(a.value(1, this->vars.value("HOME")));
			return r;
		}
		if (name == "export") {
			for (const auto& kv: a.mid(1)) {
				auto eq = kv.indexOf('=');
				if (eq > 0) {
					this->vars.insert(kv.left(eq), kv.mid(eq + 1));
					qputenv(kv.left(eq).toUtf8(), kv.mid(eq + 1).toUtf8());
				}
			}
			return r;
		}
		if (name == "exit") {
			this->exited = true;
			this->exitCode = a.value(1, this->vars.value("?", "0")).toInt();
			r.code = this->exitCode;
			return r;
		}
		if (name == "command" && a.value(1) == "-v") {
			auto cmd = a.value(2);
			if (find(cmd)) r.out = (cmd + "\n").toUtf8();
			else {
				auto probe = this->exec(QStringList {"__qmlhost_which", cmd}, {});
				if (probe.code == 0) r.out = probe.out;
				else r.code = 1;
			}
			return r;
		}
		if (name == "sleep") {
			QThread::msleep(static_cast<unsigned long>(std::clamp(a.value(1).remove('s').toDouble(), 0.0, 30.0) * 1000));
			return r;
		}
		if (name == "echo" || name == "printf") return run(name, a.mid(1), input, false);
		// Environment prefix (VAR=x cmd): exported for the child.
		for (const auto& [k, v]: c.assigns) qputenv(k.toUtf8(), v.toUtf8());
		r = this->exec(a, input);
		for (const auto& [k, v]: c.assigns) {
			if (this->vars.contains(k)) qputenv(k.toUtf8(), this->vars.value(k).toUtf8());
			else qunsetenv(k.toUtf8());
		}
		return r;
	}
};

} // namespace

Result minishRun(const QString& script, const QByteArray& input, const Exec& exec, const QProcessEnvironment& env) {
	auto why = minishUnsupported(script);
	if (!why.isEmpty()) {
		note("minish:" + why, "built-in shell: " + why + " in: " + script.left(160));
		Result r;
		r.code = 2;
		r.err = ("sh: " + why + " (QmlHost built-in shell; install Git for Windows for full bash)\n").toUtf8();
		return r;
	}
	Shell sh(exec, env);
	return sh.runScript(script, input);
}

QString minishUnsupported(const QString& script) {
	// Strip quoted text first so keywords inside strings do not count.
	QString bare;
	QChar quote;
	for (int i = 0; i < script.size(); i++) {
		auto ch = script[i];
		if (!quote.isNull()) {
			if (quote == '"' && ch == '\\' && i + 1 < script.size()) {
				i++;
				continue;
			}
			if (ch == quote) quote = QChar();
			else if (quote == '"' && ch == '$' && i + 1 < script.size() && script[i + 1] == '(') bare += "$(";
			continue;
		}
		if (ch == '\\' && i + 1 < script.size()) {
			i++;
			continue;
		}
		if (ch == '\'' || ch == '"') {
			quote = ch;
			bare += ' ';
			continue;
		}
		bare += ch;
	}
	static const QRegularExpression keywords(R"((^|[;&|\s(])(if|then|for|while|until|case|function|select)(\s|$))");
	if (auto m = keywords.match(bare); m.hasMatch()) return "'" + m.captured(2) + "' blocks are not supported";
	if (bare.contains("<<")) return "here-documents are not supported";
	if (bare.contains("<(") || bare.contains(">(")) return "process substitution is not supported";
	if (bare.contains("$((")) return "arithmetic expansion is not supported";
	static const QRegularExpression func(R"(\w+\s*\(\)\s*\{)");
	if (func.match(bare).hasMatch()) return "shell functions are not supported";
	static const QRegularExpression subshell(R"((^|[;&|]\s*)\()");
	if (subshell.match(bare).hasMatch()) return "subshells are not supported";
	static const QRegularExpression glob(R"((^|\s)[^\s$=]*[*?][^\s]*)");
	if (glob.match(bare).hasMatch()) return "globbing is not supported";
	return {};
}

} // namespace qmlhost::commands
