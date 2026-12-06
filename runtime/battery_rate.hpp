#pragma once
#include <winioctl.h>
#include <setupapi.h>
#include <batclass.h>

// Charge or discharge rate for the Battery drain widget. Every battery that Windows exposes
// through the battery class driver (all ACPI laptop batteries) answers IOCTL_BATTERY_QUERY_STATUS.
// When a battery reports capacity but no rate, the rate is derived from the change in capacity.
struct BatteryRate
{
    bool present = false;   // at least one battery
    bool known = false;     // watts is meaningful
    bool charging = false, onAc = false;
    double watts = 0;       // positive while charging, negative while discharging
    double capacityWh = 0, fullWh = 0;
    int percent = -1;
    int secondsLeft = -1;   // until empty while discharging, until full while charging
};

// One wording for the power state everywhere (Battery, Battery drain, System area), matching what
// Windows shows: charging only while the battery reports it is charging, not merely while on AC.
inline const wchar_t *batteryPowerState(bool onAc,bool charging,int percent)
{
    if(charging)return L"Charging";
    if(!onAc)return L"On battery";
    return percent>=100?L"Fully charged":L"Plugged in, not charging";
}
inline const wchar_t *batteryPowerState(const SYSTEM_POWER_STATUS &s)
{
    const bool charging=s.BatteryFlag!=255 && (s.BatteryFlag&8);
    return batteryPowerState(s.ACLineStatus==1,charging,s.BatteryLifePercent<=100?int(s.BatteryLifePercent):-1);
}

inline BatteryRate readBatteryRate()
{
    BatteryRate result;
    static const GUID batteryInterface{0x72631e54,0x78a4,0x11d0,{0xbc,0xf7,0x00,0xaa,0x00,0xb7,0xb3,0x2a}};
    HDEVINFO set=SetupDiGetClassDevsW(&batteryInterface,nullptr,nullptr,DIGCF_PRESENT|DIGCF_DEVICEINTERFACE);
    long long milliwatts=0;
    bool rateKnown=false,relative=false;
    if(set!=INVALID_HANDLE_VALUE){
        for(DWORD i=0;i<8;++i){
            SP_DEVICE_INTERFACE_DATA data{sizeof(data)};
            if(!SetupDiEnumDeviceInterfaces(set,nullptr,&batteryInterface,i,&data))break;
            DWORD need=0;
            SetupDiGetDeviceInterfaceDetailW(set,&data,nullptr,0,&need,nullptr);
            if(need<sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W))continue;
            std::vector<BYTE> buffer(need);
            auto *detail=reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buffer.data());
            detail->cbSize=sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
            if(!SetupDiGetDeviceInterfaceDetailW(set,&data,detail,need,nullptr,nullptr))continue;
            HANDLE device=CreateFileW(detail->DevicePath,GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,
                                      nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
            if(device==INVALID_HANDLE_VALUE)continue;
            ULONG wait=0,tag=0;DWORD got=0;
            if(DeviceIoControl(device,IOCTL_BATTERY_QUERY_TAG,&wait,sizeof(wait),&tag,sizeof(tag),&got,nullptr) && tag){
                BATTERY_QUERY_INFORMATION query{};query.BatteryTag=tag;query.InformationLevel=BatteryInformation;
                BATTERY_INFORMATION info{};
                if(DeviceIoControl(device,IOCTL_BATTERY_QUERY_INFORMATION,&query,sizeof(query),&info,sizeof(info),&got,nullptr)){
                    // Relative batteries report capacity in percent and rate in unknown units.
                    if(info.Capabilities&BATTERY_CAPACITY_RELATIVE)relative=true;
                    else if(info.FullChargedCapacity!=BATTERY_UNKNOWN_CAPACITY)result.fullWh+=info.FullChargedCapacity/1000.;
                }
                BATTERY_WAIT_STATUS wanted{};wanted.BatteryTag=tag;
                BATTERY_STATUS status{};
                if(DeviceIoControl(device,IOCTL_BATTERY_QUERY_STATUS,&wanted,sizeof(wanted),&status,sizeof(status),&got,nullptr)){
                    result.present=true;
                    if(ULONG(status.Rate)!=ULONG(BATTERY_UNKNOWN_RATE)){milliwatts+=LONG(status.Rate);rateKnown=true;}
                    if(status.Capacity!=BATTERY_UNKNOWN_CAPACITY && !relative)result.capacityWh+=status.Capacity/1000.;
                    if(status.PowerState&BATTERY_CHARGING)result.charging=true;
                    if(status.PowerState&BATTERY_POWER_ON_LINE)result.onAc=true;
                }
            }
            CloseHandle(device);
        }
        SetupDiDestroyDeviceInfoList(set);
    }
    SYSTEM_POWER_STATUS power{};
    if(GetSystemPowerStatus(&power)){
        if(power.BatteryLifePercent<=100)result.percent=power.BatteryLifePercent;
        if(power.ACLineStatus==1)result.onAc=true;
        // Windows' own battery flyout reports "charging" from this flag; follow it so every surface agrees.
        if(power.BatteryFlag!=255 && (power.BatteryFlag&8))result.charging=true;
        if(!result.charging && power.BatteryLifeTime!=DWORD(-1))result.secondsLeft=int(power.BatteryLifeTime);
        if(!(power.BatteryFlag&128) && power.BatteryLifePercent<=100)result.present=true;
    }
    if(rateKnown && !relative){result.known=true;result.watts=milliwatts/1000.;}
    return result;
}

// Samples the battery and keeps the previous capacity to derive a rate when the driver gives none.
class BatteryRateSampler
{
    double lastWh=-1;
    ULONGLONG lastAt=0;
  public:
    BatteryRate current;
    void sample()
    {
        auto next=readBatteryRate();
        const ULONGLONG now=GetTickCount64();
        if(!next.known && next.capacityWh>0 && lastWh>0 && now>lastAt+20000){
            next.watts=(next.capacityWh-lastWh)/((now-lastAt)/3600000.);
            next.known=std::abs(next.watts)<500;
        }
        if(next.capacityWh>0 && (lastWh<0 || now>lastAt+20000)){lastWh=next.capacityWh;lastAt=now;}
        if(next.known){
            if(next.watts<-.05 && next.capacityWh>0 && next.secondsLeft<0)next.secondsLeft=int(next.capacityWh/-next.watts*3600);
            if(next.watts>.05 && next.fullWh>next.capacityWh)next.secondsLeft=int((next.fullWh-next.capacityWh)/next.watts*3600);
        }
        current=next;
    }
};
