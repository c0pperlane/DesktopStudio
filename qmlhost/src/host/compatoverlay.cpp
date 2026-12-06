// --apply-compat <configDir|shellDir> [--dry-run] [--json <out.json>]
//
// Per-config compat overlays (docs/quickshell-plan.md section 6): small text patches for
// known shells, applied to an imported COPY of a config, never to the user's original. They
// cover what QmlHost cannot shim at runtime. An example is QML that needs a newer Qt than the
// deploy has (caelestia @77a7e1e targets Qt 6.11; QmlHost ships 6.10).
//
// Overlays are embedded at :/qmlhost/overlays/*.json (one per shell; see
// src/compat/caelestia/overlay/overlay.json for the format). An overlay applies when its
// `detect` rules match. Each patch is either a literal `from` -> `to` (first occurrence) or a
// `regex` -> `to` (all occurrences). Text is matched with LF line endings and written back in
// the file's own style. Re-running is safe: a literal patch whose `to` text is already present
// counts as already applied, and so does a regex with no matches whose (literal) `to` is present.
//
// The result is recorded in <configDir>\.qmlhost-compat.json. Exit code 0 means every
// applicable patch was applied or already present; 1 means some were skipped; 2 means bad args.
#include <qdir.h>
#include <qdiriterator.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qjsonarray.h>
#include <qjsondocument.h>
#include <qjsonobject.h>
#include <qlibraryinfo.h>
#include <qregularexpression.h>
#include <qversionnumber.h>

#include "hostcommon.hpp"
#include "launch.hpp"

