#include "stubhost.hpp"

#include <windows.h>

#include <qloggingcategory.h>
#include <qmutex.h>
#include <qset.h>

#include "../../../third_party/quickshell/src/core/dshooks.hpp"

Q_LOGGING_CATEGORY(logStub, "qmlhost.stub", QtWarningMsg);

namespace qmlhost {

StubConfig& stubConfig() {
	static StubConfig config; // NOLINT
	return config;
}

namespace {
QMutex gMutex;           // NOLINT
QSet<QString> gWarned;   // NOLINT

bool firstTime(const QString& key) {
	QMutexLocker lock(&gMutex);
	if (gWarned.contains(key)) return false;
	gWarned.insert(key);
	return true;
}
} // namespace

void StubHost::warnUsed(const QString& module, const QString& type) {
	if (firstTime(module + '.' + type)) {
		qCWarning(logStub).noquote() << "stub:" << (module + '.' + type)
		                             << "is a stub on Windows (inert placeholder values)";
	}
}

void StubHost::warnUnsupported(const QString& module, const QString& what) {
	if (firstTime(module + ':' + what)) {
		qCWarning(logStub).noquote() << "stub:" << module << what << "is not supported on Windows";
	}
}

QDateTime StubHost::now() const { return qs::ds::currentDateTime(); }

bool StubHost::lockWorkStation() {
	if (stubConfig().renderMode || qEnvironmentVariableIntValue("QMLHOST_NO_POWER") == 1
		|| qEnvironmentVariableIntValue("QMLHOST_SHIM_DRYRUN") == 1)
	{
		StubHost::warnUnsupported("Quickshell.Wayland", "WlSessionLock: LockWorkStation skipped (render/test mode)");
		return false;
	}
	return ::LockWorkStation() != FALSE;
}

bool StubHost::windowsSessionLocked() const {
	// While the lock screen (or the secure desktop) is up the input desktop is Winlogon, which a
	// normal process cannot open.
	auto* desk = ::OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
	if (desk == nullptr) return true;
	wchar_t name[64] = {};
	DWORD needed = 0;
	bool locked = false;
	if (::GetUserObjectInformationW(desk, UOI_NAME, name, sizeof(name), &needed)) locked = _wcsicmp(name, L"Default") != 0;
	::CloseDesktop(desk);
	return locked;
}

int StubHost::totalWarnings() {
	QMutexLocker lock(&gMutex);
	return static_cast<int>(gWarned.size());
}

void ObjectListModel::setValues(const QList<QObject*>& values) {
	if (values == this->mValues) return;
	this->beginResetModel();
	this->mValues = values;
	this->endResetModel();
	emit this->valuesChanged();
}

int ObjectListModel::indexOf(QObject* object) const {
	return static_cast<int>(this->mValues.indexOf(object));
}

int ObjectListModel::rowCount(const QModelIndex& parent) const {
	if (parent.isValid()) return 0;
	return static_cast<int>(this->mValues.size());
}

QVariant ObjectListModel::data(const QModelIndex& index, int role) const {
	if (role != Qt::UserRole || index.row() < 0 || index.row() >= this->mValues.size()) return {};
	return QVariant::fromValue(this->mValues.at(index.row()));
}

QHash<int, QByteArray> ObjectListModel::roleNames() const { return {{Qt::UserRole, "modelData"}}; }

} // namespace qmlhost
