// Windows Storage (upstream folds mounts onto physical disks through /sys/dev/block).
// Each fixed, ready volume is one entry keyed by its root ("C:/"); the system drive has
// hasRoot. Sorting, primary-disk and change signalling are upstream's applyDisks().
#include "storage.hpp"

#include <qdir.h>
#include <qhash.h>
#include <qstorageinfo.h>
#include <qtconcurrentrun.h>

#include <algorithm>
#include <cmath>

#include <windows.h>

namespace caelestia::shell::services {

using Qt::StringLiterals::operator""_s;

Storage::Storage(QObject* parent)
    : TickingService(parent)
    , m_futureWatcher(new QFutureWatcher<AccumHash>(this)) {
	QObject::connect(m_futureWatcher, &QFutureWatcher<AccumHash>::finished, this, [this] {
		applyDisks(m_futureWatcher->result());
	});
}

qreal Storage::percentage() const {
	qreal totalUsed = 0.0;
	qreal totalSize = 0.0;
	for (const DiskInfo* d: m_disks) {
		totalUsed += d->used();
		totalSize += d->total();
	}
	return totalSize > 0.0 ? totalUsed / totalSize : 0.0;
}

bool Storage::sameOrder(const QList<DiskInfo*>& a, const QList<DiskInfo*>& b) {
	if (a.size() != b.size()) return false;
	for (qsizetype i = 0; i < a.size(); ++i)
		if (a.at(i) != b.at(i)) return false;
	return true;
}

QQmlListProperty<DiskInfo> Storage::disksProp() { return {this, nullptr, &Storage::disksCount, &Storage::disksAt}; }
qsizetype Storage::disksCount(QQmlListProperty<DiskInfo>* prop) { return static_cast<Storage*>(prop->object)->m_disks.size(); }
DiskInfo* Storage::disksAt(QQmlListProperty<DiskInfo>* prop, qsizetype i) { return static_cast<Storage*>(prop->object)->m_disks.at(i); }
DiskInfo* Storage::manualPrimaryDisk() const { return m_manualPrimaryDisk.data(); }

void Storage::setManualPrimaryDisk(DiskInfo* disk) {
	if (m_manualPrimaryDisk.data() == disk) return;
	m_manualPrimaryDisk = disk;
	emit manualPrimaryDiskChanged();
	emit primaryDiskChanged();
}

DiskInfo* Storage::primaryDisk() const {
	if (auto* m = m_manualPrimaryDisk.data()) return m;
	return m_disks.isEmpty() ? nullptr : m_disks.first();
}

bool Storage::isPseudoFs(QByteArrayView /*fsType*/) { return false; }
QStringList Storage::resolveToPhysicalDisks(const QString& devicePath) { return {devicePath}; }

QHash<QByteArray, Storage::DeviceEntry> Storage::collectDevices() {
	QHash<QByteArray, DeviceEntry> byDevice;
	wchar_t sysDir[MAX_PATH] = {};
	GetSystemWindowsDirectoryW(sysDir, MAX_PATH);
	const auto sysRoot = QString::fromWCharArray(sysDir).left(2).toUpper() + u"/"_s;

	for (const QStorageInfo& v: QStorageInfo::mountedVolumes()) {
		if (!v.isReady() || !v.isValid() || v.bytesTotal() <= 0) continue;
		const auto root = QDir::fromNativeSeparators(v.rootPath());
		if (GetDriveTypeW(reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(root).utf16())) != DRIVE_FIXED) continue;
		const auto totalBytes = static_cast<quint64>(v.bytesTotal());
		const auto availBytes = static_cast<quint64>(v.bytesAvailable());
		DeviceEntry& e = byDevice[root.toUtf8()];
		e.device = root.toUtf8();
		e.fsType = v.fileSystemType();
		e.totalBytes = totalBytes;
		e.usedBytes = totalBytes > availBytes ? totalBytes - availBytes : 0;
		e.hasRoot = root.compare(sysRoot, Qt::CaseInsensitive) == 0;
	}
	return byDevice;
}

Storage::AccumHash Storage::foldToDisks(const QHash<QByteArray, DeviceEntry>& byDevice) {
	AccumHash byDisk;
	for (auto it = byDevice.constBegin(); it != byDevice.constEnd(); ++it) {
		Accum& a = byDisk[QString::fromUtf8(it.value().device)];
		a.usedBytes = it.value().usedBytes;
		a.totalBytes = it.value().totalBytes;
		a.hasRoot = it.value().hasRoot;
	}
	return byDisk;
}

void Storage::tick() {
	if (m_futureWatcher->isRunning()) return;
	m_futureWatcher->setFuture(QtConcurrent::run([] { return foldToDisks(collectDevices()); }));
}

void Storage::applyDisks(const AccumHash& byDisk) {
	const auto prevPercentage = percentage();
	QHash<QString, DiskInfo*> existing;
	existing.reserve(m_disks.size());
	for (auto* const d: std::as_const(m_disks)) existing.insert(d->mount(), d);

	QList<DiskInfo*> next;
	next.reserve(byDisk.size());
	for (auto it = byDisk.constBegin(); it != byDisk.constEnd(); ++it) {
		if (auto* const survivor = existing.take(it.key())) {
			survivor->update(it.value().usedBytes, it.value().totalBytes, it.value().hasRoot);
			next.append(survivor);
		} else {
			next.append(new DiskInfo(it.key(), it.value().usedBytes, it.value().totalBytes, it.value().hasRoot, this));
		}
	}
	std::ranges::sort(next, [](const DiskInfo* a, const DiskInfo* b) {
		if (a->hasRoot() != b->hasRoot()) return a->hasRoot();
		return a->mount() < b->mount();
	});

	bool manualCleared = false;
	if (const auto* m = m_manualPrimaryDisk.data(); m && existing.contains(m->mount())) {
		m_manualPrimaryDisk.clear();
		manualCleared = true;
	}
	for (auto* const stale: std::as_const(existing)) stale->deleteLater();

	const auto listChanged = !sameOrder(m_disks, next);
	const auto* prevPrimary = primaryDisk();
	m_disks = std::move(next);
	if (listChanged) emit disksChanged();
	if (std::abs(percentage() - prevPercentage) > 0.0001) emit percentageChanged();
	if (manualCleared) emit manualPrimaryDiskChanged();
	if (primaryDisk() != prevPrimary) emit primaryDiskChanged();
}

} // namespace caelestia::shell::services
