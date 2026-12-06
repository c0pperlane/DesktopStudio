// `caelestia` CLI (caelestia-dots/cli @ea4cc5e, GPL-3), ported for the caelestia shell on Windows.
// Reference: qmlhost\.fixtures\caelestia-cli\src\caelestia (parser.py, subcommands\*, utils\*).
//
//   caelestia scheme list [-n] [-f] [-m] [-v]      no flag: JSON {name: {flavour: colours}} (current mode)
//   caelestia scheme get [-n] [-f] [-m] [-v]       fields one per line in n f m v order; no flag: summary
//   caelestia scheme set [--notify] [-r] [-n NAME] [-f FLAVOUR] [-m dark|light] [-v VARIANT]
//   caelestia wallpaper                            current wallpaper path ("No wallpaper set")
//   caelestia wallpaper -f FILE [-N]               set it: state\wallpaper\path.txt + thumbnail.jpg,
//                                                  dynamic scheme from the image, Windows wallpaper
//   caelestia wallpaper -r [DIR] [-n] [-t T] [-N]  random wallpaper (size filter like the CLI)
//   caelestia wallpaper -p [FILE] [-N]             print the dynamic scheme for an image (preview)
//   caelestia shell [-s] <target> <function> [args] -> qs ipc call (the running shell's IpcHandlers)
//   caelestia screenshot [-r [REGION]] [-f]        focused monitor -> Screenshots folder + clipboard
//   caelestia record | toggle | resizer | clipboard | emoji | install | update  -> message, exit 1
// plus `qalc` and terminal-emulator names (foot, kitty, ...) used by the launcher's calculator.
//
// Schemes: the CLI's bundled data (src\compat\caelestia\schemes, embedded as
// :/qmlhost/caelestia/schemes), files in $XDG_DATA_HOME\caelestia\schemes\<name>\<flavour>\<mode>.txt
// (override and extend it), the built-in "desktopstudio" scheme from the Desktop Studio palette
// (layout.json `theme`, read-only) and "dynamic" (material.cpp, from the wallpaper thumbnail).
//
// Windows side effects (never under dryRun(): --render and the self-test):
//  - `wallpaper -f/-r` also sets the Windows desktop wallpaper (IDesktopWallpaper, all monitors)
//    unless turned off (home\.config\qmlhost\wallpapers.json "setWindowsWallpaper": false,
//    shell.json "syncWindowsWallpaper": false or QMLHOST_SYNC_WALLPAPER=0). The shell's own
//    fallback image (a file inside the config folder) is never pushed to Windows.
//  - `screenshot` writes a PNG to CAELESTIA_SCREENSHOTS_DIR or the Windows Screenshots folder
//    and copies it to the clipboard.
#include <algorithm>
#include <optional>

#include <qbuffer.h>
#include <qcryptographichash.h>
#include <qdatetime.h>
#include <qdir.h>
#include <qdiriterator.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qimage.h>
#include <qimagereader.h>
#include <qjsonarray.h>
#include <qjsondocument.h>
#include <qjsonobject.h>
#include <qmutex.h>
#include <qprocess.h>
#include <qrandom.h>
#include <qregularexpression.h>
#include <qsavefile.h>
#include <qset.h>

#include <windows.h>
// windows.h first
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <winioctl.h>

#include "caelestia_auto.hpp"
#include "commands.hpp"
#include "material.hpp"
#include "palette.hpp"

namespace qmlhost::commands {

namespace {

// ---- paths (utils/paths.py) ----------------------------------------------------------------
QString homeDir() {
	auto home = qEnvironmentVariable("HOME");
	if (home.isEmpty()) home = QDir::homePath();
	return QDir::fromNativeSeparators(home);
}
QString envDir(const char* var, const QString& homeSuffix) {
	auto v = qEnvironmentVariable(var);
	if (!v.isEmpty()) return QDir::fromNativeSeparators(v);
	return homeDir() + homeSuffix;
}
QString stateDir() { return envDir("XDG_STATE_HOME", "/.local/state") + "/caelestia"; }
QString cacheDir() { return envDir("XDG_CACHE_HOME", "/.cache") + "/caelestia"; }
QString configDir() { return envDir("XDG_CONFIG_HOME", "/.config") + "/caelestia"; }
QString userSchemesDir() { return envDir("XDG_DATA_HOME", "/.local/share") + "/caelestia/schemes"; }
const QString kBundledSchemes = QStringLiteral(":/qmlhost/caelestia/schemes");
QString schemePath() { return stateDir() + "/scheme.json"; }
QString wallpaperPathFile() { return stateDir() + "/wallpaper/path.txt"; }
QString wallpaperThumbFile() { return stateDir() + "/wallpaper/thumbnail.jpg"; }
QString picturesDir() { return envDir("XDG_PICTURES_DIR", "/Pictures"); }
QJsonObject readJson(const QString& path);

// What the shell lists (utils/Paths.qml wallsdir): CAELESTIA_WALLPAPERS_DIR, else the shell
// config's paths.wallpaperDir (~ and $HOME expanded), else ~/Pictures/Wallpapers.
QString wallpapersDir() {
	auto v = qEnvironmentVariable("CAELESTIA_WALLPAPERS_DIR");
	if (!v.isEmpty()) return QDir::fromNativeSeparators(v);
	auto cfg = readJson(envDir("XDG_CONFIG_HOME", "/.config") + "/caelestia/shell.json");
	auto dir = cfg.value("paths").toObject().value("wallpaperDir").toString();
	if (!dir.isEmpty()) {
		dir.replace(QRegularExpression(R"RE(~|(\$(\{?)HOME(\}?))+)RE"), homeDir());
		return QDir::fromNativeSeparators(dir);
	}
	return picturesDir() + "/Wallpapers";
}

QString knownFolder(REFKNOWNFOLDERID id) {
	PWSTR path = nullptr;
	QString out;
	if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &path))) out = QDir::fromNativeSeparators(QString::fromWCharArray(path));
	CoTaskMemFree(path);
	return out;
}

// Real Windows folder (the fake HOME's Pictures is not where people look for screenshots).
QString screenshotsDir() {
	auto v = qEnvironmentVariable("CAELESTIA_SCREENSHOTS_DIR");
	if (!v.isEmpty()) return QDir::fromNativeSeparators(v);
	auto k = knownFolder(FOLDERID_Screenshots);
	if (!k.isEmpty()) return k;
	auto pics = knownFolder(FOLDERID_Pictures);
	return (pics.isEmpty() ? picturesDir() : pics) + "/Screenshots";
}

QJsonObject readJson(const QString& path) {
	QFile f(path);
	if (!f.open(QFile::ReadOnly)) return {};
	return QJsonDocument::fromJson(f.readAll()).object();
}

bool writeFile(const QString& path, const QByteArray& data) {
	QDir().mkpath(QFileInfo(path).absolutePath());
	QSaveFile f(path);
	return f.open(QFile::WriteOnly) && f.write(data) == data.size() && f.commit();
}

QString sha256File(const QString& path) {
	QFile f(path);
	if (!f.open(QFile::ReadOnly)) return {};
	QCryptographicHash h(QCryptographicHash::Sha256);
	h.addData(&f);
	return QString::fromLatin1(h.result().toHex());
}

// Error raised by a CLI step (Python raises ValueError; the CLI then exits 1 with a traceback).
struct CliError {
	QString message;
	QString notifyTitle; // with --notify: a critical notification
	QString notifyBody;
};

