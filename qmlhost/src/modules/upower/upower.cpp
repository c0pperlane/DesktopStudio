#include "upower.hpp"

#include <algorithm>
#include <cmath>

#include <qcoreapplication.h>
#include <qloggingcategory.h>

// clang-format off
#include <windows.h>
#include <winioctl.h>
#include <initguid.h>
#include <devguid.h>
#include <setupapi.h>
#include <batclass.h>
#include <powrprof.h>
// clang-format on

#include "modules/support/stubhost.hpp"
#include "modules/winsvc/winsvc.hpp"

Q_LOGGING_CATEGORY(logUPower, "qmlhost.upower", QtInfoMsg);

namespace qmlhost::upower {

namespace {

// UPowerDeviceState / UPowerDeviceType values (see the QML enum holders).
enum State { Unknown = 0, Charging = 1, Discharging = 2, Empty = 3, FullyCharged = 4, PendingCharge = 5 };
enum Type { TypeUnknown = 0, LinePower = 1, Battery = 2 };
enum Profile { PowerSaver = 0, Balanced = 1, Performance = 2 };

// Windows power mode overlays (Settings > Power > Power mode).
const GUID kOverlayEfficiency = {0x961cc777, 0x2547, 0x4f9d, {0x81, 0x74, 0x7d, 0x86, 0x18, 0x1b, 0x8a, 0x7a}};
const GUID kOverlayBalanced = {0x00000000, 0x0000, 0x0000, {0, 0, 0, 0, 0, 0, 0, 0}};
const GUID kOverlayBetterPerformance = {0x3af9b8d9, 0x7c97, 0x431d, {0xad, 0x78, 0x34, 0xa8, 0xbf, 0xea, 0x43, 0x9f}};
const GUID kOverlayBestPerformance = {0xded574b5, 0x45a0, 0x4f42, {0x87, 0x37, 0x46, 0x34, 0x5c, 0x09, 0xc2, 0x38}};
// Classic power plans.
const GUID kPlanBalanced = {0x381b4222, 0xf694, 0x41f0, {0x96, 0x85, 0xff, 0x5b, 0xb2, 0x60, 0xdf, 0x2e}};
const GUID kPlanHighPerformance = {0x8c5e7fda, 0xe8bf, 0x4a96, {0x9a, 0x85, 0xa6, 0xe2, 0x3a, 0x8c, 0x63, 0x5c}};
const GUID kPlanPowerSaver = {0xa1841308, 0x3541, 0x4fab, {0xbc, 0x81, 0xf7, 0x15, 0x56, 0xf2, 0x0b, 0x4a}};

using GetOverlayFn = DWORD(WINAPI*)(GUID*);
using SetOverlayFn = DWORD(WINAPI*)(GUID);

HMODULE powrprof() {
	static HMODULE mod = LoadLibraryExW(L"powrprof.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
	return mod;
}
GetOverlayFn getOverlayFn() {
	static auto fn = powrprof() ? reinterpret_cast<GetOverlayFn>(GetProcAddress(powrprof(), "PowerGetEffectiveOverlayScheme")) : nullptr;
	return fn;
}
SetOverlayFn setOverlayFn() {
	static auto fn = powrprof() ? reinterpret_cast<SetOverlayFn>(GetProcAddress(powrprof(), "PowerSetActiveOverlayScheme")) : nullptr;
	return fn;
}

bool activePlanIs(const GUID& plan) {
	GUID* active = nullptr;
	if (PowerGetActiveScheme(nullptr, &active) != ERROR_SUCCESS || active == nullptr) return false;
	bool eq = IsEqualGUID(*active, plan) != 0;
	LocalFree(active);
	return eq;
}

int queryProfile(bool* fromOverlay) {
	*fromOverlay = false;
	GUID* active = nullptr;
	int planProfile = Balanced;
	bool balancedPlan = true;
	if (PowerGetActiveScheme(nullptr, &active) == ERROR_SUCCESS && active != nullptr) {
		if (IsEqualGUID(*active, kPlanHighPerformance)) planProfile = Performance;
		else if (IsEqualGUID(*active, kPlanPowerSaver)) planProfile = PowerSaver;
		balancedPlan = IsEqualGUID(*active, kPlanBalanced) != 0;
		LocalFree(active);
	}
	if (balancedPlan) {
		if (auto fn = getOverlayFn()) {
			GUID overlay {};
			if (fn(&overlay) == ERROR_SUCCESS) {
				*fromOverlay = true;
				if (IsEqualGUID(overlay, kOverlayEfficiency)) return PowerSaver;
				if (IsEqualGUID(overlay, kOverlayBestPerformance)) return Performance;
				return Balanced; // balanced or "better performance"
			}
		}
	}
	// Energy saver (battery saver) forces the efficiency profile.
	SYSTEM_POWER_STATUS sps {};
	if (GetSystemPowerStatus(&sps) && (sps.SystemStatusFlag & 1) != 0) return PowerSaver;
	return planProfile;
}

QString iconFor(double pct, int state) {
	if (state == FullyCharged) return QStringLiteral("battery-full-charged-symbolic");
	QString level = pct >= 0.9 ? "full" : pct >= 0.6 ? "good" : pct >= 0.2 ? "low" : pct >= 0.05 ? "caution" : "empty";
	bool charging = state == Charging || state == PendingCharge;
	return QString("battery-%1%2-symbolic").arg(level, charging ? "-charging" : "");
}

QString wstr(const wchar_t* s) { return QString::fromWCharArray(s); }

// One battery through IOCTL_BATTERY_*; false when the device does not answer.
bool queryBattery(const wchar_t* path, int index, DeviceSnapshot* out) {
	HANDLE h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
	                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE) return false;
	bool ok = false;
	DWORD bytes = 0;
	BATTERY_QUERY_INFORMATION bqi {};
	DWORD wait = 0;
	if (DeviceIoControl(h, IOCTL_BATTERY_QUERY_TAG, &wait, sizeof(wait), &bqi.BatteryTag, sizeof(bqi.BatteryTag), &bytes, nullptr)
	    && bqi.BatteryTag != 0) {
		BATTERY_INFORMATION bi {};
		bqi.InformationLevel = BatteryInformation;
		if (DeviceIoControl(h, IOCTL_BATTERY_QUERY_INFORMATION, &bqi, sizeof(bqi), &bi, sizeof(bi), &bytes, nullptr)
		    && (bi.Capabilities & BATTERY_SYSTEM_BATTERY) != 0) {
			BATTERY_WAIT_STATUS bws {};
			bws.BatteryTag = bqi.BatteryTag;
			BATTERY_STATUS bs {};
			if (DeviceIoControl(h, IOCTL_BATTERY_QUERY_STATUS, &bws, sizeof(bws), &bs, sizeof(bs), &bytes, nullptr)) {
				ok = true;
				bool relative = (bi.Capabilities & BATTERY_CAPACITY_RELATIVE) != 0;
				double scale = relative ? 0.0 : 1000.0; // mWh -> Wh
				double full = bi.FullChargedCapacity;
				double cap = bs.Capacity == BATTERY_UNKNOWN_CAPACITY ? 0 : bs.Capacity;
				double pct = full > 0 ? std::clamp(cap / full, 0.0, 1.0) : 0;
				out->type = Battery;
				out->powerSupply = true;
				out->isLaptopBattery = true;
				out->isPresent = true;
				out->percentage = pct;
				out->energy = scale > 0 ? cap / scale : 0;
				out->energyCapacity = scale > 0 ? full / scale : 0;
				double rate = (bs.Rate == static_cast<LONG>(BATTERY_UNKNOWN_RATE) || relative) ? 0 : bs.Rate / 1000.0;
				// Real UPower reports the magnitude; configs show it as "power draw".
				out->changeRate = std::abs(rate);
				if (bs.PowerState & BATTERY_CHARGING) out->state = Charging;
				else if (bs.PowerState & BATTERY_DISCHARGING) out->state = pct <= 0.001 ? Empty : Discharging;
				else if (bs.PowerState & BATTERY_POWER_ON_LINE) out->state = pct >= 0.99 ? FullyCharged : PendingCharge;
				else out->state = Unknown;
				if (bi.DesignedCapacity > 0 && !relative) {
					out->healthSupported = true;
					out->healthPercentage = std::min(100.0, 100.0 * full / bi.DesignedCapacity);
				}
				if (out->state == Discharging) {
					ULONG secs = 0;
					BATTERY_QUERY_INFORMATION tq = bqi;
					tq.InformationLevel = BatteryEstimatedTime;
					if (DeviceIoControl(h, IOCTL_BATTERY_QUERY_INFORMATION, &tq, sizeof(tq), &secs, sizeof(secs), &bytes, nullptr)
					    && secs != BATTERY_UNKNOWN_TIME) {
						out->timeToEmpty = secs;
					} else if (rate < 0 && cap > 0) {
						out->timeToEmpty = cap / (-rate * 1000.0) * 3600.0;
					}
				} else if (out->state == Charging && rate > 0 && full > cap) {
					out->timeToFull = (full - cap) / (rate * 1000.0) * 3600.0;
				}
				wchar_t name[128] {};
				BATTERY_QUERY_INFORMATION nq = bqi;
				nq.InformationLevel = BatteryDeviceName;
				if (DeviceIoControl(h, IOCTL_BATTERY_QUERY_INFORMATION, &nq, sizeof(nq), name, sizeof(name) - sizeof(wchar_t), &bytes, nullptr)) {
					out->model = wstr(name).trimmed();
				}
				out->nativePath = QString("BAT%1").arg(index);
				out->iconName = iconFor(pct, out->state);
				out->ready = true;
			}
		}
	}
	CloseHandle(h);
	return ok;
}

QList<DeviceSnapshot> queryBatteries() {
	QList<DeviceSnapshot> list;
	HDEVINFO info = SetupDiGetClassDevsW(&GUID_DEVCLASS_BATTERY, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
	if (info == INVALID_HANDLE_VALUE) return list;
	for (DWORD i = 0; i < 16; i++) {
		SP_DEVICE_INTERFACE_DATA did {};
		did.cbSize = sizeof(did);
		if (!SetupDiEnumDeviceInterfaces(info, nullptr, &GUID_DEVCLASS_BATTERY, i, &did)) break;
		DWORD need = 0;
		SetupDiGetDeviceInterfaceDetailW(info, &did, nullptr, 0, &need, nullptr);
		if (need == 0) continue;
		QByteArray buf(static_cast<int>(need), 0);
		auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buf.data());
		detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
		if (!SetupDiGetDeviceInterfaceDetailW(info, &did, detail, need, &need, nullptr)) continue;
		DeviceSnapshot s;
		if (queryBattery(detail->DevicePath, static_cast<int>(list.size()), &s)) list.append(s);
	}
	SetupDiDestroyDeviceInfoList(info);
	return list;
}

DeviceSnapshot fakeBattery() {
	DeviceSnapshot s;
	s.type = Battery;
	s.powerSupply = true;
	s.energy = 38;
	s.energyCapacity = 50;
	s.changeRate = 15.2;
	s.timeToEmpty = 9000;
	s.percentage = 0.76;
	s.isPresent = true;
	s.state = Discharging;
	s.healthPercentage = 92;
	s.healthSupported = true;
	s.iconName = "battery-good-symbolic";
	s.isLaptopBattery = true;
	s.nativePath = "BAT0";
	s.model = "Sample Battery";
	s.ready = true;
	return s;
}

const wchar_t* kWndClass = L"DesktopStudio.QmlHost.UPower";

LRESULT CALLBACK powerWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
	if (msg == WM_POWERBROADCAST) {
		if (auto* svc = reinterpret_cast<UPowerService*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA))) svc->refreshAsync();
		return TRUE;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

// ---- UPowerDevice ---------------------------------------------------------------------

void UPowerDevice::apply(const DeviceSnapshot& s) {
	auto& n = this->d;
	auto old = n;
	n = s;
	if (old.type != s.type) emit this->typeChanged();
	if (old.powerSupply != s.powerSupply) emit this->powerSupplyChanged();
	if (old.energy != s.energy) emit this->energyChanged();
	if (old.energyCapacity != s.energyCapacity) emit this->energyCapacityChanged();
	if (old.changeRate != s.changeRate) emit this->changeRateChanged();
	if (old.timeToEmpty != s.timeToEmpty) emit this->timeToEmptyChanged();
	if (old.timeToFull != s.timeToFull) emit this->timeToFullChanged();
	if (old.percentage != s.percentage) emit this->percentageChanged();
	if (old.isPresent != s.isPresent) emit this->isPresentChanged();
	if (old.state != s.state) emit this->stateChanged();
	if (old.healthPercentage != s.healthPercentage) emit this->healthPercentageChanged();
	if (old.healthSupported != s.healthSupported) emit this->healthSupportedChanged();
	if (old.iconName != s.iconName) emit this->iconNameChanged();
	if (old.isLaptopBattery != s.isLaptopBattery) emit this->isLaptopBatteryChanged();
	if (old.nativePath != s.nativePath) emit this->nativePathChanged();
	if (old.model != s.model) emit this->modelChanged();
	if (old.ready != s.ready) emit this->readyChanged();
}

// ---- UPowerService --------------------------------------------------------------------

UPowerService* UPowerService::instance() {
	static auto* svc = new UPowerService(); // NOLINT: process lifetime, shared by engines
	return svc;
}

namespace {
winsvc::ServiceWorker* worker() {
	static auto* w = new winsvc::ServiceWorker("qmlhost-upower"); // NOLINT
	return w;
}
} // namespace

UPowerService::UPowerService() {
	this->mDisplay = new UPowerDevice(this);
	this->mFake = stubConfig().fakeData;
	if (this->mFake) {
		PowerSnapshot s;
		s.onBattery = true;
		s.display = fakeBattery();
		s.display.nativePath = "";
		s.display.model = "";
		s.display.healthPercentage = 0;
		s.display.healthSupported = false;
		s.devices = {fakeBattery()};
		s.profile = Balanced;
		this->apply(s);
		return;
	}
	// First read is synchronous (a few ms) so the first frame already has real values.
	this->apply(UPowerService::query());
	this->installNotifications();
	this->mPoll.setInterval(30000);
	QObject::connect(&this->mPoll, &QTimer::timeout, this, &UPowerService::refreshAsync);
	this->mPoll.start();
	this->mDebounce.setSingleShot(true);
	this->mDebounce.setInterval(150);
	QObject::connect(&this->mDebounce, &QTimer::timeout, this, [this] {
		if (this->mRefreshing) {
			this->mRefreshAgain = true;
			return;
		}
		this->mRefreshing = true;
		worker()->post([this] {
			auto snap = UPowerService::query();
			winsvc::toGui(this, [this, snap] {
				this->mRefreshing = false;
				this->apply(snap);
				if (this->mRefreshAgain) {
					this->mRefreshAgain = false;
					this->refreshAsync();
				}
			});
		});
	});
}

void UPowerService::refreshAsync() {
	if (this->mFake) return;
	if (!winsvc::onGuiThread()) {
		winsvc::toGui(this, [this] { this->refreshAsync(); });
		return;
	}
	this->mDebounce.start();
}

void UPowerService::installNotifications() {
	WNDCLASSEXW wc {};
	wc.cbSize = sizeof(wc);
	wc.lpfnWndProc = powerWndProc;
	wc.hInstance = GetModuleHandleW(nullptr);
	wc.lpszClassName = kWndClass;
	RegisterClassExW(&wc);
	HWND hwnd = CreateWindowExW(0, kWndClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
	if (hwnd == nullptr) {
		qCWarning(logUPower) << "upower: no notification window; polling only";
		return;
	}
	SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
	for (const GUID* g: {&GUID_ACDC_POWER_SOURCE, &GUID_BATTERY_PERCENTAGE_REMAINING, &GUID_POWER_SAVING_STATUS,
	                     &GUID_POWERSCHEME_PERSONALITY}) {
		RegisterPowerSettingNotification(hwnd, g, DEVICE_NOTIFY_WINDOW_HANDLE);
	}
	// Power mode (overlay) changes: Windows 10 1809+.
	using RegisterFn = HRESULT(WINAPI*)(ULONG, void(WINAPI*)(int, void*), void*, void**);
	if (auto fn = powrprof() ? reinterpret_cast<RegisterFn>(GetProcAddress(powrprof(), "PowerRegisterForEffectivePowerModeNotifications")) : nullptr) {
		void* handle = nullptr;
		if (SUCCEEDED(fn(2 /* EFFECTIVE_POWER_MODE_V2 */, [](int, void* ctx) { static_cast<UPowerService*>(ctx)->refreshAsync(); }, this, &handle))
		    && handle != nullptr) {
			using UnregisterFn = HRESULT(WINAPI*)(void*);
			auto unreg = reinterpret_cast<UnregisterFn>(GetProcAddress(powrprof(), "PowerUnregisterFromEffectivePowerModeNotifications"));
			if (unreg != nullptr && QCoreApplication::instance() != nullptr) {
				QObject::connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this, [unreg, handle] { unreg(handle); });
			}
		}
	}
}

PowerSnapshot UPowerService::query() {
	PowerSnapshot s;
	SYSTEM_POWER_STATUS sps {};
	bool haveSps = GetSystemPowerStatus(&sps) != 0;
	s.onBattery = haveSps && sps.ACLineStatus == 0;
	s.devices = queryBatteries();
	bool spsBattery = haveSps && sps.BatteryFlag != 128 && sps.BatteryFlag != 255;

	if (s.devices.isEmpty() && spsBattery) {
		// IOCTLs unavailable: synthesise one battery from GetSystemPowerStatus.
		DeviceSnapshot b;
		b.type = Battery;
		b.powerSupply = true;
		b.isLaptopBattery = true;
		b.isPresent = true;
		b.percentage = sps.BatteryLifePercent <= 100 ? sps.BatteryLifePercent / 100.0 : 0;
		if (sps.BatteryFlag & 8) b.state = Charging;
		else if (sps.ACLineStatus == 0) b.state = Discharging;
		else b.state = b.percentage >= 0.99 ? FullyCharged : PendingCharge;
		if (b.state == Discharging && sps.BatteryLifeTime != static_cast<DWORD>(-1)) b.timeToEmpty = sps.BatteryLifeTime;
		b.iconName = iconFor(b.percentage, b.state);
		b.nativePath = "BAT0";
		b.ready = true;
		s.devices.append(b);
	}

	auto& d = s.display;
	d.ready = true;
	if (!s.devices.isEmpty()) {
		d.type = Battery;
		d.powerSupply = true;
		d.isLaptopBattery = true;
		d.isPresent = true;
		double e = 0;
		double cap = 0;
		double rate = 0;
		double tte = 0;
		double ttf = 0;
		double pctSum = 0;
		bool anyCharging = false;
		bool anyDischarging = false;
		bool allFull = true;
		for (const auto& b: s.devices) {
			e += b.energy;
			cap += b.energyCapacity;
			rate += b.changeRate;
			tte += b.timeToEmpty;
			ttf = std::max(ttf, b.timeToFull);
			pctSum += b.percentage;
			anyCharging |= b.state == Charging;
			anyDischarging |= b.state == Discharging;
			allFull &= b.state == FullyCharged;
		}
		d.energy = e;
		d.energyCapacity = cap;
		d.changeRate = rate;
		d.percentage = cap > 0 ? std::clamp(e / cap, 0.0, 1.0) : pctSum / s.devices.size();
		d.state = anyCharging ? Charging : anyDischarging ? Discharging : allFull ? FullyCharged : PendingCharge;
		d.timeToEmpty = d.state == Discharging ? tte : 0;
		d.timeToFull = d.state == Charging ? ttf : 0;
		d.iconName = iconFor(d.percentage, d.state);

		// The AC adapter, as UPower lists it on laptops.
		DeviceSnapshot ac;
		ac.type = LinePower;
		ac.powerSupply = true;
		ac.isPresent = haveSps && sps.ACLineStatus == 1;
		ac.nativePath = "AC";
		ac.iconName = "ac-adapter-symbolic";
		ac.ready = true;
		s.devices.append(ac);
	} else {
		d.type = TypeUnknown; // desktop: like UPower's display device with no battery
		d.iconName = "";
	}
	s.profile = queryProfile(&s.profileFromOverlay);
	return s;
}

void UPowerService::apply(const PowerSnapshot& s) {
	this->mDisplay->apply(s.display);
	// Diff the device list by nativePath, keeping object identity.
	QList<UPowerDevice*> next;
	for (const auto& ds: s.devices) {
		UPowerDevice* dev = nullptr;
		for (auto* old: this->mDevices.valueList()) {
			if (old->nativePath() == ds.nativePath) dev = old;
		}
		if (dev == nullptr) dev = new UPowerDevice(this);
		dev->apply(ds);
		next.append(dev);
	}
	auto oldList = this->mDevices.valueList();
	this->mDevices.diffUpdate(next);
	for (auto* old: oldList) {
		if (!next.contains(old)) old->deleteLater();
	}
	if (this->mOnBattery != s.onBattery) {
		this->mOnBattery = s.onBattery;
		emit this->onBatteryChanged();
	}
	if (this->mProfile != s.profile) {
		this->mProfile = s.profile;
		emit this->profileChanged();
	}
}

bool UPowerService::hasPerformanceProfile() const {
	if (this->mFake) return true;
	return setOverlayFn() != nullptr || activePlanIs(kPlanHighPerformance);
}

void UPowerService::setProfile(int profile) {
	if (profile < PowerSaver || profile > Performance || profile == this->mProfile) return;
	if (this->mFake) {
		this->mProfile = profile;
		emit this->profileChanged();
		return;
	}
	auto fn = setOverlayFn();
	if (fn == nullptr || !activePlanIs(kPlanBalanced)) {
		StubHost::warnUnsupported("Quickshell.Services.UPower",
		                          "PowerProfiles.profile (Windows power mode needs the Balanced plan)");
		return;
	}
	const GUID& g = profile == PowerSaver ? kOverlayEfficiency : profile == Performance ? kOverlayBestPerformance : kOverlayBalanced;
	auto err = fn(g);
	if (err != ERROR_SUCCESS) {
		qCWarning(logUPower) << "upower: PowerSetActiveOverlayScheme failed" << err;
		return;
	}
	(void) kOverlayBetterPerformance;
	this->mProfile = profile;
	emit this->profileChanged();
	this->refreshAsync();
}

// ---- QML singletons -------------------------------------------------------------------

UPowerQml::UPowerQml(QObject* parent): QObject(parent) {
	QObject::connect(UPowerService::instance(), &UPowerService::onBatteryChanged, this, &UPowerQml::onBatteryChanged);
}

PowerProfilesQml::PowerProfilesQml(QObject* parent): QObject(parent) {
	QObject::connect(UPowerService::instance(), &UPowerService::profileChanged, this, &PowerProfilesQml::profileChanged);
}

} // namespace qmlhost::upower
