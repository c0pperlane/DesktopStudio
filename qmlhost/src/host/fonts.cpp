// Shell fonts (see launch.hpp loadShellFonts). Linux shells expect fonts installed system-wide
// (caelestia: Material Symbols Rounded, Rubik, CaskaydiaCove NF) or under ~/.local/share/fonts.
// QmlHost registers, for the process only (QFontDatabase::addApplicationFont, nothing is
// installed on the machine):
//   <configDir>\**\*.ttf|otf|ttc   fonts shipped inside the config (skips .git and node_modules)
//   <home>\.local\share\fonts\**   and <home>\.fonts\**   the fake HOME's user font dirs
//   <host>\fonts\**                the fonts bundled with Desktop Studio (Material Symbols Rounded,
//                                  Rubik, CaskaydiaCove NF); <host> is bin\ or bin\qt for QmlHostCore
//   %QMLHOST_FONT_DIRS%            extra ';'-separated dirs (dev/test: qmlhost\.tools\fonts)
#include <qcoreapplication.h>
#include <qcryptographichash.h>
#include <qdir.h>
#include <qdiriterator.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qfont.h>
#include <qfontdatabase.h>
#include <qloggingcategory.h>
#include <qset.h>
#include <qtenvironmentvariables.h>

#include <cstring>
#include <utility>

#include "launch.hpp"

namespace qmlhost {

namespace {
Q_LOGGING_CATEGORY(logFonts, "qmlhost.fonts", QtInfoMsg)
} // namespace

int loadShellFonts(const QString& configDir, const QString& homeDir) {
	QStringList roots;
	if (!configDir.isEmpty()) roots << configDir;
	if (!homeDir.isEmpty()) roots << homeDir + "/.local/share/fonts" << homeDir + "/.fonts";
	// Deployed layout: bin\QmlHost.exe launches bin\qt\QmlHostCore.exe; fonts live in bin\fonts.
	const auto appDir = QCoreApplication::applicationDirPath();
	if (!appDir.isEmpty()) {
		roots << appDir + "/fonts" << appDir + "/../fonts";
		// A dev/monorepo run from qmlhost\out\qt reaches qmlhost\assets\fonts two levels up.
		roots << appDir + "/../../assets/fonts";
	}
	for (const auto& d: qEnvironmentVariable("QMLHOST_FONT_DIRS").split(';', Qt::SkipEmptyParts)) roots << d.trimmed();

	QSet<QByteArray> seenHashes;
	QSet<QString> seenPaths;
	QStringList families;
	int loaded = 0;
	for (const auto& root: roots) {
		if (!QFileInfo(root).isDir()) continue;
		QDirIterator it(root, {"*.ttf", "*.otf", "*.ttc", "*.TTF", "*.OTF"}, QDir::Files, QDirIterator::Subdirectories);
		while (it.hasNext()) {
			auto file = QDir::fromNativeSeparators(it.next());
			if (file.contains("/.git/") || file.contains("/node_modules/")) continue;
			auto canon = QFileInfo(file).canonicalFilePath().toLower();
			if (!canon.isEmpty() && seenPaths.contains(canon)) continue;
			if (!canon.isEmpty()) seenPaths.insert(canon);
			QFile raw(file);
			if (!raw.open(QFile::ReadOnly)) continue;
			auto hash = QCryptographicHash::hash(raw.readAll(), QCryptographicHash::Sha1);
			raw.close();
			if (seenHashes.contains(hash)) continue; // identical font file in two dirs (never collides Regular.ttf across families)
			seenHashes.insert(hash);
			auto id = QFontDatabase::addApplicationFont(file);
			if (id < 0) {
				qCWarning(logFonts).noquote() << "could not load font" << QDir::toNativeSeparators(file);
				continue;
			}
			loaded++;
			for (const auto& f: QFontDatabase::applicationFontFamilies(id))
				if (!families.contains(f)) families << f;
		}
	}
	// Nerd Fonts v3 renamed "<Name> NF" to "<Name> Nerd Font" (and NFM/NFP to Mono/Propo);
	// configs written against v2 names (caelestia: "CaskaydiaCove NF") still resolve.
	for (const auto& f: families) {
		for (const auto& [suffix, legacy]: {std::pair {" Nerd Font Mono", " NFM"}, {" Nerd Font Propo", " NFP"}, {" Nerd Font", " NF"}}) {
			if (f.endsWith(suffix)) {
				QFont::insertSubstitution(f.chopped(static_cast<qsizetype>(strlen(suffix))) + legacy, f);
				break;
			}
		}
	}
	if (loaded > 0) qCInfo(logFonts).noquote() << "loaded" << loaded << "font file(s):" << families.join(", ");
	return loaded;
}

} // namespace qmlhost