// ---- scheme data (utils/scheme.py) -----------------------------------------------------------
// "key hex" lines (the CLI's scheme files) or JSON (a scheme.json-like object or a colour map).
QJsonObject readColours(const QString& file) {
	QFile f(file);
	if (!f.open(QFile::ReadOnly)) return {};
	auto data = f.readAll();
	if (file.endsWith(".json")) {
		auto o = QJsonDocument::fromJson(data).object();
		auto colours = o.contains("colours") ? o.value("colours").toObject() : o;
		QJsonObject clean;
		for (auto it = colours.begin(); it != colours.end(); ++it) {
			auto v = it.value().toString();
			if (v.startsWith('#')) v = v.mid(1);
			clean[it.key()] = v;
		}
		return clean;
	}
	QJsonObject o;
	for (const auto& raw: QString::fromUtf8(data).split('\n')) {
		auto parts = raw.trimmed().split(' ', Qt::SkipEmptyParts);
		if (parts.size() < 2 || parts[0].startsWith('#')) continue;
		auto v = parts[1];
		if (v.startsWith('#')) v = v.mid(1);
		o[parts[0]] = v;
	}
	return o;
}

QStringList subdirs(const QString& dir) {
	return QDir(dir).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
}
QStringList modeFiles(const QString& dir) {
	QStringList out;
	for (const auto& fi: QDir(dir).entryInfoList({"*.txt", "*.json"}, QDir::Files, QDir::Name)) out << fi.completeBaseName();
	return out;
}
QStringList unite(QStringList a, const QStringList& b) {
	for (const auto& x: b)
		if (!a.contains(x)) a << x;
	std::sort(a.begin(), a.end());
	return a;
}

bool paletteAvailable() { return !palette::readTheme(palette::layoutPath()).isEmpty(); }

QStringList schemeNames() {
	auto names = unite(subdirs(kBundledSchemes), subdirs(userSchemesDir()));
	names.removeAll("dynamic");
	if (!names.contains("desktopstudio") && paletteAvailable()) names << "desktopstudio";
	names << "dynamic";
	return names;
}

bool isFileScheme(const QString& name) {
	return QDir(userSchemesDir() + "/" + name).exists() || QDir(kBundledSchemes + "/" + name).exists();
}

QStringList schemeFlavours(const QString& name) {
	if (name == "dynamic") return {"default", "hard"};
	if (name == "desktopstudio" && !isFileScheme(name)) return {"default"};
	return unite(subdirs(kBundledSchemes + "/" + name), subdirs(userSchemesDir() + "/" + name));
}

QStringList schemeModes(const QString& name, const QString& flavour) {
	if (name == "dynamic") return {"light", "dark"};
	if (name == "desktopstudio" && !isFileScheme(name)) return {"dark", "light"};
	auto rel = "/" + name + "/" + flavour;
	return unite(modeFiles(kBundledSchemes + rel), modeFiles(userSchemesDir() + rel));
}

QString colourFile(const QString& name, const QString& flavour, const QString& mode) {
	for (const auto& root: {userSchemesDir(), kBundledSchemes})
		for (const auto* ext: {".txt", ".json"}) {
			auto f = root + "/" + name + "/" + flavour + "/" + mode + ext;
			if (QFileInfo::exists(f)) return f;
		}
	return {};
}

struct Scheme {
	QString name;
	QString flavour;
	QString mode;
	QString variant;
	QJsonObject colours;
	bool notify = false;
};

// ---- dynamic colours (utils/material/__init__.py, utils/wallpaper.py) ------------------------
struct Thumb {
	QImage image;   // decoded thumbnail (what the CLI quantizes)
	QString path;   // cached thumbnail.jpg
};

QStringList imageExtensions() { return {"jpg", "jpeg", "png", "webp", "tif", "tiff", "gif"}; }
QStringList videoExtensions() { return {"mp4", "mkv", "webm", "mov", "avi"}; }
bool isVideo(const QString& path) { return videoExtensions().contains(QFileInfo(path).suffix().toLower()); }
bool isValidWallpaper(const QString& path) {
	auto suffix = QFileInfo(path).suffix().toLower();
	return QFileInfo(path).isFile() && (imageExtensions().contains(suffix) || videoExtensions().contains(suffix));
}

// get_thumb: cache\wallpapers\<sha256>\thumbnail.jpg (128x128 box, nearest, JPEG q75).
std::optional<Thumb> thumbFor(const QString& wall, QString* error) {
	auto hash = sha256File(wall);
	if (hash.isEmpty()) {
		*error = "cannot read " + QDir::toNativeSeparators(wall);
		return std::nullopt;
	}
	Thumb t;
	t.path = cacheDir() + "/wallpapers/" + hash + "/thumbnail.jpg";
	if (QFileInfo::exists(t.path)) {
		t.image = QImage(t.path).convertToFormat(QImage::Format_RGB32);
		if (!t.image.isNull()) return t;
	}
	QImageReader reader(wall); // first frame for GIFs
	reader.setAutoTransform(true);
	auto img = reader.read();
	if (img.isNull()) {
		*error = "cannot decode " + QDir::toNativeSeparators(wall) + " (" + reader.errorString() + ")";
		return std::nullopt;
	}
	QByteArray jpeg;
	t.image = material::thumbnail(img, &jpeg);
	if (jpeg.isEmpty()) {
		QBuffer buf(&jpeg);
		buf.open(QIODevice::WriteOnly);
		t.image.save(&buf, "PNG");
	}
	writeFile(t.path, jpeg);
	return t;
}

// get_colours_for_image(thumbnail, scheme): score the thumbnail, generate the scheme.
QJsonObject dynamicColours(const QImage& thumb, const Scheme& s) {
	auto primary = material::scoreThumbnail(thumb);
	return material::generate(primary, s.variant, s.mode, s.flavour);
}

QJsonObject dynamicColoursFromStateThumb(const Scheme& s) {
	QImage thumb(wallpaperThumbFile());
	if (thumb.isNull()) {
		throw CliError {"No wallpaper set. Please set a wallpaper via `caelestia wallpaper` before setting a dynamic scheme.",
		                "Unable to set dynamic scheme",
		                "No wallpaper set. Please set a wallpaper via `caelestia wallpaper` before setting a dynamic scheme."};
	}
	return dynamicColours(thumb.convertToFormat(QImage::Format_RGB32), s);
}

// Scheme._update_colours
void updateColours(Scheme& s) {
	if (s.name == "dynamic") {
		s.colours = dynamicColoursFromStateThumb(s);
		return;
	}
	if (s.name == "desktopstudio" && !isFileScheme(s.name)) {
		auto theme = palette::readTheme(palette::layoutPath());
		if (theme.isEmpty()) throw CliError {"Desktop Studio palette not available (no theme in layout.json)", {}, {}};
		s.colours = palette::caelestiaColours(theme, s.mode);
		return;
	}
	auto file = colourFile(s.name, s.flavour, s.mode);
	if (file.isEmpty())
		throw CliError {QString("No colours for scheme %1 %2 %3").arg(s.name, s.flavour, s.mode), {}, {}};
	s.colours = readColours(file);
}

void save(const Scheme& s) {
	QJsonObject o {{"name", s.name}, {"flavour", s.flavour}, {"mode", s.mode}, {"variant", s.variant}, {"colours", s.colours}};
	if (!writeFile(schemePath(), QJsonDocument(o).toJson(QJsonDocument::Compact)))
		throw CliError {"could not write " + QDir::toNativeSeparators(schemePath()), {}, {}};
}

