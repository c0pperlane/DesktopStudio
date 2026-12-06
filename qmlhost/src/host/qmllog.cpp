#include "qmllog.hpp"

#include <qdatetime.h>
#include <qdir.h>
#include <qfileinfo.h>

#include "core/logging.hpp"

namespace qmlhost {

QmlLog& QmlLog::instance() {
	static QmlLog log; // NOLINT
	return log;
}

void QmlLog::open(const QString& path) {
	{
		QMutexLocker lock(&this->mutex);
		if (this->file.isOpen()) return;
		this->path = path;
		QDir().mkpath(QFileInfo(path).absolutePath());
		this->file.setFileName(path);
		if (!this->file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) return;
	}

	QObject::connect(
	    LogManager::instance(),
	    &LogManager::logMessage,
	    LogManager::instance(),
	    [](const qs::log::LogMessage& msg, bool display) {
		    if (!display) return;
		    // Quickshell info chatter is useful context; debug output is dropped.
		    if (msg.type == QtDebugMsg) return;
		    QmlLog::instance().write(msg.type, QString(msg.category), QString::fromUtf8(msg.body));
	    },
	    Qt::DirectConnection
	);
}

static const char* typeName(QtMsgType type) {
	switch (type) {
	case QtDebugMsg: return "DEBUG";
	case QtInfoMsg: return "INFO";
	case QtWarningMsg: return "WARN";
	case QtCriticalMsg: return "ERROR";
	case QtFatalMsg: return "FATAL";
	}
	return "INFO";
}

void QmlLog::write(QtMsgType type, const QString& category, const QString& message) {
	std::function<void()> cb;
	{
		QMutexLocker lock(&this->mutex);
		if (type == QtWarningMsg || type == QtCriticalMsg || type == QtFatalMsg) {
			this->warningCount++;
			cb = this->warningCb;
		}

		if (this->file.isOpen()) {
			this->rollIfNeeded();
			auto line = QDateTime::currentDateTime().toString(Qt::ISODateWithMs) % ' '
			          % QLatin1StringView(typeName(type)) % ' '
			          % (category.isEmpty() || category == "default" ? QString() : category + ": ")
			          % message % '\n';
			this->file.write(line.toUtf8());
			this->file.flush();
		}
	}
	if (cb) cb();
}

void QmlLog::rollIfNeeded() {
	if (this->file.size() < kRollSize) return;
	this->file.close();
	auto old = this->path + ".1";
	QFile::remove(old);
	QFile::rename(this->path, old);
	this->file.setFileName(this->path);
	this->file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text);
}

int QmlLog::warnings() const {
	QMutexLocker lock(&this->mutex);
	return this->warningCount;
}

void QmlLog::resetWarnings() {
	QMutexLocker lock(&this->mutex);
	this->warningCount = 0;
}

} // namespace qmlhost