namespace qmlhost {

namespace {

bool detectMatches(const QString& configDir, const QJsonObject& detect) {
	for (const auto& f: detect["allFiles"].toArray())
		if (!QFileInfo(configDir + "/" + f.toString()).isFile()) return false;
	auto contains = detect["fileContains"].toObject();
	for (auto it = contains.begin(); it != contains.end(); ++it) {
		QFile file(configDir + "/" + it.key());
		if (!file.open(QFile::ReadOnly) || !QString::fromUtf8(file.readAll()).contains(it.value().toString())) return false;
	}
	return true;
}

} // namespace

CompatResult applyCompatOverlays(const QString& configDirIn, bool dryRun) {
	CompatResult result;
	auto configDir = normPath(configDirIn);
	auto qtVersion = QLibraryInfo::version();
	QJsonArray overlaysOut;

	QDirIterator it(":/qmlhost/overlays", {"*.json"}, QDir::Files);
	while (it.hasNext()) {
		QFile f(it.next());
		if (!f.open(QFile::ReadOnly)) continue;
		auto overlay = QJsonDocument::fromJson(f.readAll()).object();
		if (!detectMatches(configDir, overlay["detect"].toObject())) continue;
		result.overlays << overlay["id"].toString();

		QJsonArray patchesOut;
		auto vendorDirs = overlay["vendorDirs"].toObject();
		for (auto vit = vendorDirs.begin(); vit != vendorDirs.end(); ++vit) {
			const auto relDir = vit.key();
			const auto spec = vit.value().toObject();
			const auto marker = spec["marker"].toString();
			const auto resRoot = spec["resource"].toString();
			const auto noteText = spec["note"].toString();
			const auto targetDir = configDir + "/" + relDir;
			QString vStatus;
			if (!marker.isEmpty() && QFileInfo(targetDir + "/" + marker).isFile()) {
				vStatus = "already-applied";
			} else if (!QFileInfo(resRoot).isDir()) {
				vStatus = "missing-resource";
			} else if (dryRun) {
				vStatus = "would-apply";
			} else {
				bool ok = true;
				QDirIterator rit(resRoot, QDir::Files, QDirIterator::Subdirectories);
				while (rit.hasNext()) {
					const auto srcPath = rit.next();
					const auto subRel = srcPath.mid(resRoot.size() + 1);
					QFile rf(srcPath);
					if (!rf.open(QFile::ReadOnly) || !writeFileAtomic(targetDir + "/" + subRel, rf.readAll())) {
						ok = false;
						break;
					}
				}
				vStatus = ok ? "applied" : "write-failed";
			}
			if (vStatus == "applied" || vStatus == "would-apply") result.applied++;
			else if (vStatus == "already-applied") result.unchanged++;
			else result.failed++;
			patchesOut.append(QJsonObject {{"id", "vendor:" + relDir}, {"file", relDir}, {"status", vStatus}, {"note", noteText}});
			result.lines << QString("%1 vendor:%2 (%3)").arg(vStatus, relDir, relDir);
		}
		for (const auto& pv: overlay["patches"].toArray()) {
			auto p = pv.toObject();
			auto id = p["id"].toString();
			auto status = QString();
			auto qtBelow = QVersionNumber::fromString(p["qtBelow"].toString());
			if (!qtBelow.isNull() && qtVersion >= qtBelow) {
				status = "not-needed";
			} else {
				auto path = configDir + "/" + p["file"].toString();
				QFile file(path);
				if (!file.open(QFile::ReadOnly)) {
					status = "missing-file";
				} else {
					auto raw = QString::fromUtf8(file.readAll());
					file.close();
					auto crlf = raw.contains("\r\n");
					auto text = QString(raw).replace("\r\n", "\n");
					auto to = p["to"].toString();
					int count = 0;
					if (p.contains("regex")) {
						QRegularExpression re(p["regex"].toString());
						count = static_cast<int>(text.count(re));
						if (count > 0) text.replace(re, to);
						else if (!to.isEmpty() && !to.contains('\\') && text.contains(to)) count = -1;
					} else {
						auto from = p["from"].toString();
						if (to.isEmpty() || from.contains(to)) {
							if (!from.isEmpty() && text.contains(from)) {
								text.replace(text.indexOf(from), from.size(), to);
								count = 1;
							} else if (to.isEmpty() || text.contains(to)) {
								count = -1;
							}
						} else {
							if (text.contains(to)) count = -1;
							else if (!from.isEmpty() && text.contains(from)) {
								text.replace(text.indexOf(from), from.size(), to);
								count = 1;
							}
						}
					}
					if (count == -1) status = "already-applied";
					else if (count == 0) status = "anchor-not-found";
					else {
						status = dryRun ? "would-apply" : "applied";
						if (!dryRun) {
							if (crlf) text.replace("\n", "\r\n");
							if (!writeFileAtomic(path, text.toUtf8())) status = "write-failed";
						}
					}
				}
			}
			if (status == "applied" || status == "would-apply") result.applied++;
			else if (status == "already-applied" || status == "not-needed") result.unchanged++;
			else result.failed++;
			patchesOut.append(QJsonObject {{"id", id}, {"file", p["file"]}, {"status", status}, {"note", p["note"]}});
			result.lines << QString("%1 %2 (%3)").arg(status, id, p["file"].toString());
		}
		overlaysOut.append(QJsonObject {{"id", overlay["id"]}, {"patches", patchesOut}});
	}

	result.report = QJsonObject {
	    {"version", 1},
	    {"qt", qtVersion.toString()},
	    {"configDir", QDir::toNativeSeparators(configDir)},
	    {"overlays", overlaysOut},
	};
	if (!dryRun && !result.overlays.isEmpty()) writeJson(configDir + "/.qmlhost-compat.json", QJsonDocument(result.report));
	return result;
}

int runApplyCompat(const QStringList& args) {
	if (args.isEmpty() || args.first().startsWith("--")) {
		printErr("usage: QmlHost --apply-compat <configDir|shellDir> [--dry-run] [--json <out.json>]");
		return ExitBadArgs;
	}
	auto dir = normPath(args.first());
	if (QFileInfo(dir + "/shell.json").isFile() && QFileInfo(dir + "/config").isDir()) dir += "/config";
	if (!QFileInfo(dir).isDir()) {
		printErr("QmlHost --apply-compat: not a directory: " + QDir::toNativeSeparators(dir));
		return ExitBadArgs;
	}
	auto r = applyCompatOverlays(dir, argFlag(args, "--dry-run"));
	if (r.overlays.isEmpty()) printOut("no compat overlay matches " + QDir::toNativeSeparators(dir));
	for (const auto& l: r.lines) printOut(l);
	if (auto out = argValue(args, "--json"); !out.isEmpty()) writeJson(out, QJsonDocument(r.report));
	return r.failed > 0 ? ExitProblems : ExitOk;
}

} // namespace qmlhost