// get_scheme(): scheme.json, else the CLI default (catppuccin mocha dark tonalspot), saved.
Scheme loadScheme() {
	auto o = readJson(schemePath());
	Scheme s;
	if (!o.isEmpty() && o.contains("name") && o.value("colours").isObject()) {
		s.name = o.value("name").toString();
		s.flavour = o.value("flavour").toString();
		s.mode = o.value("mode").toString("dark");
		s.variant = o.value("variant").toString("tonalspot");
		s.colours = o.value("colours").toObject();
		return s;
	}
	s = Scheme {"catppuccin", "mocha", "dark", "tonalspot", {}};
	try {
		updateColours(s);
		save(s);
	} catch (const CliError&) {}
	return s;
}

void raise(const Scheme& s, const QString& title, const QString& body, const QString& message) {
	throw CliError {message, s.notify ? title : QString(), body};
}

void setName(Scheme& s, const QString& name) {
	if (name == s.name) return;
	auto names = schemeNames();
	if (!names.contains(name))
		raise(s, "Unable to set scheme", QString("\"%1\" is not a valid scheme.\nValid schemes are: %2").arg(name, names.join(", ")),
		      "Invalid scheme name: " + name);
	s.name = name;
	auto flavours = schemeFlavours(s.name);
	if (!flavours.contains(s.flavour) && !flavours.isEmpty()) s.flavour = flavours.first();
	auto modes = schemeModes(s.name, s.flavour);
	if (!modes.contains(s.mode) && !modes.isEmpty()) s.mode = modes.first();
	updateColours(s);
	save(s);
}

void setFlavour(Scheme& s, const QString& flavour) {
	if (flavour == s.flavour) return;
	auto flavours = schemeFlavours(s.name);
	if (!flavours.contains(flavour))
		raise(s, "Unable to set scheme flavour",
		      QString("\"%1\" is not a valid flavour of scheme \"%2\".\nValid flavours are: %3").arg(flavour, s.name, flavours.join(", ")),
		      QString("Invalid scheme flavour: \"%1\". Valid flavours: %2").arg(flavour, flavours.join(", ")));
	s.flavour = flavour;
	auto modes = schemeModes(s.name, s.flavour);
	if (!modes.contains(s.mode) && !modes.isEmpty()) s.mode = modes.first();
	updateColours(s);
	save(s);
}

void setMode(Scheme& s, const QString& mode) {
	if (mode == s.mode) return;
	auto modes = schemeModes(s.name, s.flavour);
	if (!modes.contains(mode))
		raise(s, "Unable to set scheme mode", QString("Scheme \"%1 %2\" does not have a %3 mode.").arg(s.name, s.flavour, mode),
		      QString("Invalid scheme mode: \"%1\". Valid modes: %2").arg(mode, modes.join(", ")));
	s.mode = mode;
	updateColours(s);
	save(s);
}

void setVariant(Scheme& s, const QString& variant) {
	if (variant == s.variant) return;
	s.variant = variant;
	updateColours(s);
	save(s);
}

// ---- argument parsing (argparse subset) -------------------------------------------------------
// Expands "-nfv" to -n -f -v and "--name=x" to --name x. Short options that take a value
// (`valued`) keep an attached value: "-nfoo" -> -n foo.
QStringList normaliseArgs(const QStringList& args, const QString& valued = {}) {
	QStringList out;
	for (const auto& a: args) {
		if (a.startsWith("--") && a.contains('=')) {
			auto eq = a.indexOf('=');
			out << a.left(eq) << a.mid(eq + 1);
		} else if (a.size() > 2 && a.startsWith('-') && !a.startsWith("--") && !a.at(1).isDigit()) {
			for (int i = 1; i < a.size(); i++) {
				out << QString("-") + a[i];
				if (valued.contains(a[i]) && i + 1 < a.size()) {
					out << a.mid(i + 1);
					break;
				}
			}
		} else out << a;
	}
	return out;
}

void notifyCritical(const CliError& e) {
	if (e.notifyTitle.isEmpty()) return;
	run("notify-send", {"-u", "critical", e.notifyTitle, e.notifyBody});
}

int fail(Ctx& c, const QString& cmd, const CliError& e) {
	notifyCritical(e);
	c.eprintln("caelestia " + cmd + ": " + e.message);
	return 1;
}

// ---- scheme ------------------------------------------------------------------------------------
QString schemeSummary(const Scheme& s) {
	QString out = "Current scheme:\n    Name: " + s.name + "\n    Flavour: " + s.flavour + "\n    Mode: " + s.mode + "\n    Variant: "
	              + s.variant + "\n    Colours:";
	for (auto it = s.colours.begin(); it != s.colours.end(); ++it) out += "\n        " + it.key() + ": " + it.value().toString();
	return out;
}

int schemeList(Ctx& c, const QStringList& args) {
	bool names = false, flavours = false, modes = false, variants = false;
	for (const auto& a: args) {
		if (a == "-n" || a == "--names") names = true;
		else if (a == "-f" || a == "--flavours") flavours = true;
		else if (a == "-m" || a == "--modes") modes = true;
		else if (a == "-v" || a == "--variants") variants = true;
		else {
			c.eprintln("caelestia scheme list: unrecognized argument " + a);
			return 2;
		}
	}
	auto current = loadScheme();
	bool multiple = (names + flavours + modes + variants) > 1;
	auto printList = [&](const QString& label, const QStringList& values) {
		if (multiple) c.println(label + ": " + values.join(' '));
		else c.println(values.join('\n'));
	};
	if (names || flavours || modes || variants) {
		if (names) printList("Names", schemeNames());
		if (flavours) printList("Flavours", schemeFlavours(current.name));
		if (modes) printList("Modes", schemeModes(current.name, current.flavour));
		if (variants) printList("Variants", material::variants());
		return 0;
	}
	QJsonObject out;
	for (const auto& name: schemeNames()) {
		QJsonObject fl;
		for (const auto& flavour: schemeFlavours(name)) {
			Scheme s {name, flavour, current.mode, current.variant, current.colours};
			auto m = schemeModes(name, flavour);
			if (!m.contains(s.mode) && !m.isEmpty()) s.mode = m.first();
			try {
				updateColours(s);
				fl[flavour] = s.colours;
			} catch (const CliError&) {}
		}
		out[name] = fl;
	}
	c.println(QString::fromUtf8(QJsonDocument(out).toJson(QJsonDocument::Compact)));
	return 0;
}

int schemeGet(Ctx& c, const QStringList& args) {
	bool name = false, flavour = false, mode = false, variant = false;
	for (const auto& a: args) {
		if (a == "-n" || a == "--name") name = true;
		else if (a == "-f" || a == "--flavour") flavour = true;
		else if (a == "-m" || a == "--mode") mode = true;
		else if (a == "-v" || a == "--variant") variant = true;
		else {
			c.eprintln("caelestia scheme get: unrecognized argument " + a);
			return 2;
		}
	}
	auto s = loadScheme();
	if (!(name || flavour || mode || variant)) {
		c.println(schemeSummary(s));
		return 0;
	}
	if (name) c.println(s.name);
	if (flavour) c.println(s.flavour);
	if (mode) c.println(s.mode);
	if (variant) c.println(s.variant);
	return 0;
}

