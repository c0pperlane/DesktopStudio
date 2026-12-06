#pragma once
// Quickshell.Services.UPower on Windows.
//
//   UPower         singleton: displayDevice (aggregate, never null), devices, onBattery.
//   UPowerDevice   one per battery (IOCTL_BATTERY_*) plus the AC adapter on machines with a
//                  battery. GetSystemPowerStatus is the fallback and the AC/onBattery source.
//   PowerProfiles  singleton: profile <-> Windows power mode (powrprof overlay schemes:
//                  efficiency / balanced / best performance), falling back to the active
//                  power plan when overlays are not available.
// Refresh: WM_POWERBROADCAST power-setting notifications (AC/DC, battery %, power saving,
// power mode) on a message-only window, plus a 30 s safety poll. Battery IOCTLs run on a
// worker thread; snapshots are applied on the GUI thread.
// --fake-data: one laptop battery at 76 %, discharging (the stub's sample values).
//
// Enum holders (UPowerDeviceState, UPowerDeviceType, PowerProfile,
// PerformanceDegradationReason) stay QML singletons in this module.

#include <qlist.h>
#include <qobject.h>
#include <qqmlintegration.h>
#include <qstring.h>
#include <qtimer.h>
#include <qvariant.h>

#include "core/model.hpp"

class QQmlEngine;
class QJSEngine;

namespace qmlhost::upower {

struct DeviceSnapshot {
	int type = 0;
	bool powerSupply = false;
	double energy = 0;
	double energyCapacity = 0;
	double changeRate = 0;
	double timeToEmpty = 0;
	double timeToFull = 0;
	double percentage = 0;
	bool isPresent = false;
	int state = 0;
	double healthPercentage = 0;
	bool healthSupported = false;
	QString iconName;
	bool isLaptopBattery = false;
	QString nativePath;
	QString model;
	bool ready = false;
};

class UPowerDevice: public QObject {
	Q_OBJECT;
	QML_ELEMENT;
	QML_UNCREATABLE("UPowerDevice instances come from UPower");
	Q_PROPERTY(int type READ type NOTIFY typeChanged);
	Q_PROPERTY(bool powerSupply READ powerSupply NOTIFY powerSupplyChanged);
	Q_PROPERTY(qreal energy READ energy NOTIFY energyChanged);
	Q_PROPERTY(qreal energyCapacity READ energyCapacity NOTIFY energyCapacityChanged);
	Q_PROPERTY(qreal changeRate READ changeRate NOTIFY changeRateChanged);
	Q_PROPERTY(qreal timeToEmpty READ timeToEmpty NOTIFY timeToEmptyChanged);
	Q_PROPERTY(qreal timeToFull READ timeToFull NOTIFY timeToFullChanged);
	Q_PROPERTY(qreal percentage READ percentage NOTIFY percentageChanged);
	Q_PROPERTY(bool isPresent READ isPresent NOTIFY isPresentChanged);
	Q_PROPERTY(int state READ state NOTIFY stateChanged);
	Q_PROPERTY(qreal healthPercentage READ healthPercentage NOTIFY healthPercentageChanged);
	Q_PROPERTY(bool healthSupported READ healthSupported NOTIFY healthSupportedChanged);
	Q_PROPERTY(QString iconName READ iconName NOTIFY iconNameChanged);
	Q_PROPERTY(bool isLaptopBattery READ isLaptopBattery NOTIFY isLaptopBatteryChanged);
	Q_PROPERTY(QString nativePath READ nativePath NOTIFY nativePathChanged);
	Q_PROPERTY(QString model READ model NOTIFY modelChanged);
	Q_PROPERTY(bool ready READ ready NOTIFY readyChanged);

public:
	explicit UPowerDevice(QObject* parent = nullptr): QObject(parent) {}

	void apply(const DeviceSnapshot& s);

