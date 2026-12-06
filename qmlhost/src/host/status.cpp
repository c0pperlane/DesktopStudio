#include "status.hpp"

#include <qcoreapplication.h>
#include <qjsonarray.h>
#include <qjsondocument.h>
#include <qjsonobject.h>
#include <qurl.h>

#include "hostcommon.hpp"
#include "qmllog.hpp"

namespace qmlhost {

namespace {
StatusWriter* sInstance = nullptr;
QString sGpuAdapter;
bool sGpuDiscrete = false;
int sFpsCap = -1;
} // namespace

StatusWriter::StatusWriter(QString path, QString configDir, QObject* parent)
    : QObject(parent)
    , path(std::move(path))
    , configDir(std::move(configDir)) {
	sInstance = this;
	this->writeTimer.setSingleShot(true);
	this->writeTimer.setInterval(500);
	QObject::connect(&this->writeTimer, &QTimer::timeout, this, &StatusWriter::writeNow);
}

StatusWriter::~StatusWriter() {
	if (sInstance == this) sInstance = nullptr;
}

void StatusWriter::setGpuInfo(const QString& adapter, bool discrete, int fpsCap) {
	if (sGpuAdapter == adapter && sGpuDiscrete == discrete && (fpsCap < 0 || sFpsCap == fpsCap)) return;
	sGpuAdapter = adapter;
	sGpuDiscrete = discrete;
	if (fpsCap >= 0) sFpsCap = fpsCap;
	if (sInstance != nullptr) sInstance->scheduleWrite();
}

void StatusWriter::setFpsCap(int fpsCap) {
	if (fpsCap < 0 || sFpsCap == fpsCap) return;
	sFpsCap = fpsCap;
	if (sInstance != nullptr) sInstance->scheduleWrite();
}

void StatusWriter::setState(const QString& state) {
	this->mState = state;
	this->writeNow();
}

void StatusWriter::generationLoaded() {
	this->mGeneration++;
	this->lastReload = QDateTime::currentDateTimeUtc();
	this->mErrors.clear();
	this->mState = "running";
	this->writeNow();
}

void StatusWriter::loadFailed(const QList<qs::ds::LoadError>& errors, bool keepsRunning) {
	this->mErrors.clear();
	for (const auto& e: errors) this->mErrors.append(this->normalize(e));
	this->lastReload = QDateTime::currentDateTimeUtc();
	// "error" only when no generation is running (CONTRACT.md).
	this->mState = keepsRunning ? "running" : "error";
	this->writeNow();
}

qs::ds::LoadError StatusWriter::normalize(const qs::ds::LoadError& error) const {
	auto e = error;
	auto file = e.file;
	if (file.startsWith("file:")) file = QUrl(file).toLocalFile();
	e.file = relativePath(this->configDir, file);
	return e;
}

void StatusWriter::scheduleWrite() {
	if (!this->writeTimer.isActive()) this->writeTimer.start();
}

void StatusWriter::writeNow() {
	this->writeTimer.stop();
	QJsonObject obj;
	obj["version"] = 1;
	obj["pid"] = static_cast<qint64>(QCoreApplication::applicationPid());
	obj["state"] = this->mState;
	obj["generation"] = this->mGeneration;
	obj["lastReload"] = this->lastReload.isValid()
	                      ? QJsonValue(this->lastReload.toString(Qt::ISODate))
	                      : QJsonValue(QJsonValue::Null);
	QJsonArray errs;
	for (const auto& e: this->mErrors) {
		QJsonObject je;
		je["file"] = e.file;
		je["line"] = e.line;
		je["column"] = e.column;
		je["message"] = e.message;
		errs.append(je);
	}
	obj["errors"] = errs;
	obj["warnings"] = QmlLog::instance().warnings();
	if (!sGpuAdapter.isEmpty()) obj["gpuAdapter"] = sGpuAdapter;
	obj["gpuDiscrete"] = sGpuDiscrete;
	if (sFpsCap >= 0) obj["fpsCap"] = sFpsCap;
	writeJson(this->path, QJsonDocument(obj));
}

} // namespace qmlhost
