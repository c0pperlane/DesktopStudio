// Command layer core: registry, environment, Process resolver, shim dir, named-pipe shim
// server and the --shim-exec entry point (see commands.hpp).
#include "core/dshooks.hpp"
#include "commands.hpp"

#include <algorithm>
#include <cstdio>

#include <qclipboard.h>
#include <qcoreapplication.h>
#include <qdatetime.h>
#include <qdir.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qguiapplication.h>
#include <qhash.h>
#include <qlocalserver.h>
#include <qlocalsocket.h>
#include <qloggingcategory.h>
#include <qmutex.h>
#include <qpointer.h>
#include <qregularexpression.h>
#include <qset.h>
#include <qtimer.h>

#include <windows.h>
#include <io.h>
#include <fcntl.h>

#include "host/hostcommon.hpp"
#include "host/qmllog.hpp"
#include "modules/desktop/launchfollow.hpp"
#include "win/process_win.hpp"

Q_LOGGING_CATEGORY(logCommands, "qmlhost.commands", QtInfoMsg);

namespace qmlhost::commands {

namespace {

QList<Entry>& registry() {
	static QList<Entry> r;
	return r;
}

void ensureRegistered() {
	static bool done = false;
	if (done) return;
	done = true;
	registerHyprctl();
	registerNetwork();
	registerMedia();
	registerSystem();
	registerCaelestia();
}

const QStringList& shellNames() {
	static const QStringList s {"bash", "sh", "zsh", "fish", "dash", "ksh"};
	return s;
}

QString baseName(QString program) {
	program = QFileInfo(program).fileName();
	if (program.endsWith(".exe", Qt::CaseInsensitive)) program.chop(4);
	return program;
}

// Commands whose handler consumes stdin (ds-shim and --shim-exec read it only for these).
bool readsStdin(const QString& name, const QStringList& args) {
	if (name == "wl-copy") return args.isEmpty() || std::all_of(args.begin(), args.end(), [](const QString& a) { return a.startsWith('-'); });
	if (name == "cliphist") return !args.isEmpty() && (args[0] == "store" || ((args[0] == "decode" || args[0] == "delete") && args.size() == 1));
	if (name == "secret-tool") return !args.isEmpty() && args[0] == "store";
	if (name == "cat" || name == "head" || name == "tail" || name == "wc" || name == "jq" || name == "tr")
		return std::none_of(args.begin(), args.end(), [](const QString& a) { return !a.startsWith('-') && QFileInfo(a).isFile(); });
	return false;
}

// ---- wire protocol (shared with src/shim/ds-shim.cpp) ----------------------------------------
// request : u32 total, u32 n, n x (u32 len, bytes) = [name, cwd, stdin, args...]
// response: frames of u8 type ('o' stdout, 'e' stderr, 'x' exit; payload i32), u32 len, bytes
void putU32(QByteArray& b, quint32 v) {
	for (int i = 0; i < 4; i++) b.append(static_cast<char>((v >> (8 * i)) & 0xff));
}
quint32 getU32(const QByteArray& b, qsizetype at) {
	quint32 v = 0;
	for (int i = 0; i < 4; i++) v |= static_cast<quint32>(static_cast<uchar>(b[at + i])) << (8 * i);
	return v;
}
QByteArray frame(char type, const QByteArray& payload) {
	QByteArray f;
	f.append(type);
	putU32(f, static_cast<quint32>(payload.size()));
	f.append(payload);
	return f;
}
QByteArray encodeRequest(const QString& name, const QStringList& args, const QByteArray& input, const QString& cwd) {
	QList<QByteArray> parts {name.toUtf8(), cwd.toUtf8(), input};
	for (const auto& a: args) parts.append(a.toUtf8());
	QByteArray body;
	putU32(body, static_cast<quint32>(parts.size()));
	for (const auto& p: parts) {
		putU32(body, static_cast<quint32>(p.size()));
		body.append(p);
	}
	QByteArray msg;
	putU32(msg, static_cast<quint32>(body.size()));
	msg.append(body);
	return msg;
}
bool decodeRequest(const QByteArray& body, QList<QByteArray>& parts) {
	if (body.size() < 4) return false;
	auto n = getU32(body, 0);
	qsizetype at = 4;
	for (quint32 i = 0; i < n; i++) {
		if (at + 4 > body.size()) return false;
		auto len = getU32(body, at);
		at += 4;
		if (at + len > body.size()) return false;
		parts.append(body.mid(at, len));
		at += len;
	}
	return parts.size() >= 3;
}

// ---- host side -------------------------------------------------------------------------------
class PipeSink: public Sink {
public:
	explicit PipeSink(QLocalSocket* socket): socket(socket) {}
	void out(const QByteArray& data) override { this->send('o', data); }
	void err(const QByteArray& data) override { this->send('e', data); }
	void finish(int code) override {
		if (this->finished) return;
		this->finished = true;
		QByteArray p;
		putU32(p, static_cast<quint32>(code));
		this->send('x', p);
		if (this->socket) {
			this->socket->flush();
			this->socket->disconnectFromServer();
		}
	}
	[[nodiscard]] bool closed() const override {
		return this->finished || !this->socket || this->socket->state() != QLocalSocket::ConnectedState;
	}
	QObject* context() override { return this->socket; }

private:
	void send(char type, const QByteArray& payload) {
		if (!this->socket || this->socket->state() != QLocalSocket::ConnectedState) return;
		this->socket->write(frame(type, payload));
		this->socket->flush();
	}
	QPointer<QLocalSocket> socket;
	bool finished = false;
};

QLocalServer* gServer = nullptr; // NOLINT
QString gPipe;                    // NOLINT

void serve(QLocalSocket* socket) {
	auto buffer = std::make_shared<QByteArray>();
	QObject::connect(socket, &QLocalSocket::readyRead, socket, [socket, buffer] {
		buffer->append(socket->readAll());
		if (buffer->size() < 4) return;
		auto total = getU32(*buffer, 0);
		if (buffer->size() < 4 + static_cast<qsizetype>(total)) return;
		QList<QByteArray> parts;
		auto body = buffer->mid(4, total);
		buffer->clear();
		if (!decodeRequest(body, parts)) {
			socket->disconnectFromServer();
			return;
		}
		Ctx c;
		c.name = QString::fromUtf8(parts[0]);
		c.cwd = QString::fromUtf8(parts[1]);
		c.input = parts[2];
		for (int i = 3; i < parts.size(); i++) c.args.append(QString::fromUtf8(parts[i]));
		c.hosted = true;
		auto sink = std::make_shared<PipeSink>(socket);
		c.sink = sink;
		const auto* e = find(c.name);
		int code = 127;
		if (e) code = e->fn(c);
		else c.eprintln(c.name + ": not provided by QmlHost");
		if (!c.out.isEmpty()) sink->out(c.out);
		if (!c.err.isEmpty()) sink->err(c.err);
		if (code != kStreaming) sink->finish(code);
		// A streaming sink lives until the client goes away; the socket owns the connections.
		QObject::connect(socket, &QLocalSocket::disconnected, socket, [sink] { (void) sink; });
	});
	QObject::connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
}

void startServer() {
	if (gServer || !QCoreApplication::instance()) return;
	gServer = new QLocalServer(QCoreApplication::instance());
	gServer->setSocketOptions(QLocalServer::UserAccessOption);
	auto name = QString("qmlhost-shim-%1-%2").arg(GetCurrentProcessId()).arg(QDateTime::currentMSecsSinceEpoch() % 100000);
	if (!gServer->listen(name)) {
		qCWarning(logCommands) << "shim server: could not listen on" << name << gServer->errorString();
		delete gServer;
		gServer = nullptr;
		return;
	}
	gPipe = gServer->fullServerName();
	QObject::connect(gServer, &QLocalServer::newConnection, gServer, [] {
		while (auto* s = gServer->nextPendingConnection()) serve(s);
	});
}

// <HOME>\bin (or QMLHOST_SHIM_DIR): ds-shim.exe linked under every Linux tool name.
void populateShimDir(const QProcessEnvironment& env) {
	static QSet<QString> done;
	auto dir = env.value("QMLHOST_SHIM_DIR");
	if (dir.isEmpty() && env.contains("HOME")) dir = env.value("HOME") + "/bin";
	if (dir.isEmpty() || done.contains(dir)) return;
	done.insert(dir);
	auto shim = shimExe();
	if (shim.isEmpty()) {
		note("no-ds-shim", "ds-shim.exe not found next to QmlHostCore.exe; bash strings cannot reach the command handlers");
		return;
	}
	QDir().mkpath(dir);
	auto shimSize = QFileInfo(shim).size();
	auto shimTime = QFileInfo(shim).lastModified();
	int linked = 0;
	for (const auto& e: entries()) {
		if (e.kind != Kind::Linux) continue;
		auto target = QDir(dir).filePath(e.name + ".exe");
		QFileInfo ti(target);
		if (ti.isFile() && ti.size() == shimSize && ti.lastModified() >= shimTime) continue;
		QFile::remove(target);
		auto wt = QDir::toNativeSeparators(target).toStdWString();
		auto ws = QDir::toNativeSeparators(shim).toStdWString();
		if (CreateHardLinkW(wt.c_str(), ws.c_str(), nullptr) || CopyFileW(ws.c_str(), wt.c_str(), FALSE)) linked++;
	}
	if (linked > 0) qCInfo(logCommands).noquote() << "shim dir" << QDir::toNativeSeparators(dir) << ":" << linked << "commands linked";
}

bool resolver(QString& program, QStringList& args, QProcessEnvironment& env) {
	// App launches (xdg-open shell:AppsFolder\..., app2unit/gtk-launch ...): the app opens on this desktop.
	desktop::LaunchFollow::noteCommand(program, args, "launcher");
	const bool keepParentPipe = qEnvironmentVariableIntValue("QMLHOST_APP_MODE") == 1 && !env.value("QMLHOST_SHIM_PIPE").isEmpty();
	if (!keepParentPipe) {
		startServer();
		if (!gPipe.isEmpty()) env.insert("QMLHOST_SHIM_PIPE", gPipe);
	}
	populateShimDir(env);
	env.insert("QMLHOST_CORE_EXE", QDir::toNativeSeparators(coreExe()));
	if (dryRun()) env.insert("QMLHOST_SHIM_DRYRUN", "1");

	auto name = program;
	if ((baseName(name) == "env") && !args.isEmpty()) {
		while (!args.isEmpty() && (args.first().startsWith('-') || args.first().contains('='))) args.removeFirst();
		if (args.isEmpty()) return false;
		name = args.takeFirst();
	}
	auto base = baseName(name);

	if (shellNames().contains(base.toLower())) {
		auto c = args.indexOf("-c");
		if (c < 0) {
			// `bash script.sh args`: Git bash only.
			auto bash = gitBash();
			if (bash.isEmpty()) return false;
			program = bash;
			return true;
		}
		auto bash = gitBash();
		if (!bash.isEmpty()) {
			program = bash;
			// fish -c "..." / zsh -c: run under bash (common one-liners are compatible).
			args = args.mid(c);
			return true;
		}
		program = coreExe();
		args = QStringList {"--shim-exec", "sh"} + args.mid(c);
		return true;
	}

	// Direct shell scripts (["/path/x.sh", args...] or a #!/bin/bash file): Windows cannot exec
	// them, so run them under Git bash.
	if (QFileInfo(name).isFile() && !name.endsWith(".exe", Qt::CaseInsensitive)) {
		bool shellScript = name.endsWith(".sh");
		if (!shellScript) {
			QFile f(name);
			if (f.open(QFile::ReadOnly)) {
				auto first = f.readLine(256);
				shellScript = first.startsWith("#!") && (first.contains("sh") && !first.contains("python"));
			}
		}
		auto bash = gitBash();
		if (shellScript && !bash.isEmpty()) {
			args.prepend(QDir::fromNativeSeparators(name));
			program = bash;
			return true;
		}
	}

	const auto* e = find(base);
	if (!e) return false;
	if (e->kind == Kind::Coreutils) {
		auto usr = gitUsrBin();
		if (!usr.isEmpty() && QFileInfo(usr + "/" + base + ".exe").isFile()) {
			program = usr + "/" + base + ".exe";
			return true;
		}
	}
	auto shim = shimExe();
	if (!shim.isEmpty()) {
		program = shim;
		args.prepend(base);
	} else {
		program = coreExe();
		args = QStringList {"--shim-exec", base} + args;
	}
	return true;
}

// ---- standalone (--shim-exec) ------------------------------------------------------------------
QByteArray readAllStdin() {
	auto h = GetStdHandle(STD_INPUT_HANDLE);
	auto type = GetFileType(h);
	if (h == INVALID_HANDLE_VALUE || h == nullptr || (type != FILE_TYPE_PIPE && type != FILE_TYPE_DISK)) return {};
	QByteArray data;
	char buf[65536];
	DWORD n = 0;
	while (ReadFile(h, buf, sizeof(buf), &n, nullptr) && n > 0) data.append(buf, static_cast<qsizetype>(n));
	return data;
}

// Stdin without blocking on a pipe nobody writes to: reads to EOF once data (or EOF) shows up
// within `waitMs`, else returns nothing. Files are read normally.
QByteArray readStdinIfReady(int waitMs) {
	auto h = GetStdHandle(STD_INPUT_HANDLE);
	if (h == INVALID_HANDLE_VALUE || h == nullptr) return {};
	auto type = GetFileType(h);
	if (type == FILE_TYPE_DISK) return readAllStdin();
	if (type != FILE_TYPE_PIPE) return {};
	for (int waited = 0;; waited += 5) {
		DWORD avail = 0;
		if (!PeekNamedPipe(h, nullptr, 0, nullptr, &avail, nullptr)) return {}; // closed: EOF
		if (avail > 0) return readAllStdin();
		if (waited >= waitMs) return {};
		Sleep(5);
	}
}

void writeHandle(DWORD which, const QByteArray& data) {
	if (data.isEmpty()) return;
	auto h = GetStdHandle(which);
	DWORD n = 0;
	WriteFile(h, data.constData(), static_cast<DWORD>(data.size()), &n, nullptr);
}

Result pipeRequest(const QString& pipe, const QString& name, const QStringList& args, const QByteArray& input) {
	Result r;
	r.code = -1;
	QLocalSocket s;
	s.connectToServer(pipe);
	if (!s.waitForConnected(2000)) return r;
	s.write(encodeRequest(name, args, input, QDir::currentPath()));
	s.flush();
	QByteArray buf;
	for (;;) {
		while (buf.size() >= 5) {
			auto len = getU32(buf, 1);
			if (buf.size() < 5 + static_cast<qsizetype>(len)) break;
			auto type = buf[0];
			auto payload = buf.mid(5, len);
			buf.remove(0, 5 + len);
			if (type == 'o') r.out += payload;
			else if (type == 'e') r.err += payload;
			else if (type == 'x') {
				r.code = static_cast<int>(getU32(payload, 0));
				return r;
			}
		}
		if (s.state() != QLocalSocket::ConnectedState && s.bytesAvailable() == 0) break;
		if (!s.waitForReadyRead(30000) && s.bytesAvailable() == 0) break;
		buf += s.readAll();
	}
	if (r.code == -1) r.code = 1;
	return r;
}

Result runExternal(const QStringList& argv, const QByteArray& input) {
	Result r;
	QProcess p;
	auto program = argv.first();
	auto args = argv.mid(1);
	auto env = QProcessEnvironment::systemEnvironment();
	auto res = process::resolve(program, args, env);
	if (res.kind == "missing") {
		r.code = 127;
		r.err = (argv.first() + ": command not found\n").toUtf8();
		return r;
	}
	p.start(res.program, res.args);
	if (!p.waitForStarted(5000)) {
		r.code = 127;
		r.err = (argv.first() + ": could not start\n").toUtf8();
		return r;
	}
	if (!input.isEmpty()) p.write(input);
	p.closeWriteChannel();
	if (!p.waitForFinished(30000)) p.kill();
	r.out = p.readAllStandardOutput();
	r.err = p.readAllStandardError();
	r.code = p.exitStatus() == QProcess::NormalExit ? p.exitCode() : 1;
	return r;
}

} // namespace

// ---- registry ------------------------------------------------------------------------------------
void add(const QString& name, Handler fn, Kind kind, const QString& noteText) {
	registry().append(Entry {name, fn, kind, noteText});
}

const Entry* find(const QString& name) {
	ensureRegistered();
	for (const auto& e: registry()) {
		if (e.name == name) return &e;
	}
	return nullptr;
}

QList<Entry> entries() {
	ensureRegistered();
	return registry();
}

Result run(const QString& name, const QStringList& args, const QByteArray& input, bool hosted) {
	Result r;
	const auto* e = find(name);
	if (!e) {
		r.code = 127;
		r.err = (name + ": not provided by QmlHost\n").toUtf8();
		return r;
	}
	Ctx c;
	c.name = name;
	c.args = args;
	c.input = input;
	c.cwd = QDir::currentPath();
	c.hosted = hosted;
	r.code = e->fn(c);
	if (r.code == kStreaming) r.code = 0;
	r.out = c.out;
	r.err = c.err;
	return r;
}

bool dryRun() {
	return qEnvironmentVariable("QMLHOST_RENDER") == "1" || qEnvironmentVariable("QMLHOST_SHIM_DRYRUN") == "1";
}

void note(const QString& key, const QString& message) {
	static QMutex mutex;
	static QSet<QString> seen;
	{
		QMutexLocker lock(&mutex);
		if (seen.contains(key)) return;
		seen.insert(key);
	}
	qCInfo(logCommands).noquote() << message;
	QmlLog::instance().write(QtInfoMsg, "commands", message);
}

// ---- environment ---------------------------------------------------------------------------------
QString coreExe() {
	if (QCoreApplication::instance()) return QDir::fromNativeSeparators(QCoreApplication::applicationFilePath());
	return exeDir() + "/QmlHostCore.exe";
}

QString shimExe() {
	static const QString cached = [] {
		auto v = qEnvironmentVariable("QMLHOST_DS_SHIM");
		if (!v.isEmpty() && QFileInfo(v).isFile()) return QDir::fromNativeSeparators(v);
		auto p = exeDir() + "/ds-shim.exe";
		return QFileInfo(p).isFile() ? p : QString();
	}();
	return cached;
}

QString gitBash() {
	static const QString cached = [] {
		auto forced = qEnvironmentVariable("QMLHOST_BASH");
		if (forced == "none") return QString();
		if (!forced.isEmpty() && QFileInfo(forced).isFile()) return QDir::fromNativeSeparators(forced);
		// Git for Windows records its install dir in the registry.
		for (auto root: {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) {
			wchar_t buf[MAX_PATH * 2] {};
			DWORD size = sizeof(buf);
			if (RegGetValueW(root, L"SOFTWARE\\GitForWindows", L"InstallPath", RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS) {
				auto p = QString::fromWCharArray(buf) + "/bin/bash.exe";
				if (QFileInfo(p).isFile()) return QDir::cleanPath(QDir::fromNativeSeparators(p));
			}
		}
		auto viaCore = process::findGitBash();
		if (!viaCore.isEmpty()) return viaCore;
		// `where bash`, skipping WSL's launcher (System32\bash.exe) and the WindowsApps alias.
		auto env = QProcessEnvironment::systemEnvironment();
		for (const auto& dir: env.value("PATH").split(';', Qt::SkipEmptyParts)) {
			auto p = QDir(dir).filePath("bash.exe");
			auto lower = QDir::fromNativeSeparators(p).toLower();
			if (lower.contains("/system32/") || lower.contains("/windowsapps/") || lower.contains("/sysnative/")) continue;
			if (QFileInfo(p).isFile() && QFileInfo(QFileInfo(p).absolutePath() + "/../usr/bin").isDir()) return QDir::cleanPath(QDir::fromNativeSeparators(p));
		}
		return QString();
	}();
	return cached;
}

QString gitUsrBin() {
	auto bash = gitBash();
	if (bash.isEmpty()) return {};
	auto dir = QFileInfo(bash).absoluteDir();
	for (const auto& rel: {"../usr/bin", "../../usr/bin", "."}) {
		auto p = QDir::cleanPath(dir.filePath(rel));
		if (QFileInfo(p + "/ls.exe").isFile()) return p;
	}
	return {};
}

QString shimPipeName() { return gPipe; }

void install() {
	ensureRegistered();
	process::setCommandResolver(&resolver);
	qs::ds::hooks().pseudoFile = [](const QString& path, QByteArray* data) {
		if (!path.startsWith("/proc/") && !path.startsWith("/etc/") && !path.startsWith("/usr/lib/")
		    && !path.startsWith("/usr/share/X11/"))
			return false;
		*data = linuxPseudoFile(path);
		return !data->isEmpty();
	};
	// Hook live QClipboard changes once QGuiApplication is running so cliphist tracks external copies.
	QTimer::singleShot(0, [] {
		if (dryRun()) return;
		if (auto* gui = qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
			if (auto* cb = gui->clipboard()) {
				QObject::connect(cb, &QClipboard::dataChanged, gui, [] { syncLiveClipboard(); });
			}
		}
	});
}

// ---- --check -------------------------------------------------------------------------------------
QString classifyCommand(const QString& nameIn) {
	auto name = baseName(nameIn);
	if (shellNames().contains(name)) return gitBash().isEmpty() ? "builtin" : "bash";
	if (const auto* e = find(name)) {
		if (e->kind == Kind::Coreutils && !gitUsrBin().isEmpty()) return "bash";
		return "shim";
	}
	if (!gitUsrBin().isEmpty() && QFileInfo(gitUsrBin() + "/" + name + ".exe").isFile()) return "bash";
	return {};
}

QStringList commandsInShellString(const QString& script) {
	// Command words: the first word of each pipeline element (after `;`, `&&`, `||`, `|`, `$(`,
	// backticks), skipping assignments and a few builtins.
	QStringList out;
	static const QSet<QString> builtins {"cd", "command", "export", "exec", "eval", "source", "set", "if", "then",
	                                     "else", "elif", "fi", "for", "do", "done", "while", "until", "case", "esac",
	                                     "true", "false", "[", "[[", "test", ".", "echo", "printf", "read", "local",
	                                     "return", "exit", "shift", "unset", "wait", "trap", "!", "{", "}", "in", "time"};
	QString word;
	bool atStart = true;
	QChar quote;
	QList<QChar> parens; // open `(` / `$(`: the quote to restore at the matching `)`
	auto flush = [&] {
		if (word.isEmpty()) return;
		if (atStart) {
			if (word.contains('=') && !word.startsWith('=')) {
				word.clear();
				return; // VAR=value prefix
			}
			auto w = word;
			if (w.startsWith('-') || w.front().isDigit()) {
				word.clear();
				return; // option of a builtin (`command -v x`, `set -o`) or a number
			}
			if (!builtins.contains(w) && !w.contains('$') && !w.contains('{') && !w.contains('/') && !w.contains('\\')) {
				if (!out.contains(w)) out.append(w);
			} else if (w.contains('/') && !w.contains('$')) {
				auto b = QFileInfo(w).fileName();
				if (!b.isEmpty() && !out.contains(b) && !b.endsWith(".sh") && !b.endsWith(".py")) out.append(b);
			}
			atStart = builtins.contains(w) && w != "echo" && w != "printf" && w != "test" && w != "[" && w != "[[" && w != "read";
		}
		word.clear();
	};
	for (int i = 0; i < script.size(); i++) {
		auto ch = script[i];
		if (!quote.isNull()) {
			if (quote == '"' && ch == '\\' && i + 1 < script.size()) {
				word += script[++i];
				continue;
			}
			if (ch == quote) quote = QChar();
			else if (quote == '"' && ch == '$' && i + 1 < script.size() && script[i + 1] == '(') {
				flush();
				atStart = true;
				i++;
				parens.append(quote);
				quote = QChar();
			} else word += ch;
			continue;
		}
		if (ch == '\\' && i + 1 < script.size()) {
			word += script[++i];
			continue;
		}
		if (ch == '\'' || ch == '"') {
			quote = ch;
			continue;
		}
		if (ch == '`') {
			flush();
			atStart = true;
			continue;
		}
		if (ch == '$' && i + 1 < script.size() && script[i + 1] == '(') {
			flush();
			atStart = true;
			i++;
			parens.append(QChar());
			continue;
		}
		if (ch == '(' || ch == ')') {
			flush();
			atStart = true;
			if (ch == '(') parens.append(QChar());
			else if (!parens.isEmpty()) {
				quote = parens.takeLast();
				atStart = quote.isNull(); // back inside "...": plain text
			}
			continue;
		}
		if (ch == ';' || ch == '|' || ch == '&' || ch == '\n') {
			flush();
			atStart = true;
			continue;
		}
		if (ch.isSpace()) {
			flush();
			continue;
		}
		if ((ch == '>' || ch == '<') && (word.isEmpty() || std::all_of(word.begin(), word.end(), [](QChar d) { return d.isDigit(); }))) {
			// redirection (`> f`, `< "f"`, `2>&1`, `&>/dev/null`): neither side is a command
			word.clear();
			while (i + 1 < script.size() && (script[i + 1] == '>' || script[i + 1] == '&' || script[i + 1].isDigit())) i++;
			while (i + 1 < script.size() && script[i + 1].isSpace()) i++;
			QChar rq;
			while (i + 1 < script.size()) {
				auto nc = script[i + 1];
				if (!rq.isNull()) {
					i++;
					if (rq == '"' && nc == '\\' && i + 1 < script.size()) i++;
					else if (nc == rq) rq = QChar();
					continue;
				}
				if (nc == '\'' || nc == '"') {
					rq = nc;
					i++;
					continue;
				}
				if (nc.isSpace() || nc == ';' || nc == '|' || nc == '&') break;
				i++;
			}
			continue;
		}
		word += ch;
	}
	flush();
	return out;
}

// ---- --shim-exec ---------------------------------------------------------------------------------
int shimExecMain(const QStringList& argsIn) {
	if (argsIn.isEmpty()) {
		printErr("usage: QmlHostCore --shim-exec <command> [args...]");
		return ExitBadArgs;
	}
	_setmode(_fileno(stdout), _O_BINARY);
	auto name = baseName(argsIn.first());
	auto args = argsIn.mid(1);
	auto pipe = qEnvironmentVariable("QMLHOST_SHIM_PIPE");

	Result r;
	if (shellNames().contains(name)) {
		auto c = args.indexOf("-c");
		if (c < 0 || c + 1 >= args.size()) {
			printErr(name + ": QmlHost's built-in shell only runs `-c <command>` (install Git for Windows for scripts)");
			return 127;
		}
		auto script = args[c + 1];
		// Callers (Quickshell Process) often leave stdin open without writing: only wait for it
		// when the script's first command is a filter; otherwise take what is already there.
		static const QSet<QString> filters {"cat", "head", "tail", "wc", "jq", "tr", "wl-copy", "cliphist", "read",
		                                    "grep", "sed", "awk", "sort", "uniq", "xargs", "tee", "base64"};
		QString first;
		for (const auto& w: script.trimmed().split(QRegularExpression("[\\s;|&]+"), Qt::SkipEmptyParts)) {
			if (w.contains('=') && !w.startsWith('=')) continue;
			first = w;
			break;
		}
		auto input = (filters.contains(first) && !script.contains('<')) ? readAllStdin() : readStdinIfReady(50);
		auto exec = [&](const QStringList& argv, const QByteArray& in) -> Result {
			auto cmd = baseName(argv.first());
			if (cmd == "__qmlhost_which") {
				Result w;
				auto found = process::findExecutable(argv.value(1), QProcessEnvironment::systemEnvironment());
				w.code = found.isEmpty() ? 1 : 0;
				w.out = (QDir::toNativeSeparators(found) + QChar('\n')).toUtf8();
				return w;
			}
			if (find(cmd)) {
				if (!pipe.isEmpty()) {
					auto pr = pipeRequest(pipe, cmd, argv.mid(1), in);
					if (pr.code != -1) return pr;
				}
				return run(cmd, argv.mid(1), in, false);
			}
			return runExternal(argv, in);
		};
		r = minishRun(script, input, exec, QProcessEnvironment::systemEnvironment());
	} else {
		if (!find(name)) {
			printErr(name + ": command not found (not provided by QmlHost)");
			return 127;
		}
		auto input = readsStdin(name, args) ? readAllStdin() : QByteArray();
		r = run(name, args, input, false);
	}
	writeHandle(STD_OUTPUT_HANDLE, r.out);
	writeHandle(STD_ERROR_HANDLE, r.err);
	return r.code;
}

} // namespace qmlhost::commands
