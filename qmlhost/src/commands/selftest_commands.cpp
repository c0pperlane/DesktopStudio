// --self-test checks for the command layer. Everything runs with QMLHOST_SHIM_DRYRUN=1 (and the
// end-to-end part under --render, which is always dry): no power action, kill, clipboard write,
// volume/brightness/Wi-Fi change or window dispatch reaches the machine.
#include <qcoreapplication.h>
#include <qdir.h>
#include <qelapsedtimer.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qjsonarray.h>
#include <qjsondocument.h>
#include <qjsonobject.h>
#include <qprocess.h>

#include "commands.hpp"
#include "palette.hpp"

namespace qmlhost::apps {
int appCount(); // host/appcatalog.cpp
}

namespace qmlhost::commands {

void caelestiaSelfTest(const std::function<void(const QString&, bool, const QString&)>& check, const QString& base); // selftest_caelestia.cpp

namespace {

QString text(const QByteArray& b) { return QString::fromUtf8(b); }

Result sh(const QString& script, const QByteArray& input = {}) {
	auto exec = [](const QStringList& argv, const QByteArray& in) -> Result {
		auto name = QFileInfo(argv.first()).completeBaseName();
		if (find(name)) return run(name, argv.mid(1), in, false);
		Result r;
		r.code = 127;
		r.err = (argv.first() + ": not found in self-test\n").toUtf8();
		return r;
	};
	return minishRun(script, input, exec, QProcessEnvironment::systemEnvironment());
}

QString readFile(const QString& path) {
	QFile f(path);
	return f.open(QFile::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

struct Spawn {
	int code = -1;
	QString out;
	QString err;
};

Spawn spawn(const QString& program, const QStringList& args, const QByteArray& input, const QProcessEnvironment& env, int timeoutMs = 60000) {
	Spawn s;
	QProcess p;
	p.setProcessEnvironment(env);
	p.start(program, args);
	if (!p.waitForStarted(10000)) return s;
	p.write(input);
	p.closeWriteChannel();
	if (!p.waitForFinished(timeoutMs)) p.kill();
	s.code = p.exitCode();
	s.out = QString::fromUtf8(p.readAllStandardOutput());
	s.err = QString::fromUtf8(p.readAllStandardError());
	return s;
}

} // namespace

void commandsSelfTest(const std::function<void(const QString&, bool, const QString&)>& check, const QString& base) {
	qputenv("QMLHOST_SHIM_DRYRUN", "1");
	check("commands: dry run active (no machine changes)", dryRun(), {});
	if (!dryRun()) return;

	check("commands: registry has the Linux tools", find("hyprctl") && find("nmcli") && find("wl-copy") && find("loginctl") && find("jq"), {});

	// jq subset
	auto j1 = run("jq", {".int"}, R"({"option":"animations:enabled","int":1,"set":false})");
	check("jq .int", j1.code == 0 && text(j1.out) == "1\n", text(j1.out) + text(j1.err));
	auto j2 = run("jq", {"-r", ".[] | .name"}, R"([{"name":"DP-1"},{"name":"HDMI-A-1"}])");
	check("jq -r '.[] | .name'", text(j2.out) == "DP-1\nHDMI-A-1\n", text(j2.out) + text(j2.err));
	auto j3 = run("jq", {"([.[].width] | max)"}, R"([{"width":1920},{"width":2560}])");
	check("jq ([.[].width] | max)", text(j3.out) == "2560\n", text(j3.out) + text(j3.err));
	auto j4 = run("jq", {"-c", "{current: .current_condition[0], location: .nearest_area[0]}"}, R"({"current_condition":[{"t":"5"}],"nearest_area":[{"n":"X"}]})");
	check("jq object construction", text(j4.out) == "{\"current\":{\"t\":\"5\"},\"location\":{\"n\":\"X\"}}\n", text(j4.out) + text(j4.err));
	auto j5 = run("jq", {"-r", ".[] | select(.focused) | .name"}, R"([{"name":"A","focused":false},{"name":"B","focused":true}])");
	check("jq select()", text(j5.out) == "B\n", text(j5.out) + text(j5.err));
	auto j6 = run("jq", {"-c", "--arg", "p", "C:/wall.png", ".background.wallpaperPath = $p | .bar.bottom |= not"}, R"({"background":{"wallpaperPath":""},"bar":{"bottom":false}})");
	check("jq = and |= assignment", text(j6.out).trimmed() == R"({"background":{"wallpaperPath":"C:/wall.png"},"bar":{"bottom":true}})", text(j6.out) + text(j6.err));
	auto j7 = run("jq", {"-r", ".missing // empty"}, R"({"ok":1})");
	check("jq // empty", j7.code == 0 && text(j7.out).trimmed().isEmpty(), text(j7.out) + text(j7.err));

	// matugen, which, find, secret-tool, nmcli device show, hyprctl binds
	auto mat = run("matugen", {"--source-color-index", "0", "color", "hex", "#6750a4", "-m", "dark", "--json", "hex", "--dry-run"});
	check("matugen leading flags + JSON", mat.code == 0 && QJsonDocument::fromJson(mat.out).object().value("colors").toObject().contains("dark"), text(mat.err));
	auto wh = run("which", {"checkupdates"});
	check("which resolves shim command", wh.code == 0 && !text(wh.out).trimmed().isEmpty(), text(wh.out));
	auto stStore = run("secret-tool", {"store", "--label=Test", "application", "ii", "key", "gemini"}, "sk-test-123\n");
	auto stLook = run("secret-tool", {"lookup", "key", "gemini", "application", "ii"});
	check("secret-tool store/lookup roundtrip", stStore.code == 0 && stLook.code == 0 && text(stLook.out) == "sk-test-123", text(stLook.out));
	auto nmShow = run("nmcli", {"device", "show"});
	check("nmcli device show includes GENERAL.TYPE", nmShow.code == 0 && text(nmShow.out).contains("GENERAL.TYPE"), text(nmShow.out).left(80));
	auto hbinds = run("hyprctl", {"-j", "binds"});
	check("hyprctl -j binds returns array", hbinds.code == 0 && QJsonDocument::fromJson(hbinds.out).isArray() && !QJsonDocument::fromJson(hbinds.out).array().isEmpty(), text(hbinds.out).left(80));
	auto baseLst = run("cat", {"/usr/share/X11/xkb/rules/base.lst"});
	check("base.lst layout section ends with blank line", text(baseLst.out).contains("\n\n! variant"), text(baseLst.out).right(40));

	// built-in shell
	auto s1 = sh(R"T(echo "a b c $(echo 5) $(echo 10)")T");
	check("minish $(..) inside quotes", text(s1.out) == "a b c 5 10\n", text(s1.out) + text(s1.err));
	auto s2 = sh("false && echo no || echo yes");
	check("minish && ||", text(s2.out) == "yes\n", text(s2.out));
	auto s3 = sh(R"T(test "$(echo '{"int":1}' | jq ".int")" -ne 0)T");
	check("minish test + pipe into jq (GameMode string)", s3.code == 0, QString::number(s3.code) + text(s3.err));
	auto s4 = sh("X=5; echo $X ${X} > /dev/null; echo done 2>&1");
	check("minish vars, redirection to /dev/null", text(s4.out) == "done\n", text(s4.out));
	auto s5 = sh("echo hello | wc -l");
	check("minish pipe into a handler", text(s5.out).trimmed() == "1", text(s5.out));
	check("minish rejects if/for blocks", !minishUnsupported("if true; then echo x; fi").isEmpty() && minishUnsupported("pidof yay || ls /x").isEmpty(), {});

	// --check helpers
	auto words = commandsInShellString("nmcli -t -f NAME c show --active | head -1");
	check("commandsInShellString", words == QStringList {"nmcli", "head"}, words.join(','));
	auto words2 = commandsInShellString(R"T(echo "$(pidof kded6);$(pidof mako dunst)")T");
	check("commandsInShellString $(..)", words2 == QStringList {"pidof"}, words2.join(','));
	check("classify hyprctl -> shim", classifyCommand("hyprctl") == "shim", classifyCommand("hyprctl"));

	// Desktop Studio palette export + caelestia CLI (temp XDG dirs, never the real profile).
	{
		const QJsonObject theme {{"background", "#161616"}, {"panel", "#202020"}, {"text", "#f2f2f2"}, {"muted", "#b7b7b7"},
		                         {"border", "#454545"}, {"accent", "#4f8cff"}, {"accent2", "#9a7cff"}};
		auto colours = palette::caelestiaColours(theme, {});
		check("palette: theme -> caelestia colours", colours.value("primary").toString() == "4f8cff" && colours.value("background").toString() == "161616"
		          && colours.value("surfaceContainer").toString() == "202020" && colours.contains("term15"),
		      QString::number(colours.size()) + " colours");
		auto mat = palette::matugenColors(colours);
		check("palette: matugen colors.json keys", mat.value("on_primary_container").toString().startsWith('#') && mat.value("surface_container_high").toString().size() == 7, {});
		auto home = base + "/palette-home";
		QDir(home).removeRecursively();
		check("palette: export writes scheme.json + colors.json", palette::exportTo(home, theme)
		          && QFileInfo::exists(home + "/.local/state/caelestia/scheme.json")
		          && QFileInfo::exists(home + "/.local/state/quickshell/user/generated/colors.json"), home);
		caelestiaSelfTest(check, base + "/caelestia-cli");
	}

	// Windows apps (AppsFolder) for DesktopEntries + icons; nothing is launched.
	{
		auto n = qmlhost::apps::appCount();
		check("apps: AppsFolder enumerated for DesktopEntries", n > 0, QString::number(n) + " app(s)");
	}

	// handlers
	auto cat = run("cat", {"/proc/meminfo"});
	check("cat /proc/meminfo", text(cat.out).startsWith("MemTotal:"), text(cat.out).left(40));
	auto date = run("date", {"+%Y"});
	check("date +%Y", text(date.out).trimmed().size() == 4, text(date.out));
	auto copy = run("wl-copy", {}, "qmlhost self-test");
	auto paste = run("wl-paste", {"-n"});
	check("wl-copy | wl-paste (dry run: host memory, not the clipboard)", copy.code == 0 && text(paste.out) == "qmlhost self-test", text(paste.out));
	auto hist = run("cliphist", {"list"});
	check("cliphist list sees wl-copy", text(hist.out).contains("qmlhost self-test"), text(hist.out).left(80));
	auto power = run("systemctl", {"poweroff"});
	auto lock = run("loginctl", {"lock-session"});
	check("systemctl poweroff / loginctl lock-session are dry-run no-ops", power.code == 0 && lock.code == 0, {});
	auto warp = run("warp-cli", {"status"});
	check("warp-cli reports not installed (or the real client)", warp.code == 127 || warp.code == 0, text(warp.err));
	auto hv = run("hyprctl", {"version", "-j"}, {}, false);
	check("hyprctl -j version", QJsonDocument::fromJson(hv.out).object().contains("tag"), text(hv.out).left(60));
	auto hopt = run("hyprctl", {"getoption", "animations:enabled", "-j"}, {}, false);
	check("hyprctl getoption -j", QJsonDocument::fromJson(hopt.out).object()["int"].toInt() == 1, text(hopt.out));

	// ---- ds-shim standalone (no host): forwards to QmlHostCore --shim-exec -----------------
	auto shim = shimExe();
	auto env = QProcessEnvironment::systemEnvironment();
	env.remove("QMLHOST_SHIM_PIPE");
	env.insert("QMLHOST_CORE_EXE", QDir::toNativeSeparators(coreExe()));
	env.insert("QMLHOST_SHIM_DRYRUN", "1");
	if (shim.isEmpty()) check("ds-shim.exe deployed next to QmlHostCore.exe", false, QFileInfo(coreExe()).absolutePath());
	else {
		auto r = spawn(shim, {"jq", "-r", ".a"}, R"({"a":"via ds-shim"})", env);
		check("ds-shim (standalone) jq via stdin", r.code == 0 && r.out.trimmed() == "via ds-shim", r.out + r.err);
	}

	// ---- end to end under --render: Process -> resolver -> ds-shim -> pipe -> handlers ---------
	auto dir = base + "/commands-e2e";
	QDir(dir).removeRecursively();
	QDir().mkpath(dir + "/cfg");
	auto out = dir + "/out";
	QDir().mkpath(out);
	QFile qml(dir + "/cfg/shell.qml");
	if (!qml.open(QFile::WriteOnly)) { check("commands: write e2e config", false, dir); return; }
	qml.write(QString(R"(import QtQuick
import Quickshell
import Quickshell.Io
ShellRoot {
	FileView { id: direct; path: "%1/direct.json" }
	Process {
		running: true
		command: ["hyprctl", "-j", "activeworkspace"]
		stdout: StdioCollector { onStreamFinished: direct.setText(this.text) }
	}
	Process {
		running: true
		command: ["bash", "-c", "hyprctl -j monitors | jq -r '.[0].name' > '%1/bash.txt'; echo e2e | wl-copy; wl-paste > '%1/clip.txt'; nmcli radio wifi > '%1/wifi.txt'"]
	}
	Process {
		running: true
		command: ["sh", "-c", "echo \"a b c $(brightnessctl g) $(brightnessctl m)\" > '%1/sh.txt'"]
	}
	FileView { id: bwatch; path: "%1/bwatch.txt" }
	property string bwatchText
	Process {
		running: true
		command: ["brightnessctl", "watch"]
		stdout: SplitParser { onRead: data => { bwatchText += data.trim() + ";"; bwatch.setText(bwatchText); } }
	}
}
)").arg(out).toUtf8());
	qml.close();
	auto renv = QProcessEnvironment::systemEnvironment();
	auto rr = spawn(coreExe(), {"--render", dir + "/cfg", out + "/e2e.png", "--fake-data", "--time", "2500"}, {}, renv, 90000);
	auto directWs = QJsonDocument::fromJson(readFile(out + "/direct.json").toUtf8()).object();
	check("e2e: Process [hyprctl -j activeworkspace] via ds-shim + pipe", rr.code == 0 && directWs.contains("id"), readFile(out + "/direct.json").left(80) + rr.err.right(200));
	if (!gitBash().isEmpty()) {
		check("e2e: Git bash finds hyprctl/jq/wl-copy/nmcli in the shim dir", readFile(out + "/bash.txt").trimmed() == "DP-1"
		          && readFile(out + "/clip.txt").trimmed() == "e2e" && !readFile(out + "/wifi.txt").trimmed().isEmpty(),
		      readFile(out + "/bash.txt") + "|" + readFile(out + "/clip.txt") + "|" + readFile(out + "/wifi.txt"));
	}
	check("e2e: sh -c with $(brightnessctl g) (fake data)", readFile(out + "/sh.txt").trimmed() == "a b c 60 100", readFile(out + "/sh.txt"));
	// Brightness changed by Windows (Fn keys): the stream reports each change (fake: 60, then 70).
	check("e2e: Process [brightnessctl watch] streams brightness changes", readFile(out + "/bwatch.txt").trimmed() == "60 100;70 100;",
	      readFile(out + "/bwatch.txt"));

	// Same config without Git bash: everything goes through the built-in interpreter.
	auto nenv = renv;
	nenv.insert("QMLHOST_BASH", "none");
	QFile::remove(out + "/sh.txt");
	QFile::remove(out + "/bash.txt");
	auto rn = spawn(coreExe(), {"--render", dir + "/cfg", out + "/e2e-nobash.png", "--fake-data", "--time", "2500"}, {}, nenv, 90000);
	check("e2e (no Git bash): built-in shell runs both strings", rn.code == 0 && readFile(out + "/sh.txt").trimmed() == "a b c 60 100"
	          && readFile(out + "/bash.txt").trimmed() == "DP-1",
	      readFile(out + "/sh.txt") + "|" + readFile(out + "/bash.txt") + rn.err.right(200));
}

} // namespace qmlhost::commands
