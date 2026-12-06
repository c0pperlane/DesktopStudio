#pragma once
#include <bluetoothapis.h>
#include <wlanapi.h>
#include <netlistmgr.h>

// Bluetooth, Wi-Fi and microphone status for the matching bar widgets and the control center.
// Each read is cheap and synchronous; the runtime samples them every few seconds while visible.

struct BluetoothStatus
{
    bool present = false, on = false;
    std::vector<std::wstring> connected;
};

inline BluetoothStatus readBluetooth()
{
    BluetoothStatus status;
    BLUETOOTH_FIND_RADIO_PARAMS radioParams{sizeof(radioParams)};
    HANDLE radio = nullptr;
    HBLUETOOTH_RADIO_FIND radios = BluetoothFindFirstRadio(&radioParams, &radio);
    if (!radios) return status; // No adapter, or the adapter is switched off in Windows.
    status.present = true;
    // A radio that is switched off in Windows is neither connectable nor reports its devices.
    status.on = BluetoothIsConnectable(radio) != FALSE;
    BLUETOOTH_DEVICE_SEARCH_PARAMS search{sizeof(search)};
    search.fReturnConnected = TRUE;
    search.fReturnRemembered = TRUE;
    search.fReturnAuthenticated = TRUE;
    search.hRadio = radio;
    BLUETOOTH_DEVICE_INFO device{sizeof(device)};
    if (HBLUETOOTH_DEVICE_FIND found = BluetoothFindFirstDevice(&search, &device))
    {
        do
        {
            if (device.fConnected && device.szName[0])
            {
                status.on = true;
                if (status.connected.size() < 8) status.connected.push_back(device.szName);
            }
            device.dwSize = sizeof(device);
        } while (BluetoothFindNextDevice(found, &device));
        BluetoothFindDeviceClose(found);
    }
    CloseHandle(radio);
    BluetoothFindRadioClose(radios);
    return status;
}

struct WifiStatus
{
    bool present = false, connected = false;
    std::wstring name;
    int signal = -1; // 0–100, or -1 when Windows does not share it
};

inline std::wstring connectedNetworkName()
{
    // Windows 11 asks apps for location access before sharing the SSID. The Network List
    // Manager still names the connected network (normally the SSID) without it.
    std::wstring name;
    INetworkListManager *manager = nullptr;
    if (FAILED(CoCreateInstance(CLSID_NetworkListManager, nullptr, CLSCTX_ALL, IID_INetworkListManager, (void **)&manager))) return name;
    IEnumNetworks *networks = nullptr;
    if (SUCCEEDED(manager->GetNetworks(NLM_ENUM_NETWORK_CONNECTED, &networks)) && networks)
    {
        INetwork *network = nullptr;
        ULONG fetched = 0;
        while (name.empty() && networks->Next(1, &network, &fetched) == S_OK && network)
        {
            BSTR text = nullptr;
            if (SUCCEEDED(network->GetName(&text)) && text) { name = text; SysFreeString(text); }
            network->Release();
        }
        networks->Release();
    }
    manager->Release();
    return name;
}

inline WifiStatus readWifi()
{
    WifiStatus status;
    HANDLE client = nullptr;
    DWORD version = 0;
    if (WlanOpenHandle(2, nullptr, &version, &client) != ERROR_SUCCESS) return status;
    PWLAN_INTERFACE_INFO_LIST list = nullptr;
    if (WlanEnumInterfaces(client, nullptr, &list) == ERROR_SUCCESS && list)
    {
        status.present = list->dwNumberOfItems > 0;
        for (DWORD i = 0; i < list->dwNumberOfItems && !status.connected; i++)
        {
            const auto &face = list->InterfaceInfo[i];
            if (face.isState != wlan_interface_state_connected) continue;
            status.connected = true;
            DWORD size = 0;
            PWLAN_CONNECTION_ATTRIBUTES attributes = nullptr;
            WLAN_OPCODE_VALUE_TYPE kind{};
            if (WlanQueryInterface(client, &face.InterfaceGuid, wlan_intf_opcode_current_connection, nullptr, &size,
                                   (PVOID *)&attributes, &kind) == ERROR_SUCCESS && attributes)
            {
                const auto &ssid = attributes->wlanAssociationAttributes.dot11Ssid;
                std::string raw(reinterpret_cast<const char *>(ssid.ucSSID), std::min<ULONG>(ssid.uSSIDLength, 32));
                if (!raw.empty()) status.name = wide(raw);
                status.signal = int(attributes->wlanAssociationAttributes.wlanSignalQuality);
                WlanFreeMemory(attributes);
            }
        }
        WlanFreeMemory(list);
    }
    WlanCloseHandle(client, nullptr);
    if (status.connected && status.name.empty()) status.name = connectedNetworkName();
    return status;
}