	[[nodiscard]] int type() const { return this->d.type; }
	[[nodiscard]] bool powerSupply() const { return this->d.powerSupply; }
	[[nodiscard]] qreal energy() const { return this->d.energy; }
	[[nodiscard]] qreal energyCapacity() const { return this->d.energyCapacity; }
	[[nodiscard]] qreal changeRate() const { return this->d.changeRate; }
	[[nodiscard]] qreal timeToEmpty() const { return this->d.timeToEmpty; }
	[[nodiscard]] qreal timeToFull() const { return this->d.timeToFull; }
	[[nodiscard]] qreal percentage() const { return this->d.percentage; }
	[[nodiscard]] bool isPresent() const { return this->d.isPresent; }
	[[nodiscard]] int state() const { return this->d.state; }
	[[nodiscard]] qreal healthPercentage() const { return this->d.healthPercentage; }
	[[nodiscard]] bool healthSupported() const { return this->d.healthSupported; }
	[[nodiscard]] QString iconName() const { return this->d.iconName; }
	[[nodiscard]] bool isLaptopBattery() const { return this->d.isLaptopBattery; }
	[[nodiscard]] QString nativePath() const { return this->d.nativePath; }
	[[nodiscard]] QString model() const { return this->d.model; }
	[[nodiscard]] bool ready() const { return this->d.ready; }

signals:
	void typeChanged();
	void powerSupplyChanged();
	void energyChanged();
	void energyCapacityChanged();
	void changeRateChanged();
	void timeToEmptyChanged();
	void timeToFullChanged();
	void percentageChanged();
	void isPresentChanged();
	void stateChanged();
	void healthPercentageChanged();
	void healthSupportedChanged();
	void iconNameChanged();
	void isLaptopBatteryChanged();
	void nativePathChanged();
	void modelChanged();
	void readyChanged();

private:
	DeviceSnapshot d;
};

struct PowerSnapshot {
	bool onBattery = false;
	DeviceSnapshot display;
	QList<DeviceSnapshot> devices; // keyed by nativePath
	int profile = 1;
	bool profileFromOverlay = false;
};

// Process-wide service (shared by every engine generation). GUI thread only.
class UPowerService: public QObject {
	Q_OBJECT;

public:
	static UPowerService* instance();

	[[nodiscard]] UPowerDevice* displayDevice() const { return this->mDisplay; }
	[[nodiscard]] ObjectModel<UPowerDevice>* devices() { return &this->mDevices; }
	[[nodiscard]] bool onBattery() const { return this->mOnBattery; }
	[[nodiscard]] int profile() const { return this->mProfile; }
	[[nodiscard]] bool hasPerformanceProfile() const;
	void setProfile(int profile);

	// Synchronous query (worker-free), used by the first read and the self-test.
	static PowerSnapshot query();
	void refreshAsync();

signals:
	void onBatteryChanged();
	void profileChanged();

private:
	explicit UPowerService();
	void apply(const PowerSnapshot& s);
	void installNotifications();

	UPowerDevice* mDisplay = nullptr;
	ObjectModel<UPowerDevice> mDevices {this};
	bool mOnBattery = false;
	int mProfile = 1;
	bool mFake = false;
	bool mRefreshing = false;
	bool mRefreshAgain = false;
	QTimer mPoll;
	QTimer mDebounce;
};

class UPowerQml: public QObject {
	Q_OBJECT;
	QML_NAMED_ELEMENT(UPower);
	QML_SINGLETON;
	Q_PROPERTY(qmlhost::upower::UPowerDevice* displayDevice READ displayDevice CONSTANT);
	Q_PROPERTY(UntypedObjectModel* devices READ devices CONSTANT);
	Q_PROPERTY(bool onBattery READ onBattery NOTIFY onBatteryChanged);

public:
	explicit UPowerQml(QObject* parent = nullptr);
	[[nodiscard]] UPowerDevice* displayDevice() const { return UPowerService::instance()->displayDevice(); }
	[[nodiscard]] UntypedObjectModel* devices() const { return UPowerService::instance()->devices(); }
	[[nodiscard]] bool onBattery() const { return UPowerService::instance()->onBattery(); }

signals:
	void onBatteryChanged();
};

class PowerProfilesQml: public QObject {
	Q_OBJECT;
	QML_NAMED_ELEMENT(PowerProfiles);
	QML_SINGLETON;
	Q_PROPERTY(int profile READ profile WRITE setProfile NOTIFY profileChanged);
	Q_PROPERTY(bool hasPerformanceProfile READ hasPerformanceProfile NOTIFY hasPerformanceProfileChanged);
	Q_PROPERTY(int degradationReason READ degradationReason NOTIFY degradationReasonChanged);
	Q_PROPERTY(QVariantList holds READ holds NOTIFY holdsChanged);

public:
	explicit PowerProfilesQml(QObject* parent = nullptr);
	[[nodiscard]] int profile() const { return UPowerService::instance()->profile(); }
	void setProfile(int profile) { UPowerService::instance()->setProfile(profile); }
	[[nodiscard]] bool hasPerformanceProfile() const { return UPowerService::instance()->hasPerformanceProfile(); }
	[[nodiscard]] int degradationReason() const { return 0; }
	[[nodiscard]] QVariantList holds() const { return {}; }

signals:
	void profileChanged();
	void hasPerformanceProfileChanged();
	void degradationReasonChanged();
	void holdsChanged();
};

} // namespace qmlhost::upower
