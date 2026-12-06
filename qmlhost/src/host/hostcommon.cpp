#include "hostcommon.hpp"

#include <cstdio>

#include <qdir.h>
#include <qfileinfo.h>
#include <qsavefile.h>

#include <windows.h>

namespace qmlhost {

QString versionString() {
	return QStringLiteral("QmlHost %1 (Qt %2, built against %3; Quickshell %4 @ %5)")
	    .arg(QStringLiteral(QMLHOST_VERSION), QString::fromLatin1(qVersion()),
	         QStringLiteral(QT_VERSION_STR), QString::fromLatin1(kQuickshellVersion),
	         QString::fromLatin1(kQuickshellCommit));
}

QString normPath(const QString& path) {
	if (path.isEmpty()) return path;
	auto info = QFileInfo(path);
	auto canonical = info.canonicalFilePath();
	auto result = canonical.isEmpty() ? QDir::cleanPath(info.absoluteFilePath()) : canonical;
	return QDir::fromNativeSeparators(result);
}

QString relativePath(const QString& base, const QString& file) {
	if (base.isEmpty() || file.isEmpty()) return file;
	auto b = QDir::fromNativeSeparators(base);
	auto f = QDir::fromNativeSeparators(file);
	if (!b.endsWith('/')) b += '/';
	if (f.startsWith(b, Qt::CaseInsensitive)) return f.sliced(b.length());
	return f;
}

bool writeFileAtomic(const QString& path, const QByteArray& data) {
	QDir().mkpath(QFileInfo(path).absolutePath());
	QSaveFile file(path);
	file.setDirectWriteFallback(true); // readers holding the file open must not block us
	if (!file.open(QIODevice::WriteOnly)) return false;
	file.write(data);
	return file.commit();
}

bool writeJson(const QString& path, const QJsonDocument& doc) {
	return writeFileAtomic(path, doc.toJson(QJsonDocument::Indented));
}

static void writeStream(FILE* stream, const QString& text) {
	auto bytes = (text + '\n').toUtf8();
	std::fwrite(bytes.constData(), 1, static_cast<size_t>(bytes.size()), stream);
	std::fflush(stream);
}

void printOut(const QString& text) { writeStream(stdout, text); }
void printErr(const QString& text) { writeStream(stderr, text); }

QString exeDir() {
	wchar_t buf[MAX_PATH * 4];
	auto n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
	auto path = QString::fromWCharArray(buf, static_cast<qsizetype>(n));
	return QDir::fromNativeSeparators(QFileInfo(path).absolutePath());
}

QString argValue(const QStringList& args, const QString& name, const QString& def) {
	auto i = args.indexOf(name);
	if (i >= 0 && i + 1 < args.size()) return args.at(i + 1);
	return def;
}

bool argFlag(const QStringList& args, const QString& name) { return args.contains(name); }

} // namespace qmlhost