struct MicrophoneStatus
{
    bool present = false, muted = false;
    int level = -1;
};

inline IAudioEndpointVolume *captureEndpoint()
{
    IMMDeviceEnumerator *devices = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, __uuidof(IMMDeviceEnumerator), (void **)&devices))) return nullptr;
    IMMDevice *device = nullptr;
    IAudioEndpointVolume *endpoint = nullptr;
    if (SUCCEEDED(devices->GetDefaultAudioEndpoint(eCapture, eCommunications, &device)))
    {
        device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, (void **)&endpoint);
        device->Release();
    }
    devices->Release();
    return endpoint;
}

inline MicrophoneStatus readMicrophone()
{
    MicrophoneStatus status;
    if (auto endpoint = captureEndpoint())
    {
        status.present = true;
        BOOL muted = FALSE;
        float level = 0;
        if (SUCCEEDED(endpoint->GetMute(&muted))) status.muted = muted != FALSE;
        if (SUCCEEDED(endpoint->GetMasterVolumeLevelScalar(&level))) status.level = int(std::lround(level * 100));
        endpoint->Release();
    }
    return status;
}

inline void toggleMicrophone()
{
    if (auto endpoint = captureEndpoint())
    {
        BOOL muted = FALSE;
        if (SUCCEEDED(endpoint->GetMute(&muted))) endpoint->SetMute(!muted, nullptr);
        endpoint->Release();
    }
}

// The text a status widget shows, shared with the gallery and the self-test.
inline std::wstring bluetoothCaption(const BluetoothStatus &b)
{
    if (!b.present) return L"Bluetooth off";
    if (!b.connected.empty())
        return b.connected.size() == 1 ? b.connected[0] : b.connected[0] + L" +" + std::to_wstring(b.connected.size() - 1);
    return b.on ? L"Bluetooth on" : L"Bluetooth off";
}
inline std::wstring wifiCaption(const WifiStatus &w)
{
    if (!w.present) return L"No Wi-Fi";
    if (!w.connected) return L"Not connected";
    return w.name.empty() ? L"Connected" : w.name;
}
inline std::wstring microphoneCaption(const MicrophoneStatus &m)
{
    if (!m.present) return L"No microphone";
    return m.muted ? L"Muted" : (m.level >= 0 ? std::to_wstring(m.level) + L"%" : L"On");
}

struct ConnectivitySampler
{
    BluetoothStatus bluetooth;
    WifiStatus wifi;
    MicrophoneStatus microphone;
    // Returns true when anything a widget shows changed.
    bool sample(bool wantBluetooth, bool wantWifi, bool wantMicrophone)
    {
        bool changed = false;
        if (wantBluetooth)
        {
            auto next = readBluetooth();
            changed |= next.present != bluetooth.present || next.on != bluetooth.on || next.connected != bluetooth.connected;
            bluetooth = std::move(next);
        }
        if (wantWifi)
        {
            auto next = readWifi();
            changed |= next.present != wifi.present || next.connected != wifi.connected || next.name != wifi.name || next.signal != wifi.signal;
            wifi = std::move(next);
        }
        if (wantMicrophone)
        {
            auto next = readMicrophone();
            changed |= next.present != microphone.present || next.muted != microphone.muted || next.level != microphone.level;
            microphone = next;
        }
        return changed;
    }
};