int schemeSet(Ctx& c, const QStringList& args) {
	QString name, flavour, mode, variant;
	bool notify = false, random = false;
	for (int i = 0; i < args.size(); i++) {
		const auto& a = args[i];
		auto value = [&]() -> std::optional<QString> {
			if (i + 1 >= args.size()) return std::nullopt;
			return args[++i];
		};
		std::optional<QString> v;
		if (a == "--notify") notify = true;
		else if (a == "-r" || a == "--random") random = true;
		else if (a == "-n" || a == "--name" || a == "-f" || a == "--flavour" || a == "-m" || a == "--mode" || a == "-v" || a == "--variant") {
			v = value();
			if (!v) {
				c.eprintln("caelestia scheme set: argument " + a + ": expected one argument");
				return 2;
			}
			if (a == "-n" || a == "--name") name = *v;
			else if (a == "-f" || a == "--flavour") flavour = *v;
			else if (a == "-m" || a == "--mode") mode = *v;
			else variant = *v;
		} else {
			c.eprintln("caelestia scheme set: unrecognized argument " + a);
			return 2;
		}
	}
	// argparse `choices`
	if (!name.isEmpty() && !schemeNames().contains(name)) {
		c.eprintln(QString("caelestia scheme set: argument -n/--name: invalid choice: '%1' (choose from %2)").arg(name, schemeNames().join(", ")));
		return 2;
	}
	if (!mode.isEmpty() && mode != "dark" && mode != "light") {
		c.eprintln("caelestia scheme set: argument -m/--mode: invalid choice: '" + mode + "' (choose from dark, light)");
		return 2;
	}
	if (!variant.isEmpty() && !material::variants().contains(variant)) {
		c.eprintln("caelestia scheme set: argument -v/--variant: invalid choice: '" + variant + "' (choose from " + material::variants().join(", ") + ")");
		return 2;
	}
	auto s = loadScheme();
	s.notify = notify;
	try {
		if (random) {
			auto names = schemeNames();
			auto* rng = QRandomGenerator::global();
			// The CLI may pick "dynamic" without a wallpaper; then it fails like the CLI does.
			s.name = names[rng->bounded(static_cast<int>(names.size()))];
			auto fl = schemeFlavours(s.name);
			s.flavour = fl.isEmpty() ? QString("default") : fl[rng->bounded(static_cast<int>(fl.size()))];
			auto md = schemeModes(s.name, s.flavour);
			s.mode = md.isEmpty() ? QString("dark") : md[rng->bounded(static_cast<int>(md.size()))];
			updateColours(s);
			save(s);
		} else if (!name.isEmpty() || !flavour.isEmpty() || !mode.isEmpty() || !variant.isEmpty()) {
			if (!name.isEmpty()) setName(s, name);
			if (!flavour.isEmpty()) setFlavour(s, flavour);
			if (!mode.isEmpty()) setMode(s, mode);
			if (!variant.isEmpty()) setVariant(s, variant);
		} else {
			c.println("No args given. Use --name, --flavour, --mode, --variant or --random to set a scheme");
		}
	} catch (const CliError& e) {
		return fail(c, "scheme set", e);
	}
	// apply_colours (utils/theme.py) writes Linux app themes (GTK, Qt, Hyprland, terminals...);
	// none of them apply on Windows.
	return 0;
}

int schemeCmd(Ctx& c, const QStringList& argsIn) {
	auto args = normaliseArgs(argsIn, "nfmv");
	auto verb = args.value(0);
	if (verb == "list") return schemeList(c, normaliseArgs(argsIn.mid(1)));
	if (verb == "get") return schemeGet(c, normaliseArgs(argsIn.mid(1)));
	if (verb == "set") return schemeSet(c, normaliseArgs(argsIn.mid(1), "nfmv"));
	c.eprintln("usage: caelestia scheme {list,get,set} ...");
	return verb.isEmpty() || verb == "-h" || verb == "--help" ? 0 : 2;
}

// ---- Windows wallpaper ---------------------------------------------------------------------
QString wallpapersConfigPath() { return envDir("XDG_CONFIG_HOME", "/.config") + "/qmlhost/wallpapers.json"; }

bool setWindowsWallpaperEnabled() {
	auto env = qEnvironmentVariable("QMLHOST_SYNC_WALLPAPER");
	if (env == "0") return false;
	if (env == "1") return true;
	auto config = qEnvironmentVariable("QMLHOST_CONFIG_DIR");
	if (!config.isEmpty()) {
		auto manifest = readJson(QFileInfo(config).absolutePath() + "/shell.json");
		if (manifest.value("syncWindowsWallpaper").isBool()) return manifest.value("syncWindowsWallpaper").toBool();
	}
	auto cfg = readJson(wallpapersConfigPath());
	return cfg.value("setWindowsWallpaper").toBool(true);
}

bool insideConfigDir(const QString& file) {
	auto config = QDir::fromNativeSeparators(qEnvironmentVariable("QMLHOST_CONFIG_DIR"));
	if (config.isEmpty()) return false;
	auto f = QDir::fromNativeSeparators(QFileInfo(file).absoluteFilePath());
	return f.startsWith(QDir::cleanPath(config) + "/", Qt::CaseInsensitive);
}

// The only function that changes the Windows desktop wallpaper.
bool applyWindowsWallpaper(const QString& file, QString* error) {
	auto native = QDir::toNativeSeparators(QFileInfo(file).absoluteFilePath()).toStdWString();
	auto hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
	bool ok = false;
	IDesktopWallpaper* dw = nullptr;
	if (SUCCEEDED(CoCreateInstance(CLSID_DesktopWallpaper, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&dw))) && dw) {
		dw->SetPosition(DWPOS_FILL);
		auto hr = dw->SetWallpaper(nullptr, native.c_str());
		ok = SUCCEEDED(hr);
		if (!ok && error) *error = QString("IDesktopWallpaper::SetWallpaper failed (0x%1)").arg(static_cast<quint32>(hr), 8, 16, QChar('0'));
		dw->Release();
	}
	if (!ok) {
		ok = SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, native.data(), SPIF_UPDATEINIFILE | SPIF_SENDCHANGE) != FALSE;
		if (!ok && error && error->isEmpty()) *error = "SystemParametersInfo(SPI_SETDESKWALLPAPER) failed (WebP/HEIF need a codec)";
	}
	if (SUCCEEDED(hrInit)) CoUninitialize();
	return ok;
}

void syncWindowsWallpaper(const QString& wall) {
	if (!setWindowsWallpaperEnabled()) return;
	if (insideConfigDir(wall)) {
		note("caelestia-wallpaper-fallback", "caelestia wallpaper: the shell's built-in fallback image is not set as the Windows wallpaper");
		return;
	}
	if (isVideo(wall)) return;
	if (dryRun()) {
		note("caelestia-wallpaper-dry", "caelestia wallpaper: Windows wallpaper not changed (dry run): " + wall);
		return;
	}
	QString err;
	if (!applyWindowsWallpaper(wall, &err)) note("caelestia-wallpaper-win:" + wall, "caelestia wallpaper: " + err);
}

// ---- wallpaper ----------------------------------------------------------------------------
QString currentWallpaper() {
	QFile f(wallpaperPathFile());
	return f.open(QFile::ReadOnly) ? QString::fromUtf8(f.readAll()).trimmed() : QString();
}

// get_smart_opts: cached in cache\wallpapers\<hash>\smart.json like the CLI.
QJsonObject smartOpts(const QString& wall, const Thumb& t) {
	auto file = QFileInfo(t.path).absolutePath() + "/smart.json";
	auto cached = readJson(file);
	if (cached.contains("mode") && cached.contains("variant")) return cached;
	Q_UNUSED(wall);
	QJsonObject o {{"variant", material::smartVariant(t.image)}, {"mode", material::smartMode(t.image)}};
	writeFile(file, QJsonDocument(o).toJson(QJsonDocument::Compact));
	return o;
}

