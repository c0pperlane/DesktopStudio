#pragma once
// Shared helpers for QmlHostCore modes.

#include <qbytearray.h>
#include <qjsondocument.h>
#include <qstring.h>
#include <qstringlist.h>

namespace qmlhost {

inline constexpr const char* kQuickshellCommit = "9b0f339b19057f4731bf3b48293307d7ef241671";
inline constexpr const char* kQuickshellVersion = "0.3.2";

// Exit codes (CONTRACT.md)
enum ExitCode : int {
	ExitOk = 0,
	ExitProblems = 1,
	ExitBadArgs = 2,
	ExitNotAcknowledged = 3,
	ExitLoadError = 4,
	ExitGpuSwitch = 75,
};

QString versionString();

// Absolute, cleaned, forward-slash path; canonical (true case) when the file exists.
QString normPath(const QString& path);
// `file` relative to `base` with forward slashes, or `file` unchanged when outside base.
QString relativePath(const QString& base, const QString& file);

bool writeFileAtomic(const QString& path, const QByteArray& data);
bool writeJson(const QString& path, const QJsonDocument& doc);

void printOut(const QString& text); // UTF-8 to stdout, newline appended
void printErr(const QString& text); // UTF-8 to stderr, newline appended

// Directory of QmlHostCore.exe (works before QCoreApplication exists).
QString exeDir();

// Simple argv helper: value after `name`, or `def`.
QString argValue(const QStringList& args, const QString& name, const QString& def = QString());
bool argFlag(const QStringList& args, const QString& name);

} // namespace qmlhost
