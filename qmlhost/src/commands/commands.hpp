#pragma once
// QmlHost command layer (docs/quickshell-plan.md section 6 "Linux commands").
//
// Linux CLIs that shells run through Process / execDetached / `bash -c` are answered by C++
// handlers in this folder, which use the live Windows backends (Hyprland, Networking, Pipewire,
// Mpris, UPower...) and print the exact text/JSON formats configs parse.
//
// How a command reaches a handler:
//  - direct Process ["hyprctl", "-j", "clients"]: the Process command-resolution hook
//    (win/process_win.hpp setCommandResolver) rewrites it to `ds-shim.exe hyprctl -j clients`;
//  - inside `bash -c "..."` (Git for Windows bash): the per-shell shim dir <HOME>\bin holds
//    ds-shim.exe hard-linked (or copied) as hyprctl.exe, nmcli.exe, ... and is first on PATH;
//  - ds-shim.exe forwards argv (+ stdin for filters) over the named pipe in QMLHOST_SHIM_PIPE
//    to the running host (shimserver), so the same handlers answer with live state. Without a
//    host it runs `QmlHostCore --shim-exec <name> args...` (stateless, standalone).
//  - no Git bash: `bash -c` strings run in the built-in interpreter (minish.cpp) through
//    `QmlHostCore --shim-exec sh -c "..."`, which handles && || ; | $(...) var=, echo, test...
//
// Anything that would change machine state (power, lock, kill, clipboard, volume, brightness,
// Wi-Fi, window dispatch) is skipped and only logged when dryRun() is true: always under
// --render (QMLHOST_RENDER=1) and when QMLHOST_SHIM_DRYRUN=1 (self-test).

#include <functional>
#include <memory>

#include <qbytearray.h>
#include <qpair.h>
#include <qprocess.h>
#include <qstring.h>
#include <qstringlist.h>

class QObject;

namespace qmlhost::commands {

// Output channel of a streaming handler (`nmcli monitor`, `pactl subscribe`...).
class Sink {
public:
	virtual ~Sink() = default;
	virtual void out(const QByteArray& data) = 0;
	virtual void err(const QByteArray& data) = 0;
	virtual void finish(int code) = 0;
	[[nodiscard]] virtual bool closed() const = 0;
	// Lives as long as the stream; parent streaming connections/timers to it.
	[[nodiscard]] virtual QObject* context() = 0;
};

struct Ctx {
	QString name;
	QStringList args;
	QByteArray input;
	QString cwd;
	bool hosted = false; // running inside the shell's QmlHost (live backends, IPC)
	QByteArray out;
	QByteArray err;
	std::shared_ptr<Sink> sink; // set when the caller can keep a stream open

	void print(const QString& s) { this->out += s.toUtf8(); }
	void println(const QString& s) { this->out += s.toUtf8() + '\n'; }
	void eprintln(const QString& s) { this->err += s.toUtf8() + '\n'; }
	[[nodiscard]] bool has(const QString& flag) const { return this->args.contains(flag); }
};

constexpr int kStreaming = -0x7fff; // handler kept ctx.sink and will finish it later

using Handler = int (*)(Ctx&);

enum class Kind {
	Linux,     // Linux-only tool: shimmed for direct calls and inside bash (shim dir on PATH)
	Coreutils, // POSIX basics: Git's usr\bin when present, else our handler; never on bash PATH
};

struct Entry {
	QString name;
	Handler fn = nullptr;
	Kind kind = Kind::Linux;
	QString note;
};

// Registry.
const Entry* find(const QString& name);
QList<Entry> entries();
void add(const QString& name, Handler fn, Kind kind, const QString& note);

// Runs a handler in-process and collects its output (streams end after the first output).
struct Result {
	int code = 0;
	QByteArray out;
	QByteArray err;
};
Result run(const QString& name, const QStringList& args, const QByteArray& input = {}, bool hosted = true);

bool dryRun();
// Logs (once per key) to qml.log category "commands".
void note(const QString& key, const QString& message);

// Environment.
QString shimExe();      // <core dir>\ds-shim.exe
QString coreExe();      // QmlHostCore.exe
QString gitBash();      // Git for Windows bash.exe ("" when absent; never WSL's System32 bash)
QString gitUsrBin();    // <Git>\usr\bin
QString shimPipeName(); // QMLHOST_SHIM_PIPE value of this host ("" before install)

// Hooks QmlHost's Process layer (resolver + shim dir + pipe server). Call after process::install().
void install();

// --check: "shim" | "bash" | "builtin" | "missing" for a command name, and for a bash string
// the list of command names it runs.
QString classifyCommand(const QString& name);
QStringList commandsInShellString(const QString& script);
// Built-in interpreter capability check: empty when minish can run `script`, else the reason.
QString minishUnsupported(const QString& script);

// /proc/meminfo, /proc/stat, /proc/uptime, /etc/os-release... ("" when not synthesized). Also
// served to FileView through qs::ds::hooks().pseudoFile (set by install()).
QByteArray linuxPseudoFile(const QString& path);

// `QmlHostCore --shim-exec <name> [args...]` (ds-shim fallback without a running host).
int shimExecMain(const QStringList& args);

// Built-in interpreter (minish.cpp). `exec` runs one simple command (argv) with stdin.
using Exec = std::function<Result(const QStringList& argv, const QByteArray& input)>;
Result minishRun(const QString& script, const QByteArray& input, const Exec& exec, const QProcessEnvironment& env);

// `qalc`: the Caelestia Qalculator evaluator registers itself here ({formatted, raw}; formatted
// is "expr = result" on success).
using CalculatorFn = QPair<QString, QString> (*)(const QString& expr);
void setCalculator(CalculatorFn fn);

// `loginctl lock-session` inside the host: the caelestia SessionManager registers a handler that
// emits lockRequested (as logind does on Linux), so the shell shows its lock screen; its
// WlSessionLock then applies shell.json "lockMode" ("windows" adds LockWorkStation). The handler
// returns false when its service is gone. Without one, lockMode "shell" (default) asks the shell
// over IPC (`qs ipc call lock lock`, then `lock activate` for end_4) and never calls
// LockWorkStation; only lockMode "windows" calls LockWorkStation directly.
void setSessionLockHandler(std::function<bool()> handler);
enum class LockRoute { ShellHandler, ShellIpc, Windows };
LockRoute lockRoute(bool shellHandler, const QString& lockMode);
QString lockRouteName(LockRoute r);

// h_caelestia.cpp: home\Pictures\Wallpapers junctions from home\.config\qmlhost\wallpapers.json
// (default: Windows' own wallpapers and %USERPROFILE%\Pictures\Wallpapers). Run mode only.
void ensureWallpaperDirs(const QString& home);

// Handler registration (one function per file).
void registerHyprctl();
void registerNetwork();
void registerMedia();
void registerSystem();
void registerCaelestia();
void syncLiveClipboard(); // h_system.cpp: records live Windows clipboard changes into cliphist

// Self-test (selftest_commands.cpp).
void commandsSelfTest(const std::function<void(const QString&, bool, const QString&)>& check, const QString& base);

} // namespace qmlhost::commands
