// --self-test: the `caelestia` CLI port, the dynamic scheme generator and the launcher helpers.
// Runs in a temp HOME with QMLHOST_SHIM_DRYRUN=1: no Windows wallpaper change, screenshot,
// calculator window or lock. The Windows wallpaper is read before and after to prove it.
#include <qdir.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qimage.h>
#include <qjsondocument.h>
#include <qjsonobject.h>
#include <qpainter.h>

#include <windows.h>

#include "commands.hpp"
#include "material.hpp"

namespace qmlhost::commands {

namespace {

QString text(const QByteArray& b) { return QString::fromUtf8(b); }

QString readAll(const QString& path) {
	QFile f(path);
	return f.open(QFile::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

QJsonObject schemeJson(const QString& home) {
	return QJsonDocument::fromJson(readAll(home + "/.local/state/caelestia/scheme.json").toUtf8()).object();
}

QString windowsWallpaper() {
	wchar_t buf[MAX_PATH] = {};
	SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, buf, 0);
	return QString::fromWCharArray(buf);
}

// Deterministic test wallpapers: a blue/teal one and a warm one (2560x1440, above the size filter).
QImage testImage(bool warm) {
	QImage img(2560, 1440, QImage::Format_RGB32);
	QPainter p(&img);
	QLinearGradient g(0, 0, 2560, 1440);
	if (warm) {
		g.setColorAt(0, QColor(0x5a, 0x1e, 0x0e));
		g.setColorAt(0.5, QColor(0xd9, 0x6c, 0x2b));
		g.setColorAt(1, QColor(0xf2, 0xc1, 0x6e));
	} else {
		g.setColorAt(0, QColor(0x0b, 0x1d, 0x3a));
		g.setColorAt(0.5, QColor(0x1f, 0x5f, 0xa8));
		g.setColorAt(1, QColor(0x37, 0xb3, 0xa6));
	}
	p.fillRect(img.rect(), g);
	p.setBrush(warm ? QColor(0x8c, 0x2f, 0x39) : QColor(0xe0, 0x8e, 0x2b));
	p.setPen(Qt::NoPen);
	p.drawEllipse(QPoint(1700, 600), 300, 300);
	p.end();
	return img;
}

} // namespace

void caelestiaSelfTest(const std::function<void(const QString&, bool, const QString&)>& check, const QString& base) {
	// Golden colour checks of the generator against materialyoucolor v3.0.4 (material.cpp).
	material::selfTest(check);

	auto home = base + "/home";
	QDir(base).removeRecursively();
	QDir().mkpath(home);
	const QList<QByteArray> vars {"HOME", "XDG_STATE_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_CONFIG_HOME", "XDG_PICTURES_DIR",
	                              "CAELESTIA_WALLPAPERS_DIR", "DESKTOPSTUDIO_LAYOUT", "QMLHOST_CONFIG_DIR"};
	QList<QByteArray> saved;
	for (const auto& v: vars) saved << qgetenv(v.constData());
	qputenv("HOME", home.toUtf8());
	qputenv("XDG_STATE_HOME", (home + "/.local/state").toUtf8());
	qputenv("XDG_DATA_HOME", (home + "/.local/share").toUtf8());
	qputenv("XDG_CACHE_HOME", (home + "/.cache").toUtf8());
	qputenv("XDG_CONFIG_HOME", (home + "/.config").toUtf8());
	qunsetenv("XDG_PICTURES_DIR");
	qunsetenv("CAELESTIA_WALLPAPERS_DIR");
	qputenv("DESKTOPSTUDIO_LAYOUT", (base + "/no-layout.json").toUtf8()); // no palette scheme
	qunsetenv("QMLHOST_CONFIG_DIR");
	const auto winWallBefore = windowsWallpaper();

	// scheme list / get / set (bundled data, CLI defaults, argparse behaviour)
	auto names = text(run("caelestia", {"scheme", "list", "-n"}).out).split('\n', Qt::SkipEmptyParts);
	check("caelestia scheme list -n: bundled schemes + dynamic",
	      names.contains("catppuccin") && names.contains("gruvbox") && names.contains("rosepine") && names.contains("tokyonight") && names.last() == "dynamic"
	          && names.size() == 15,
	      names.join(' '));
	auto get0 = run("caelestia", {"scheme", "get", "-nfmv"});
	check("caelestia scheme get -nfmv: CLI default scheme", text(get0.out) == "catppuccin\nmocha\ndark\ntonalspot\n", text(get0.out));
	auto list = QJsonDocument::fromJson(run("caelestia", {"scheme", "list"}).out).object();
	check("caelestia scheme list: {name: {flavour: colours}}",
	      list.value("catppuccin").toObject().value("mocha").toObject().value("primary").toString().size() == 6
	          && list.value("gruvbox").toObject().keys() == QStringList({"hard", "medium", "soft"}) && list.contains("dynamic") && list.value("dynamic").toObject().isEmpty(),
	      QString::number(list.size()) + " schemes");
	auto multi = text(run("caelestia", {"scheme", "list", "-fv"}).out);
	check("caelestia scheme list -fv (multiple -> labelled lines)", multi.startsWith("Flavours: frappe latte macchiato mocha\nVariants: tonalspot vibrant"), multi);

	auto set1 = run("caelestia", {"scheme", "set", "-n", "gruvbox", "-f", "hard", "-m", "light"});
	auto get1 = run("caelestia", {"scheme", "get", "-n", "-f", "-m"});
	check("caelestia scheme set -n gruvbox -f hard -m light", set1.code == 0 && text(get1.out) == "gruvbox\nhard\nlight\n"
	          && schemeJson(home).value("colours").toObject().value("background").toString().size() == 6,
	      text(get1.out) + text(set1.err));
	auto set2 = run("caelestia", {"scheme", "set", "--name=rosepine"});
	check("caelestia scheme set --name=: flavour/mode fall back to the first valid", set2.code == 0
	          && text(run("caelestia", {"scheme", "get", "-nfm"}).out) == "rosepine\ndawn\nlight\n",
	      text(set2.err));
	check("caelestia scheme set: argparse choices (exit 2)",
	      run("caelestia", {"scheme", "set", "-m", "purple"}).code == 2 && run("caelestia", {"scheme", "set", "-v", "bogus"}).code == 2
	          && run("caelestia", {"scheme", "set", "-n", "nope"}).code == 2 && run("caelestia", {"scheme", "set", "-n"}).code == 2,
	      {});
	auto badFl = run("caelestia", {"scheme", "set", "-f", "mocha"});
	check("caelestia scheme set -f <flavour of another scheme> -> error", badFl.code == 1 && text(badFl.err).contains("Invalid scheme flavour"), text(badFl.err));
	auto dynNoWall = run("caelestia", {"scheme", "set", "-n", "dynamic"});
	check("caelestia scheme set -n dynamic without a wallpaper -> error", dynNoWall.code == 1 && text(dynNoWall.err).contains("No wallpaper set"), text(dynNoWall.err));

	// user scheme files override/extend the bundled data
	QDir().mkpath(home + "/.local/share/caelestia/schemes/test/default");
	QFile sf(home + "/.local/share/caelestia/schemes/test/default/dark.txt");
	if (sf.open(QFile::WriteOnly)) sf.write("primary ff0000\nbackground #000000\n");
	sf.close();
	auto set3 = run("caelestia", {"scheme", "set", "-n", "test"});
	check("caelestia scheme: user files in $XDG_DATA_HOME/caelestia/schemes", set3.code == 0
	          && schemeJson(home).value("colours").toObject().value("background").toString() == "000000" && schemeJson(home).value("mode").toString() == "dark",
	      text(set3.err));

	// wallpaper -f / -p / -r and the dynamic scheme
	auto walls = home + "/Pictures/Wallpapers";
	QDir().mkpath(walls + "/sub");
	testImage(false).save(walls + "/blue.png");
	testImage(true).save(walls + "/sub/warm.jpg", "JPG", 92);
	QImage(320, 200, QImage::Format_RGB32).save(walls + "/tiny.png"); // below the size filter
	auto none = run("caelestia", {"wallpaper"});
	check("caelestia wallpaper (unset)", text(none.out) == "No wallpaper set\n", text(none.out));
	auto wf = run("caelestia", {"wallpaper", "-f", walls + "/blue.png"});
	check("caelestia wallpaper -f: path.txt + thumbnail.jpg", wf.code == 0
	          && readAll(home + "/.local/state/caelestia/wallpaper/path.txt") == QFileInfo(walls + "/blue.png").absoluteFilePath()
	          && QImage(home + "/.local/state/caelestia/wallpaper/thumbnail.jpg").size() == QSize(128, 72),
	      text(wf.err));
	check("caelestia wallpaper -f keeps a non-dynamic scheme", schemeJson(home).value("name").toString() == "test", {});

	auto dyn = run("caelestia", {"scheme", "set", "-n", "dynamic", "-v", "tonalspot", "-m", "dark"});
	auto tonal = schemeJson(home).value("colours").toObject();
	check("caelestia scheme set -n dynamic: colours from the wallpaper", dyn.code == 0 && tonal.size() == 120 && tonal.contains("primary_paletteKeyColor")
	          && tonal.contains("term15") && tonal.contains("klinkSelection") && tonal.value("success").toString() == "B5CCBA",
	      text(dyn.err) + " " + QString::number(tonal.size()) + " keys, primary " + tonal.value("primary").toString());
	auto vib = run("caelestia", {"scheme", "set", "-v", "vibrant"});
	auto vibrant = schemeJson(home).value("colours").toObject();
	check("caelestia scheme set -v vibrant regenerates", vib.code == 0 && schemeJson(home).value("variant").toString() == "vibrant"
	          && vibrant.value("primary") != tonal.value("primary"),
	      "tonalspot " + tonal.value("primary").toString() + " vibrant " + vibrant.value("primary").toString());
	auto light = run("caelestia", {"scheme", "set", "-m", "light"});
	check("caelestia scheme set -m light (dynamic)", light.code == 0 && schemeJson(home).value("mode").toString() == "light"
	          && schemeJson(home).value("colours").toObject().value("success").toString() == "4F6354",
	      text(light.err));
	// Stable golden values for the fixed test image (Qt's JPEG codec; see material.cpp for the
	// generator goldens computed with the Python reference).
	auto thumbImg = material::thumbnail(testImage(false));
	auto score = material::scoreThumbnail(thumbImg);
	check("dynamic: score of the test wallpaper", QString::number(score, 16) == "ffec8118", QString::number(score, 16));
	check("dynamic: smart options of the test wallpaper",
	      material::smartVariant(thumbImg) == "tonalspot" && material::smartMode(thumbImg) == "dark",
	      material::smartVariant(thumbImg) + " " + material::smartMode(thumbImg));

	auto prev = QJsonDocument::fromJson(run("caelestia", {"wallpaper", "-p", walls + "/sub/warm.jpg"}).out).object();
	check("caelestia wallpaper -p: preview scheme (smart mode/variant)", prev.value("name").toString() == "dynamic"
	          && prev.value("colours").toObject().size() == 120 && !prev.value("variant").toString().isEmpty()
	          && schemeJson(home).value("variant").toString() == "vibrant",
	      QString::fromUtf8(QJsonDocument(prev).toJson(QJsonDocument::Compact)).left(120));
	auto wr = run("caelestia", {"wallpaper", "-r", "-t", "0.3"});
	check("caelestia wallpaper -r: another image above the size filter", wr.code == 0
	          && readAll(home + "/.local/state/caelestia/wallpaper/path.txt").endsWith("/sub/warm.jpg"),
	      text(wr.err) + readAll(home + "/.local/state/caelestia/wallpaper/path.txt"));
	check("caelestia wallpaper -f (smart): dynamic follows the image's mode/variant",
	      schemeJson(home).value("mode").toString() == prev.value("mode").toString() && schemeJson(home).value("variant").toString() == prev.value("variant").toString(),
	      schemeJson(home).value("mode").toString() + " " + schemeJson(home).value("variant").toString());
	auto wrN = run("caelestia", {"wallpaper", "-r", walls, "--no-smart", "-t", "0.3"});
	check("caelestia wallpaper -r DIR --no-smart -t", wrN.code == 0 && readAll(home + "/.local/state/caelestia/wallpaper/path.txt").endsWith("/blue.png"), text(wrN.err));
	auto bad = run("caelestia", {"wallpaper", "-f", walls + "/missing.png"});
	check("caelestia wallpaper -f <missing> -> error", bad.code == 1 && text(bad.err).contains("not a valid image"), text(bad.err));
	check("caelestia wallpaper: Windows wallpaper untouched in the self-test", windowsWallpaper() == winWallBefore, windowsWallpaper());

	// other subcommands
	check("caelestia screenshot (dry run)", run("caelestia", {"screenshot"}).code == 0 && !QDir(home + "/Pictures/Screenshots").exists(), {});
	check("caelestia screenshot -r bad -> exit 2", run("caelestia", {"screenshot", "-r", "nonsense"}).code == 2, {});
	auto rec = run("caelestia", {"record"});
	check("caelestia record -> not supported message", rec.code == 1 && text(rec.err).contains("not supported on Windows"), text(rec.err));
	check("caelestia toggle -> special workspaces message", run("caelestia", {"toggle", "music"}).code == 1, {});
	auto shellNoHost = run("caelestia", {"shell", "nexus", "open"}, {}, false);
	check("caelestia shell <msg> -> qs ipc call (no host: error)", shellNoHost.code == 1 && text(shellNoHost.err).contains("No running"), text(shellNoHost.err));

	// launcher calculator + lock (dry)
	auto q = run("qalc", {"-t", "2+3*4"});
	check("qalc -t 2+3*4", q.code == 0 && text(q.out).trimmed() == "14", text(q.out) + text(q.err));
	check("foot fish -C \"exec qalc -i ...\" -> Windows Calculator (dry)", run("foot", {"fish", "-C", "exec qalc -i '1+1'"}).code == 0, {});
	check("loginctl lock-session (dry)", run("loginctl", {"lock-session"}).code == 0, {});
	// lockMode routing: "shell" never reaches LockWorkStation, with or without caelestia's handler.
	check("loginctl lock-session route by lockMode (shell: shell lock / IPC, windows: LockWorkStation only without a shell handler)",
	      lockRoute(true, "shell") == LockRoute::ShellHandler && lockRoute(false, "shell") == LockRoute::ShellIpc
	          && lockRoute(true, "windows") == LockRoute::ShellHandler && lockRoute(false, "windows") == LockRoute::Windows,
	      {});
	{
		auto shot = base + "/swappy-in.png";
		QImage px(4, 4, QImage::Format_RGB32);
		px.fill(Qt::red);
		px.save(shot);
		auto ok = run("swappy", {"-f", shot});
		auto missing = run("swappy", {});
		check("swappy -f FILE (area picker save, dry) / missing -f -> exit 1",
		      ok.code == 0 && missing.code == 1 && !QDir(home + "/Pictures/Screenshots").exists(), text(ok.err) + text(missing.err));
	}

	for (int i = 0; i < vars.size(); i++) {
		if (saved[i].isNull()) qunsetenv(vars[i].constData());
		else qputenv(vars[i].constData(), saved[i]);
	}
}

} // namespace qmlhost::commands
