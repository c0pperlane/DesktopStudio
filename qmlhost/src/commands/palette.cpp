// Desktop Studio palette -> caelestia scheme.json / matugen colors.json (see palette.hpp), and
// the shell's ~/.face avatar.
#include "palette.hpp"

#include <algorithm>
#include <cmath>

#include <qcolor.h>
#include <qcryptographichash.h>
#include <qdir.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qfilesystemwatcher.h>
#include <qimage.h>
#include <qjsondocument.h>
#include <qlogging.h>
#include <qloggingcategory.h>
#include <qpainter.h>
#include <qpainterpath.h>
#include <qregularexpression.h>
#include <qsavefile.h>
#include <qtimer.h>

#include <windows.h>
// windows.h first
#include <sddl.h>

Q_LOGGING_CATEGORY(logPalette, "qmlhost.palette", QtInfoMsg);

namespace qmlhost::palette {

namespace {

QColor col(const QJsonObject& theme, const char* key, const char* fallback) {
	QColor c(theme.value(key).toString());
	return c.isValid() ? c : QColor(fallback);
}

double luminance(const QColor& c) {
	auto lin = [](double v) { return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
	return 0.2126 * lin(c.redF()) + 0.7152 * lin(c.greenF()) + 0.0722 * lin(c.blueF());
}

double contrast(const QColor& a, const QColor& b) {
	auto la = luminance(a);
	auto lb = luminance(b);
	return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

QColor mix(const QColor& a, const QColor& b, double t) {
	return QColor::fromRgbF(
	    static_cast<float>(a.redF() + (b.redF() - a.redF()) * t),
	    static_cast<float>(a.greenF() + (b.greenF() - a.greenF()) * t),
	    static_cast<float>(a.blueF() + (b.blueF() - a.blueF()) * t)
	);
}

// Same hue and saturation, lightness set to `l` (0..1).
QColor withLightness(const QColor& c, double l) {
	auto h = c.hslHueF();
	return QColor::fromHslF(h < 0 ? 0 : h, c.hslSaturationF(), static_cast<float>(std::clamp(l, 0.0, 1.0)));
}

// Lightness mirrored (dark palette <-> light palette) for neutrals.
QColor invert(const QColor& c) { return withLightness(c, 1.0 - c.lightnessF()); }

QColor rotate(const QColor& c, double degrees) {
	auto h = c.hslHueF();
	if (h < 0 || c.hslSaturationF() < 0.08) return c; // grey accents stay grey
	return QColor::fromHslF(static_cast<float>(std::fmod(h + degrees / 360.0 + 1.0, 1.0)), c.hslSaturationF(), c.lightnessF());
}

QColor bestOn(const QColor& bg, const QColor& a, const QColor& b) { return contrast(bg, a) >= contrast(bg, b) ? a : b; }

QString hex(const QColor& c) { return c.name(QColor::HexRgb).mid(1); }

} // namespace

QString layoutPath() {
	auto env = qEnvironmentVariable("DESKTOPSTUDIO_LAYOUT");
	if (!env.isEmpty()) return QDir::fromNativeSeparators(env);
	return QDir::fromNativeSeparators(qEnvironmentVariable("LOCALAPPDATA")) + "/DesktopStudio/layout.json";
}

QJsonObject readTheme(const QString& layoutFile) {
	QFile f(layoutFile);
	if (!f.open(QFile::ReadOnly)) return {}; // read-only access, never written
	auto data = f.readAll();
	if (data.startsWith("\xEF\xBB\xBF")) data.remove(0, 3);
	return QJsonDocument::fromJson(data).object().value("theme").toObject();
}

bool themeIsDark(const QJsonObject& theme) { return luminance(col(theme, "background", "#161616")) < 0.25; }

QJsonObject caelestiaColours(const QJsonObject& theme, const QString& mode) {
	auto bg = col(theme, "background", "#161616");
	auto panel = col(theme, "panel", "#202020");
	auto text = col(theme, "text", "#f2f2f2");
	auto muted = col(theme, "muted", "#b7b7b7");
	auto border = col(theme, "border", "#454545");
	auto accent = col(theme, "accent", "#cecece");
	auto accent2 = col(theme, "accent2", "#989898");

	const bool themeDark = themeIsDark(theme);
	const bool dark = mode == "light" ? false : mode == "dark" ? true : themeDark;
	if (dark != themeDark) {
		// The other mode of the same palette: neutrals mirrored, accents pulled to a readable tone.
		bg = invert(bg);
		panel = invert(panel);
		text = invert(text);
		muted = invert(muted);
		border = invert(border);
		auto fit = [&](const QColor& a) {
			const double l = a.lightnessF();
			return dark ? withLightness(a, std::max(l, 0.7)) : withLightness(a, std::min(l, 0.42));
		};
		accent = fit(accent);
		accent2 = fit(accent2);
	}
	auto tertiary = rotate(mix(accent, accent2, 0.5), 60);
	auto toward = dark ? QColor(Qt::black) : QColor(Qt::white);
	auto away = dark ? QColor(Qt::white) : QColor(Qt::black);

	QJsonObject o;
	auto put = [&o](const char* k, const QColor& c) { o[k] = hex(c); };
	put("background", bg);
	put("onBackground", text);
	put("surface", bg);
	put("surfaceDim", mix(bg, toward, 0.15));
	put("surfaceBright", mix(panel, border, 0.7));
	put("surfaceContainerLowest", mix(bg, toward, 0.3));
	put("surfaceContainerLow", mix(bg, panel, 0.5));
	put("surfaceContainer", panel);
	put("surfaceContainerHigh", mix(panel, border, 0.3));
	put("surfaceContainerHighest", mix(panel, border, 0.55));
	put("onSurface", text);
	put("surfaceVariant", border);
	put("onSurfaceVariant", muted);
	put("inverseSurface", text);
	put("inverseOnSurface", panel);
	put("outline", mix(border, muted, 0.5));
	put("outlineVariant", border);
	put("shadow", Qt::black);
	put("scrim", Qt::black);
	put("surfaceTint", accent);

	auto role = [&](const char* name, const char* on, const char* container, const char* onContainer, const QColor& c) {
		put(name, c);
		put(on, bestOn(c, bg, text));
		auto cont = mix(c, bg, 0.62);
		put(container, cont);
		put(onContainer, bestOn(cont, mix(c, away, 0.55), mix(c, toward, 0.7)));
	};
	role("primary", "onPrimary", "primaryContainer", "onPrimaryContainer", accent);
	role("secondary", "onSecondary", "secondaryContainer", "onSecondaryContainer", accent2);
	role("tertiary", "onTertiary", "tertiaryContainer", "onTertiaryContainer", tertiary);
	put("inversePrimary", mix(accent, toward, 0.45));

	auto fixed = [&](const char* f, const char* fdim, const char* onf, const char* onfv, const QColor& c) {
		put(f, withLightness(c, 0.88));
		put(fdim, withLightness(c, 0.76));
		put(onf, withLightness(c, 0.12));
		put(onfv, withLightness(c, 0.32));
	};
	fixed("primaryFixed", "primaryFixedDim", "onPrimaryFixed", "onPrimaryFixedVariant", accent);
	fixed("secondaryFixed", "secondaryFixedDim", "onSecondaryFixed", "onSecondaryFixedVariant", accent2);
	fixed("tertiaryFixed", "tertiaryFixedDim", "onTertiaryFixed", "onTertiaryFixedVariant", tertiary);

	o["error"] = dark ? "ffb4ab" : "ba1a1a";
	o["onError"] = dark ? "690005" : "ffffff";
	o["errorContainer"] = dark ? "93000a" : "ffdad6";
	o["onErrorContainer"] = dark ? "ffdad6" : "410002";
	o["success"] = dark ? "b5ccba" : "4f6354";
	o["onSuccess"] = dark ? "213528" : "ffffff";
	o["successContainer"] = dark ? "374b3e" : "d1e9d6";
	o["onSuccessContainer"] = dark ? "d1e9d6" : "0c1f13";

	// Terminal colours: ANSI hues at a lightness that reads on this background.
	const double l = dark ? 0.68 : 0.40;
	const double lb = dark ? 0.80 : 0.30;
	const double hues[6] = {0, 120, 50, 220, 300, 185}; // red green yellow blue magenta cyan
	put("term0", mix(bg, text, 0.12));
	for (int i = 0; i < 6; i++) {
		auto base = QColor::fromHslF(static_cast<float>(hues[i] / 360.0), 0.65F, static_cast<float>(l));
		auto bright = QColor::fromHslF(static_cast<float>(hues[i] / 360.0), 0.75F, static_cast<float>(lb));
		o[QString("term%1").arg(i + 1)] = hex(mix(base, accent, 0.15));
		o[QString("term%1").arg(i + 9)] = hex(mix(bright, accent, 0.15));
	}
	put("term7", mix(text, muted, 0.4));
	put("term8", muted);
	put("term15", text);
	return o;
}

QJsonObject caelestiaScheme(const QJsonObject& theme, const QString& mode) {
	const bool dark = mode == "light" ? false : mode == "dark" ? true : themeIsDark(theme);
	return QJsonObject {
	    {"name", "desktopstudio"},
	    {"flavour", "default"},
	    {"mode", dark ? "dark" : "light"},
	    {"variant", "tonalspot"},
	    {"colours", caelestiaColours(theme, dark ? "dark" : "light")},
	};
}

QJsonObject matugenColors(const QJsonObject& colours) {
	QJsonObject o;
	static const QRegularExpression upper("([A-Z])");
	for (auto it = colours.begin(); it != colours.end(); ++it) {
		if (it.key().startsWith("term")) continue;
		auto key = it.key();
		key.replace(upper, "_\\1");
		o[key.toLower()] = "#" + it.value().toString();
	}
	o["source_color"] = "#" + colours.value("primary").toString();
	return o;
}

namespace {

bool writeIfChanged(const QString& path, const QByteArray& data, QString* error) {
	QFile existing(path);
	if (existing.open(QFile::ReadOnly) && existing.readAll() == data) return true;
	existing.close();
	QDir().mkpath(QFileInfo(path).absolutePath());
	QSaveFile f(path);
	if (!f.open(QFile::WriteOnly) || f.write(data) != data.size() || !f.commit()) {
		if (error) *error = "could not write " + QDir::toNativeSeparators(path);
		return false;
	}
	return true;
}

} // namespace

bool exportTo(const QString& home, const QJsonObject& theme, QString* error) {
	if (theme.isEmpty()) {
		if (error) *error = "no theme in " + QDir::toNativeSeparators(layoutPath());
		return false;
	}
	auto stateHome = home + "/.local/state";
	auto scheme = caelestiaScheme(theme, {});
	auto colors = matugenColors(scheme.value("colours").toObject());
	return writeIfChanged(stateHome + "/caelestia/scheme.json", QJsonDocument(scheme).toJson(QJsonDocument::Indented), error)
	    && writeIfChanged(stateHome + "/quickshell/user/generated/colors.json", QJsonDocument(colors).toJson(QJsonDocument::Indented), error);
}

namespace {

class Exporter: public QObject {
public:
	Exporter(QString home, bool watch): home(std::move(home)) {
		this->exportNow();
		if (!watch) return;
		this->debounce.setSingleShot(true);
		this->debounce.setInterval(400);
		QObject::connect(&this->debounce, &QTimer::timeout, this, [this] { this->exportNow(); });
		// Watch the folder too: editors (and Studio) replace layout.json, which drops file watches.
		auto layout = layoutPath();
		this->watcher.addPath(QFileInfo(layout).absolutePath());
		if (QFileInfo::exists(layout)) this->watcher.addPath(layout);
		auto kick = [this, layout](const QString&) {
			if (QFileInfo::exists(layout) && !this->watcher.files().contains(layout)) this->watcher.addPath(layout);
			this->debounce.start();
		};
		QObject::connect(&this->watcher, &QFileSystemWatcher::fileChanged, this, kick);
		QObject::connect(&this->watcher, &QFileSystemWatcher::directoryChanged, this, kick);
	}

private:
	void exportNow() {
		auto theme = readTheme(layoutPath());
		if (theme.isEmpty()) {
			theme = QJsonObject {
			    {"background", "#141318"}, {"panel", "#201f25"}, {"text", "#e6e1e9"},
			    {"muted", "#cac4d0"},      {"border", "#49454f"}, {"accent", "#d0bcff"},
			    {"accent2", "#ccc2dc"},
			};
		}
		if (theme == this->last) return;
		QString error;
		if (exportTo(this->home, theme, &error)) {
			this->last = theme;
			qCInfo(logPalette).noquote() << "exported the Desktop Studio palette to scheme.json and colors.json";
		} else {
			qCWarning(logPalette).noquote() << "palette export failed:" << error;
		}
	}

	QString home;
	QJsonObject last;
	QFileSystemWatcher watcher;
	QTimer debounce;
};

} // namespace

void install(bool enabled, const QString& home, bool watch) {
	if (!enabled) {
		// Seed a default M3 colors.json on first run when absent so end-4 shells never boot unstyled.
		const auto colorsPath = home + "/.local/state/quickshell/user/generated/colors.json";
		if (!QFileInfo::exists(colorsPath)) {
			auto theme = readTheme(layoutPath());
			if (theme.isEmpty()) {
				theme = QJsonObject {
				    {"background", "#141318"}, {"panel", "#201f25"}, {"text", "#e6e1e9"},
				    {"muted", "#cac4d0"},      {"border", "#49454f"}, {"accent", "#d0bcff"},
				    {"accent2", "#ccc2dc"},
				};
			}
			auto colours = caelestiaColours(theme, "dark");
			auto colors = matugenColors(colours);
			writeIfChanged(colorsPath, QJsonDocument(colors).toJson(QJsonDocument::Indented), nullptr);
		}
		return;
	}
	static Exporter* exporter = nullptr; // NOLINT: lives for the process
	if (exporter == nullptr) exporter = new Exporter(home, watch);
}

// ---- ~/.face -----------------------------------------------------------------------------------
namespace {

QString accountPicture() {
	HANDLE token = nullptr;
	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return {};
	QString sid;
	DWORD size = 0;
	GetTokenInformation(token, TokenUser, nullptr, 0, &size);
	QByteArray buf(static_cast<int>(size), 0);
	if (size > 0 && GetTokenInformation(token, TokenUser, buf.data(), size, &size)) {
		LPWSTR str = nullptr;
		if (ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buf.data())->User.Sid, &str)) {
			sid = QString::fromWCharArray(str);
			LocalFree(str);
		}
	}
	CloseHandle(token);
	if (sid.isEmpty()) return {};
	auto key = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AccountPicture\\Users\\" + sid.toStdWString();
	for (const auto* value: {L"Image448", L"Image424", L"Image240", L"Image208", L"Image1080", L"Image192", L"Image96"}) {
		wchar_t path[MAX_PATH * 2] = {};
		DWORD bytes = sizeof(path);
		if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), value, RRF_RT_REG_SZ, nullptr, path, &bytes) == ERROR_SUCCESS) {
			auto p = QString::fromWCharArray(path);
			if (QFileInfo(p).isFile() && QFile(p).open(QFile::ReadOnly)) return p;
		}
	}
	return {};
}