void runPostHook(const QString& wall, const Scheme& s, const QString& thumb) {
	auto hook = readJson(configDir() + "/cli.json").value("wallpaper").toObject().value("postHook").toString();
	if (hook.isEmpty()) return;
	if (dryRun()) {
		note("caelestia-posthook-dry", "caelestia wallpaper: postHook not run (dry run)");
		return;
	}
	auto bash = gitBash();
	if (bash.isEmpty()) {
		note("caelestia-posthook-nobash", "caelestia wallpaper: postHook needs Git for Windows' bash");
		return;
	}
	auto env = QProcessEnvironment::systemEnvironment();
	env.insert("WALLPAPER_PATH", wall);
	env.insert("SCHEME_NAME", s.name);
	env.insert("SCHEME_FLAVOUR", s.flavour);
	env.insert("SCHEME_MODE", s.mode);
	env.insert("SCHEME_VARIANT", s.variant);
	env.insert("SCHEME_COLOURS", QString::fromUtf8(QJsonDocument(s.colours).toJson(QJsonDocument::Compact)));
	env.insert("THUMBNAIL_PATH", thumb);
	QProcess p;
	p.setProcessEnvironment(env);
	p.setProgram(bash);
	p.setArguments({"-c", hook});
	p.startDetached();
}

// set_wallpaper
void setWallpaper(const QString& wallIn, bool noSmart) {
	auto wall = QDir::fromNativeSeparators(QFileInfo(wallIn).absoluteFilePath());
	if (QFileInfo(wall).isSymLink()) wall = QDir::fromNativeSeparators(QFileInfo(wall).symLinkTarget());
	if (!isValidWallpaper(wall)) throw CliError {QString("\"%1\" is not a valid image or video").arg(QDir::toNativeSeparators(wall)), {}, {}};
	if (isVideo(wall))
		throw CliError {"video wallpapers need ffmpeg for the first frame, which QmlHost does not use; pick an image", {}, {}};
	QString err;
	auto thumb = thumbFor(wall, &err);
	if (!thumb) throw CliError {err, {}, {}};
	if (!writeFile(wallpaperPathFile(), wall.toUtf8()))
		throw CliError {"could not write " + QDir::toNativeSeparators(wallpaperPathFile()), {}, {}};
	// The CLI symlinks wallpaper\current and wallpaper\thumbnail.jpg; symlinks need Developer
	// Mode on Windows, so the thumbnail is copied (nothing in the shell reads `current`).
	QFile::remove(wallpaperThumbFile());
	QFile::copy(thumb->path, wallpaperThumbFile());

	auto s = loadScheme();
	if (s.name == "dynamic" && !noSmart) {
		auto opts = smartOpts(wall, *thumb);
		s.mode = opts.value("mode").toString(s.mode);
		s.variant = opts.value("variant").toString(s.variant);
	}
	updateColours(s);
	save(s);
	syncWindowsWallpaper(wall);
	runPostHook(wall, s, wallpaperThumbFile());
}

// Physical size of each monitor (hyprctl monitors' width/height).
QList<QSize> monitorSizes() {
	QList<QSize> out;
	if (qEnvironmentVariable("QMLHOST_RENDER") == "1") return {QSize(1920, 1080)};
	auto ctx = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
	EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR m, HDC, LPRECT, LPARAM lp) -> BOOL {
		MONITORINFOEXW mi {};
		mi.cbSize = sizeof(mi);
		if (GetMonitorInfoW(m, &mi)) {
			DEVMODEW dm {};
			dm.dmSize = sizeof(dm);
			QSize size(mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top);
			if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm)) size = QSize(static_cast<int>(dm.dmPelsWidth), static_cast<int>(dm.dmPelsHeight));
			reinterpret_cast<QList<QSize>*>(lp)->append(size);
		}
		return TRUE;
	}, reinterpret_cast<LPARAM>(&out));
	if (ctx) SetThreadDpiAwarenessContext(ctx);
	if (out.isEmpty()) out << QSize(1920, 1080);
	return out;
}

// get_wallpapers: every image/video under DIR (following junctions), filtered by size.
QStringList listWallpapers(const QString& dir, bool noFilter, double threshold) {
	QStringList walls;
	if (!QFileInfo(dir).isDir()) return walls;
	QDirIterator it(dir, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories | QDirIterator::FollowSymlinks);
	while (it.hasNext()) {
		auto f = it.next();
		if (isValidWallpaper(f)) walls << QDir::fromNativeSeparators(f);
	}
	walls.sort();
	if (noFilter) return walls;
	auto sizes = monitorSizes();
	int minW = sizes.first().width(), minH = sizes.first().height();
	for (const auto& s: sizes) {
		minW = std::min(minW, s.width());
		minH = std::min(minH, s.height());
	}
	QStringList out;
	for (const auto& w: walls) {
		if (isVideo(w)) continue; // get_size needs ffprobe: the CLI drops these too when it is missing
		auto size = QImageReader(w).size();
		if (size.isValid() && size.width() >= minW * threshold && size.height() >= minH * threshold) out << w;
	}
	return out;
}

int wallpaperCmd(Ctx& c, const QStringList& argsIn) {
	auto args = normaliseArgs(argsIn, "frpt");
	std::optional<QString> print, random;
	QString file;
	bool noFilter = false, noSmart = false;
	double threshold = 0.8;
	auto optional = [&](int& i) -> QString {
		if (i + 1 < args.size() && !args[i + 1].startsWith('-')) return args[++i];
		return {};
	};
	for (int i = 0; i < args.size(); i++) {
		const auto& a = args[i];
		if (a == "-p" || a == "--print") {
			auto v = optional(i);
			print = v.isEmpty() ? currentWallpaper() : v;
		} else if (a == "-r" || a == "--random") {
			auto v = optional(i);
			random = v.isEmpty() ? wallpapersDir() : QDir::fromNativeSeparators(v);
		} else if (a == "-f" || a == "--file") {
			if (i + 1 >= args.size()) {
				c.eprintln("caelestia wallpaper: argument -f/--file: expected one argument");
				return 2;
			}
			file = args[++i];
		} else if (a == "-n" || a == "--no-filter") noFilter = true;
		else if (a == "-N" || a == "--no-smart") noSmart = true;
		else if (a == "-t" || a == "--threshold") threshold = args.value(++i).toDouble();
		else {
			c.eprintln("caelestia wallpaper: unrecognized argument " + a);
			return 2;
		}
	}
	try {
		if (print) {
			if (print->isEmpty()) throw CliError {"No wallpaper set", {}, {}};
			auto wall = QDir::fromNativeSeparators(*print);
			QString err;
			auto thumb = thumbFor(wall, &err);
			if (!thumb) throw CliError {err, {}, {}};
			auto s = loadScheme();
			Scheme d {"dynamic", s.flavour, s.mode, s.variant, {}};
			if (!noSmart) {
				auto opts = smartOpts(wall, *thumb);
				d.mode = opts.value("mode").toString(d.mode);
				d.variant = opts.value("variant").toString(d.variant);
			}
			QJsonObject o {{"name", d.name}, {"flavour", d.flavour}, {"mode", d.mode}, {"variant", d.variant}, {"colours", dynamicColours(thumb->image, d)}};
			c.println(QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)));
			return 0;
		}
		if (!file.isEmpty()) {
			setWallpaper(file, noSmart);
			return 0;
		}
		if (random) {
			auto walls = listWallpapers(*random, noFilter, threshold);
			if (walls.isEmpty()) throw CliError {"No valid wallpapers found in " + QDir::toNativeSeparators(*random), {}, {}};
			auto last = currentWallpaper();
			walls.removeIf([&](const QString& w) { return QFileInfo(w) == QFileInfo(last); });
			if (walls.isEmpty()) throw CliError {"Only valid wallpaper is current", {}, {}};
			setWallpaper(walls[QRandomGenerator::global()->bounded(static_cast<int>(walls.size()))], noSmart);
			return 0;
		}
	} catch (const CliError& e) {
		return fail(c, "wallpaper", e);
	}
	auto current = currentWallpaper();
	c.println(current.isEmpty() ? QString("No wallpaper set") : current);
	return 0;
}

