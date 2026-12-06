#pragma once
// DesktopStudio.QmlHost: helper module shared by the stub modules in src/modules/*.
//
//   import DesktopStudio.QmlHost
//   StubHost.used("Quickshell.Hyprland", "Hyprland")      // logs "stub" once per type
//   StubHost.unsupported("Quickshell.Hyprland", "dispatch")  // logs once per call site name
//   StubHost.fakeData                                       // true under --render --fake-data
//   ObjectListModel { values: [ ... ] }                     // stands in for Quickshell ObjectModel

#include <qabstractitemmodel.h>
#include <qdatetime.h>
#include <qobject.h>
#include <qqmlintegration.h>
#include <qqmllist.h>
#include <qstring.h>

namespace qmlhost {

// Process-wide configuration, set by the host before any engine is created.
struct StubConfig {
	bool fakeData = false;
	bool renderMode = false;
	// --run: the CONTRACT shell folder (shell.json is re-read for "lockMode" at lock time).
	QString shellDir;
	// shell.json "lockMode" at host start ("shell" | "windows"; see sessionlock.hpp).
	QString lockMode = QStringLiteral("shell");
};
StubConfig& stubConfig();

class StubHost: public QObject {
	Q_OBJECT;
	QML_ELEMENT;
	QML_SINGLETON;
	Q_PROPERTY(bool fakeData READ fakeData CONSTANT);
	Q_PROPERTY(bool renderMode READ renderMode CONSTANT);
	Q_PROPERTY(QString platform READ platform CONSTANT);

public:
	explicit StubHost(QObject* parent = nullptr): QObject(parent) {}

	[[nodiscard]] bool fakeData() const { return stubConfig().fakeData; }
	[[nodiscard]] bool renderMode() const { return stubConfig().renderMode; }
	[[nodiscard]] QString platform() const { return QStringLiteral("windows"); }

	// Logs "stub: <module>.<type> is inert on Windows" once per process.
	Q_INVOKABLE void used(const QString& module, const QString& type) { StubHost::warnUsed(module, type); }
	static void warnUsed(const QString& module, const QString& type);
	// Logs "stub: <module> <what> is not supported on Windows" once per process.
	Q_INVOKABLE void unsupported(const QString& module, const QString& what) {
		StubHost::warnUnsupported(module, what);
	}
	static void warnUnsupported(const QString& module, const QString& what);
	// Current time (fixed in render mode, for deterministic output).
	Q_INVOKABLE [[nodiscard]] QDateTime now() const;
	// Number of distinct stub warnings so far (self-test).
	Q_INVOKABLE int warningCount() const { return StubHost::totalWarnings(); }
	static int totalWarnings();
	// WlSessionLock: the QML lock is cosmetic; the real lock is Windows' own (LockWorkStation).
	// Refused (returns false, logs) under --render, --self-test and QMLHOST_NO_POWER=1.
	Q_INVOKABLE bool lockWorkStation();
	// True while the Windows session is locked (the input desktop is not the user's desktop).
	Q_INVOKABLE [[nodiscard]] bool windowsSessionLocked() const;
};

// A minimal list model with a `values` list, matching Quickshell's ObjectModel surface
// (`values`, `count`/length, indexOf, usable directly as a Repeater/ListView model).
class ObjectListModel: public QAbstractListModel {
	Q_OBJECT;
	QML_ELEMENT;
	Q_PROPERTY(QList<QObject*> values READ values WRITE setValues NOTIFY valuesChanged);
	Q_PROPERTY(int count READ count NOTIFY valuesChanged);

public:
	explicit ObjectListModel(QObject* parent = nullptr): QAbstractListModel(parent) {}

	[[nodiscard]] QList<QObject*> values() const { return this->mValues; }
	void setValues(const QList<QObject*>& values);
	[[nodiscard]] int count() const { return static_cast<int>(this->mValues.size()); }

	Q_INVOKABLE [[nodiscard]] int indexOf(QObject* object) const;

	[[nodiscard]] int rowCount(const QModelIndex& parent = QModelIndex()) const override;
	[[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
	[[nodiscard]] QHash<int, QByteArray> roleNames() const override;

signals:
	void valuesChanged();

private:
	QList<QObject*> mValues;
};

} // namespace qmlhost