QImage placeholderFace() {
	QImage img(256, 256, QImage::Format_ARGB32_Premultiplied);
	img.fill(QColor("#3a3a46"));
	QPainter p(&img);
	p.setRenderHint(QPainter::Antialiasing);
	p.setPen(Qt::NoPen);
	p.setBrush(QColor("#c9c9d6"));
	p.drawEllipse(QPointF(128, 100), 46, 46);
	QPainterPath body;
	body.addEllipse(QPointF(128, 236), 86, 74);
	p.drawPath(body);
	return img;
}

} // namespace

void ensureFace(const QString& home, bool fake) {
	auto face = home + "/.face";
	auto marker = home + "/.face.qmlhost"; // present when the current .face is ours to refresh
	if (QFileInfo::exists(face) && !QFileInfo::exists(marker)) return;
	QImage img;
	QString source = "placeholder";
	if (!fake) {
		auto pic = accountPicture();
		if (!pic.isEmpty() && img.load(pic)) source = "Windows account picture";
	}
	if (img.isNull()) img = placeholderFace();
	// PNG content under the extension-less name configs expect (Qt sniffs the format).
	QDir().mkpath(home);
	if (img.save(face, "PNG")) {
		QFile m(marker);
		if (m.open(QFile::WriteOnly)) m.write(source.toUtf8() + "\n");
	}
}

} // namespace qmlhost::palette
