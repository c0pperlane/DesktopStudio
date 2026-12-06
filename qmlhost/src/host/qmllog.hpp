#pragma once
// logs\qml.log writer: engine warnings/errors, stub warnings, Process stderr. Rolled at 1 MiB
// (qml.log -> qml.log.1). Fed from Quickshell's LogManager::logMessage signal.

#include <functional>

#include <qfile.h>
#include <qmutex.h>
#include <qobject.h>
#include <qstring.h>

namespace qmlhost {

class QmlLog {
public:
	static QmlLog& instance();

	// Opens (appends to) the log file and connects to LogManager. Safe to call once.
	void open(const QString& path);
	// Write one line directly (also used for Process stderr).
	void write(QtMsgType type, const QString& category, const QString& message);

	// Warnings (and worse) logged since the last resetWarnings().
	int warnings() const;
	void resetWarnings();

	// Optional callback fired (on the logging thread) whenever a warning is counted.
	void setWarningCallback(std::function<void()> cb) { this->warningCb = std::move(cb); }

	static constexpr qint64 kRollSize = 1024 * 1024;

private:
	void rollIfNeeded();
	mutable QMutex mutex;
	QFile file;
	QString path;
	int warningCount = 0;
	std::function<void()> warningCb;
};

} // namespace qmlhost