// ---- screenshot ----------------------------------------------------------------------------
QImage captureScreenRect(const QRect& r) {
	if (r.isEmpty()) return {};
	HDC screen = GetDC(nullptr);
	HDC mem = CreateCompatibleDC(screen);
	HBITMAP bmp = CreateCompatibleBitmap(screen, r.width(), r.height());
	auto old = SelectObject(mem, bmp);
	BitBlt(mem, 0, 0, r.width(), r.height(), screen, r.x(), r.y(), SRCCOPY | CAPTUREBLT);
	SelectObject(mem, old);
	QImage img(r.width(), r.height(), QImage::Format_RGB32);
	BITMAPINFO bi {};
	bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	bi.bmiHeader.biWidth = r.width();
	bi.bmiHeader.biHeight = -r.height(); // top-down
	bi.bmiHeader.biPlanes = 1;
	bi.bmiHeader.biBitCount = 32;
	bi.bmiHeader.biCompression = BI_RGB;
	bool ok = GetDIBits(mem, bmp, 0, static_cast<UINT>(r.height()), img.bits(), &bi, DIB_RGB_COLORS) != 0;
	DeleteObject(bmp);
	DeleteDC(mem);
	ReleaseDC(nullptr, screen);
	return ok ? img : QImage();
}

// Physical rectangle of the monitor with the foreground window (Hyprland's focused monitor).
QRect focusedMonitorRect() {
	MONITORINFO mi {};
	mi.cbSize = sizeof(mi);
	auto m = MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY);
	if (!GetMonitorInfoW(m, &mi)) return {};
	return QRect(mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top);
}

// grim -g "X,Y WxH"
std::optional<QRect> parseGeometry(const QString& g) {
	auto parts = g.trimmed().split(' ', Qt::SkipEmptyParts);
	if (parts.size() != 2) return std::nullopt;
	auto xy = parts[0].split(',');
	auto wh = parts[1].split('x');
	if (xy.size() != 2 || wh.size() != 2) return std::nullopt;
	bool ok[4] {};
	QRect r(xy[0].toInt(&ok[0]), xy[1].toInt(&ok[1]), wh[0].toInt(&ok[2]), wh[1].toInt(&ok[3]));
	if (!(ok[0] && ok[1] && ok[2] && ok[3]) || r.isEmpty()) return std::nullopt;
	return r;
}

int screenshotCmd(Ctx& c, const QStringList& argsIn) {
	auto args = normaliseArgs(argsIn, "r");
	std::optional<QString> region;
	bool freeze = false;
	for (int i = 0; i < args.size(); i++) {
		const auto& a = args[i];
		if (a == "-r" || a == "--region") {
			region = (i + 1 < args.size() && !args[i + 1].startsWith('-')) ? args[++i] : QString("slurp");
		} else if (a == "-f" || a == "--freeze") freeze = true;
		else {
			c.eprintln("caelestia screenshot: unrecognized argument " + a);
			return 2;
		}
	}
	if (region && *region == "slurp") {
		// The shell's own area picker (caelestia modules/areapicker).
		auto r = run("qs", {"-c", "caelestia", "ipc", "call", "picker", freeze ? "openFreeze" : "open"}, {}, c.hosted);
		c.out += r.out;
		c.err += r.err;
		return r.code;
	}
	QRect rect;
	if (region) {
		auto g = parseGeometry(*region);
		if (!g) {
			c.eprintln("caelestia screenshot: bad region '" + *region + "' (expected \"X,Y WxH\")");
			return 2;
		}
		rect = *g;
	}
	if (dryRun()) {
		note("caelestia-screenshot-dry", "caelestia screenshot: not taken (dry run)");
		return 0;
	}
	auto ctx = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
	if (rect.isEmpty()) rect = focusedMonitorRect();
	auto img = captureScreenRect(rect);
	if (ctx) SetThreadDpiAwarenessContext(ctx);
	if (img.isNull()) {
		c.eprintln("caelestia screenshot: screen capture failed");
		return 1;
	}
	QByteArray png;
	QBuffer buf(&png);
	buf.open(QIODevice::WriteOnly);
	img.save(&buf, "PNG");
	run("wl-copy", {"--type", "image/png"}, png, c.hosted);
	auto dest = screenshotsDir() + "/" + QDateTime::currentDateTime().toString("yyyyMMddHHmmss") + ".png";
	if (!writeFile(dest, png)) {
		c.eprintln("caelestia screenshot: could not write " + QDir::toNativeSeparators(dest));
		return 1;
	}
	run("notify-send", {"-i", "image-x-generic-symbolic", "-h", "STRING:image-path:" + dest, "Screenshot taken",
	                    "Screenshot saved to " + QDir::toNativeSeparators(dest) + " and copied to clipboard"},
	    {}, c.hosted);
	c.println(QDir::toNativeSeparators(dest));
	return 0;
}

// `swappy -f FILE [-o OUT]`: caelestia's area picker hands the cropped PNG to the swappy
// annotation editor (non-clipboard mode). Here: the image is saved to Screenshots (or OUT),
// copied to the clipboard, announced, and opened in the default image app (Photos/Paint have
// the editing swappy would offer). Nothing is opened or written under dryRun.
int swappy(Ctx& c) {
	QString file;
	QString out;
	for (int i = 0; i < c.args.size(); i++) {
		const auto& a = c.args[i];
		if ((a == "-f" || a == "--file") && i + 1 < c.args.size()) file = c.args[++i];
		else if ((a == "-o" || a == "--output-file") && i + 1 < c.args.size()) out = c.args[++i];
		else if (a == "-h" || a == "--help") {
			c.println("swappy -f FILE [-o OUT]: save to Screenshots, copy to the clipboard, open in the default image app");
			return 0;
		}
	}
	if (file.isEmpty()) {
		c.eprintln("swappy: -f FILE is required (reading stdin is not supported)");
		return 1;
	}
	if (QFileInfo(file).isRelative()) file = QDir(c.cwd).filePath(file);
	QFile f(file);
	if (!f.open(QIODevice::ReadOnly)) {
		c.eprintln("swappy: cannot read " + QDir::toNativeSeparators(file));
		return 1;
	}
	auto png = f.readAll();
	f.close();
	if (dryRun()) {
		note("swappy-dry", "swappy: screenshot not saved (dry run)");
		return 0;
	}
	auto dest = out.isEmpty() ? screenshotsDir() + "/" + QDateTime::currentDateTime().toString("yyyyMMddHHmmss") + ".png" : out;
	if (!writeFile(dest, png)) {
		c.eprintln("swappy: could not write " + QDir::toNativeSeparators(dest));
		return 1;
	}
	run("wl-copy", {"--type", "image/png"}, png, c.hosted);
	run("notify-send", {"-i", "image-x-generic-symbolic", "-h", "STRING:image-path:" + dest, "Screenshot taken",
	                    "Screenshot saved to " + QDir::toNativeSeparators(dest) + " and copied to clipboard"},
	    {}, c.hosted);
	auto native = QDir::toNativeSeparators(dest).toStdWString();
	ShellExecuteW(nullptr, L"open", native.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
	c.println(QDir::toNativeSeparators(dest));
	return 0;
}

// ---- shell -----------------------------------------------------------------------------------
int shellCmd(Ctx& c, const QStringList& argsIn) {
	QStringList message;
	bool show = false, log = false, kill = false, restart = false, daemon = false;
	for (int i = 0; i < argsIn.size(); i++) {
		const auto& a = argsIn[i];
		if (!message.isEmpty()) message << a; // everything after the first word is the message
		else if (a == "-s" || a == "--show") show = true;
		else if (a == "-l" || a == "--log") log = true;
		else if (a == "-k" || a == "--kill") kill = true;
		else if (a == "-r" || a == "--restart") restart = true;
		else if (a == "-d" || a == "--daemon") daemon = true;
		else if (a == "--log-rules") i++;
		else message << a;
	}
	if (show) {
		auto r = run("qs", {"-c", "caelestia", "ipc", "show"}, {}, c.hosted);
		c.out += r.out;
		c.err += r.err;
		return r.code;
	}
	if (log) {
		auto config = qEnvironmentVariable("QMLHOST_CONFIG_DIR");
		QFile f(QFileInfo(config).absolutePath() + "/logs/qml.log");
		if (!config.isEmpty() && f.open(QFile::ReadOnly)) c.out += f.readAll();
		return 0;
	}
	if (kill || restart || daemon || message.isEmpty()) {
		c.eprintln("caelestia shell: Desktop Studio starts and stops the shell (Layout > QML shells)");
		return message.isEmpty() && !kill && !restart ? 0 : 1;
	}
	QStringList qsArgs {"-c", "caelestia", "ipc", "call"};
	qsArgs << message;
	auto r = run("qs", qsArgs, c.input, c.hosted);
	c.out += r.out;
	c.err += r.err;
	return r.code;
}

int caelestia(Ctx& c) {
	auto sub = c.args.value(0);
	auto rest = c.args.mid(1);
	if (sub == "scheme") return schemeCmd(c, rest);
	if (sub == "wallpaper") return wallpaperCmd(c, rest);
	if (sub == "shell") return shellCmd(c, rest);
	if (sub == "screenshot") return screenshotCmd(c, rest);
	if (sub == "-v" || sub == "--version") {
		c.println("caelestia (Desktop Studio QmlHost port of caelestia-dots/cli @ea4cc5e)");
		return 0;
	}
	static const QHash<QString, QString> unsupported {
	    {"record", "screen recording (gpu-screen-recorder) is not available on Windows; use Win+Alt+R (Game Bar) or the Snipping Tool"},
	    {"toggle", "special workspaces do not exist on Windows (virtual desktops have no scratchpads)"},
	    {"resizer", "the Hyprland window resizer daemon has no Windows equivalent"},
	    {"clipboard", "use Win+V for the Windows clipboard history"},
	    {"emoji", "use Win+. for the Windows emoji picker"},
	    {"install", "the dotfiles installer targets Arch Linux"},
	    {"update", "the dotfiles updater targets Arch Linux"},
	};
	if (unsupported.contains(sub)) {
		c.eprintln("caelestia " + sub + ": not supported on Windows: " + unsupported.value(sub));
		note("caelestia-" + sub, "caelestia " + sub + " is not supported on Windows");
		return 1;
	}
	c.eprintln("usage: caelestia {shell,toggle,scheme,screenshot,record,clipboard,emoji,wallpaper,resizer,install,update} ...");
	return sub.isEmpty() || sub == "-h" || sub == "--help" ? 0 : 2;
}

// ---- calculator ------------------------------------------------------------------------------
QMutex gCalcMutex;
CalculatorFn gCalculator = nullptr;

bool openWindowsCalculator(Ctx& c) {
	if (dryRun()) {
		note("calc-dry", "Calculator not opened (dry run)");
		return true;
	}
	auto r = ShellExecuteW(nullptr, L"open", L"calc.exe", nullptr, nullptr, SW_SHOWNORMAL);
	if (reinterpret_cast<INT_PTR>(r) <= 32) {
		c.eprintln("could not open the Windows Calculator");
		return false;
	}
	return true;
}

// qalc [-t] [-i] [expression]: evaluated by the Caelestia Qalculator port; -i (interactive)
// opens the Windows Calculator.
int qalc(Ctx& c) {
	QStringList expr;
	bool interactive = false;
	for (const auto& a: c.args) {
		if (a == "-i" || a == "--interactive") interactive = true;
		else if (a == "-t" || a == "--terse" || a == "-s" || a.startsWith("--")) continue;
		else expr << a;
	}
	if (interactive || expr.isEmpty()) return openWindowsCalculator(c) ? 0 : 1;
	CalculatorFn fn;
	{
		QMutexLocker lock(&gCalcMutex);
		fn = gCalculator;
	}
	if (!fn) {
		c.eprintln("qalc: no calculator in this build");
		return 1;
	}
	auto [formatted, raw] = fn(expr.join(' '));
	c.println(raw);
	return formatted.contains(" = ") ? 0 : 1;
}

// foot / kitty / alacritty ... [-e] cmd...: the launcher's "Open in calculator" runs
// `<terminal> fish -C "exec qalc -i '<expr>'"`; other commands open in Windows Terminal
// (Git bash when installed).
int terminal(Ctx& c) {
	QStringList cmd;
	for (int i = 0; i < c.args.size(); i++) {
		const auto& a = c.args[i];
		if (cmd.isEmpty() && (a == "-e" || a == "--" || a == "-x")) continue;
		if (cmd.isEmpty() && a.startsWith('-')) {
			if ((a == "--class" || a == "-T" || a == "--title" || a == "-D" || a == "--working-directory" || a == "-a") && i + 1 < c.args.size()) i++;
			continue;
		}
		cmd << a;
	}
	auto joined = cmd.join(' ');
	if (joined.contains("qalc")) return openWindowsCalculator(c) ? 0 : 1;
	if (dryRun()) {
		note("terminal-dry", c.name + " (dry run, not opened): " + joined.left(120));
		return 0;
	}
	QString program = "wt.exe";
	QStringList wtArgs;
	auto bash = gitBash();
	if (!cmd.isEmpty()) {
		if (!bash.isEmpty()) wtArgs << QDir::toNativeSeparators(bash) << "-lc" << joined;
		else wtArgs << "cmd.exe" << "/k" << joined;
	} else if (!bash.isEmpty()) wtArgs << QDir::toNativeSeparators(bash) << "-l";
	if (!QProcess::startDetached(program, wtArgs)) {
		if (!QProcess::startDetached("cmd.exe", {"/c", "start", "", "cmd.exe"})) {
			c.eprintln(c.name + ": could not open a terminal");
			return 1;
		}
	}
	return 0;
}

// ---- wallpaper folders --------------------------------------------------------------------
// Creates a directory junction (no admin rights or Developer Mode needed).
bool createJunction(const QString& link, const QString& target) {
	auto linkN = QDir::toNativeSeparators(link).toStdWString();
	if (!CreateDirectoryW(linkN.c_str(), nullptr)) return false;
	HANDLE h = CreateFileW(linkN.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
	if (h == INVALID_HANDLE_VALUE) {
		RemoveDirectoryW(linkN.c_str());
		return false;
	}
	auto substitute = (L"\\??\\" + QDir::toNativeSeparators(QFileInfo(target).absoluteFilePath()).toStdWString());
	auto print = QDir::toNativeSeparators(QFileInfo(target).absoluteFilePath()).toStdWString();
	auto subBytes = static_cast<USHORT>(substitute.size() * sizeof(wchar_t));
	auto printBytes = static_cast<USHORT>(print.size() * sizeof(wchar_t));
	// REPARSE_DATA_BUFFER (MountPointReparseBuffer), declared here because the SDK hides it.
	struct MountPointBuffer {
		DWORD ReparseTag;
		USHORT ReparseDataLength;
		USHORT Reserved;
		USHORT SubstituteNameOffset;
		USHORT SubstituteNameLength;
		USHORT PrintNameOffset;
		USHORT PrintNameLength;
		WCHAR PathBuffer[1];
	};
	QByteArray buffer(static_cast<int>(offsetof(MountPointBuffer, PathBuffer) + subBytes + printBytes + 2 * sizeof(wchar_t)), '\0');
	auto* rp = reinterpret_cast<MountPointBuffer*>(buffer.data());
	rp->ReparseTag = IO_REPARSE_TAG_MOUNT_POINT;
	rp->SubstituteNameOffset = 0;
	rp->SubstituteNameLength = subBytes;
	rp->PrintNameOffset = static_cast<USHORT>(subBytes + sizeof(wchar_t));
	rp->PrintNameLength = printBytes;
	memcpy(rp->PathBuffer, substitute.c_str(), subBytes);
	memcpy(reinterpret_cast<char*>(rp->PathBuffer) + subBytes + sizeof(wchar_t), print.c_str(), printBytes);
	rp->ReparseDataLength = static_cast<USHORT>(buffer.size() - offsetof(MountPointBuffer, SubstituteNameOffset));
	DWORD returned = 0;
	auto ok = DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, buffer.data(), static_cast<DWORD>(buffer.size()), nullptr, 0, &returned, nullptr);
	CloseHandle(h);
	if (!ok) RemoveDirectoryW(linkN.c_str());
	return ok != FALSE;
}

} // namespace

// ---- auto scheme helpers (caelestia_auto.hpp; the watcher is caelestia_autoscheme.cpp) ------
namespace caelestia_auto {

QString wallpaperPath() { return currentWallpaper(); }

bool wallpaperChosen(const QString& shellConfigDir) {
	auto wall = currentWallpaper();
	if (wall.isEmpty() || !QFileInfo(wall).isFile()) return false;
	// caelestia writes its bundled fallback (assets/wallpaper.webp) when nothing is set: not a choice.
	if (!shellConfigDir.isEmpty()) {
		auto f = QDir::fromNativeSeparators(QFileInfo(wall).absoluteFilePath());
		if (f.startsWith(QDir::cleanPath(QDir::fromNativeSeparators(shellConfigDir)) + "/", Qt::CaseInsensitive)) return false;
	}
	return true;
}

QString schemeName() { return readJson(schemePath()).value("name").toString(); }

bool adoptWallpaper(const QString& wallIn, QString* error) {
	try {
		auto wall = QDir::fromNativeSeparators(QFileInfo(wallIn).absoluteFilePath());
		if (!QFileInfo(wall).isFile() || isVideo(wall)) throw CliError {"not an image: " + QDir::toNativeSeparators(wall), {}, {}};
		QString err;
		auto thumb = thumbFor(wall, &err);
		if (!thumb) throw CliError {err, {}, {}};
		if (!writeFile(wallpaperPathFile(), wall.toUtf8()))
			throw CliError {"could not write " + QDir::toNativeSeparators(wallpaperPathFile()), {}, {}};
		QFile::remove(wallpaperThumbFile());
		QFile::copy(thumb->path, wallpaperThumbFile());
		// No smart mode/variant: the user's light/dark mode and variant stay. Not pushed back to
		// Windows (it came from there).
		auto s = loadScheme();
		updateColours(s);
		save(s);
		runPostHook(wall, s, wallpaperThumbFile());
		return true;
	} catch (const CliError& e) {
		if (error) *error = e.message;
		return false;
	}
}

bool makeDynamic(bool switchName, bool* switched, QString* error) {
	if (switched) *switched = false;
	try {
		auto s = loadScheme();
		if (s.name != "dynamic") {
			if (!switchName) return true;
			if (QImage(wallpaperThumbFile()).isNull()) throw CliError {"no wallpaper thumbnail yet", {}, {}};
			auto mode = s.mode;
			auto variant = s.variant;
			s.variant = variant.isEmpty() ? QString("tonalspot") : variant;
			setName(s, "dynamic"); // flavour -> default, mode kept (light/dark), colours generated + saved
			if (s.mode != mode && (mode == "light" || mode == "dark")) setMode(s, mode);
			if (switched) *switched = true;
			return true;
		}
		updateColours(s);
		save(s);
		return true;
	} catch (const CliError& e) {
		if (error) *error = e.message;
		return false;
	}
}

bool followsWindowsWallpaper() { return setWindowsWallpaperEnabled(); }

} // namespace caelestia_auto

void setCalculator(CalculatorFn fn) {
	QMutexLocker lock(&gCalcMutex);
	gCalculator = fn;
}

// home\Pictures\Wallpapers (caelestia's and end_4's default wallpaper folder) gets one junction
// per folder in home\.config\qmlhost\wallpapers.json "links" ({label: folder}). The file is
// written on first use with: Windows -> %WINDIR%\Web\Wallpaper, Pictures -> the user's
// %USERPROFILE%\Pictures\Wallpapers (when it exists). Edit it to add or remove folders; a
// junction whose label is gone from "links" is removed (only junctions, never real folders).
void ensureWallpaperDirs(const QString& home) {
	auto cfgPath = home + "/.config/qmlhost/wallpapers.json";
	auto cfg = readJson(cfgPath);
	if (!QFileInfo::exists(cfgPath)) {
		QJsonObject links;
		auto win = QDir::fromNativeSeparators(qEnvironmentVariable("WINDIR", "C:\\Windows")) + "/Web/Wallpaper";
		if (QFileInfo(win).isDir()) links["Windows"] = QDir::toNativeSeparators(win);
		// Linked once it exists (checked at every start).
		auto pics = knownFolder(FOLDERID_Pictures);
		if (!pics.isEmpty()) links["Pictures"] = QDir::toNativeSeparators(pics + "/Wallpapers");
		cfg = QJsonObject {{"links", links}, {"setWindowsWallpaper", true}};
		writeFile(cfgPath, QJsonDocument(cfg).toJson(QJsonDocument::Indented));
	}
	auto walls = home + "/Pictures/Wallpapers";
	QDir().mkpath(walls);
	auto links = cfg.value("links").toObject();
	for (auto it = links.begin(); it != links.end(); ++it) {
		auto target = QDir::fromNativeSeparators(it.value().toString());
		auto link = walls + "/" + it.key();
		if (target.isEmpty() || !QFileInfo(target).isDir() || QFileInfo::exists(link)) continue;
		if (!createJunction(link, target)) note("wallpaper-link:" + it.key(), "could not link " + QDir::toNativeSeparators(link) + " -> " + QDir::toNativeSeparators(target));
	}
	for (const auto& fi: QDir(walls).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::System)) {
		if (fi.isJunction() && !links.contains(fi.fileName())) RemoveDirectoryW(QDir::toNativeSeparators(fi.absoluteFilePath()).toStdWString().c_str());
	}
}

void registerCaelestia() {
	add("caelestia", &caelestia, Kind::Linux,
	    "caelestia CLI port: scheme list/get/set (bundled schemes, dynamic from the wallpaper, Desktop Studio palette), wallpaper -f/-r/-p (+ Windows wallpaper), shell ipc, screenshot");
	add("swappy", &swappy, Kind::Linux, "screenshot editor stand-in: save to Screenshots + clipboard, open in the default image app");
	add("qalc", &qalc, Kind::Linux, "calculator (Caelestia Qalculator evaluator); -i opens the Windows Calculator");
	for (const auto* t: {"foot", "kitty", "alacritty", "wezterm", "ghostty", "konsole", "gnome-terminal", "xterm"})
		add(t, &terminal, Kind::Linux, "terminal emulator -> Windows Terminal (qalc -> Windows Calculator)");
}

} // namespace qmlhost::commands
