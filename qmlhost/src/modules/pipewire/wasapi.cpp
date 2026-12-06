// Core Audio backend for Quickshell.Services.Pipewire. Everything here runs on the audio
// worker thread (MTA) except the thin public entry points, which only post to it.
// clang-format off
#include <windows.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <audiopolicy.h>
#include <functiondiscoverykeys_devpkey.h>
#include <shlwapi.h>
#include <wrl/client.h>
// clang-format on

#include "wasapi.hpp"

#include <atomic>

#include <qfileinfo.h>
#include <qhash.h>
#include <qloggingcategory.h>
#include <qset.h>
#include <qtimer.h>

#include "modules/support/stubhost.hpp"
#include "modules/winsvc/winsvc.hpp"

Q_DECLARE_LOGGING_CATEGORY(logPw);

using Microsoft::WRL::ComPtr;

namespace qmlhost::pipewire {

namespace {

// PwNodeType flags / PwAudioChannel values (QML enum holders).
constexpr int kAudioSink = 17;
constexpr int kAudioSource = 9;
constexpr int kAudioOutStream = 21;
constexpr int kAudioInStream = 13;

QList<int> channelLayout(UINT count) {
	// FL FR FC LFE RL RR SL SR (WAVE_FORMAT_EXTENSIBLE speaker order) as spa channels.
	static const int order[] = {3, 4, 5, 6, 12, 13, 7, 8};
	if (count == 1) return {2}; // Mono
	QList<int> out;
	for (UINT i = 0; i < count; i++) out.append(i < 8 ? order[i] : 4096 + static_cast<int>(i)); // Aux
	if (count == 4) out = {3, 4, 12, 13};
	return out;
}

QString propString(IPropertyStore* store, const PROPERTYKEY& key) {
	PROPVARIANT pv;
	PropVariantInit(&pv);
	QString out;
	if (SUCCEEDED(store->GetValue(key, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal) out = QString::fromWCharArray(pv.pwszVal);
	PropVariantClear(&pv);
	return out;
}

UINT propUInt(IPropertyStore* store, const PROPERTYKEY& key, UINT def) {
	PROPVARIANT pv;
	PropVariantInit(&pv);
	UINT out = def;
	if (SUCCEEDED(store->GetValue(key, &pv)) && pv.vt == VT_UI4) out = pv.ulVal;
	PropVariantClear(&pv);
	return out;
}

QString takeCoString(LPWSTR s) {
	if (s == nullptr) return {};
	QString out = QString::fromWCharArray(s);
	CoTaskMemFree(s);
	return out;
}

struct ProcessInfo {
	QString path;
	QString description;
};

ProcessInfo processInfo(DWORD pid) {
	ProcessInfo info;
	HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
	if (h == nullptr) return info;
	wchar_t buf[MAX_PATH * 2];
	DWORD len = MAX_PATH * 2;
	if (QueryFullProcessImageNameW(h, 0, buf, &len)) info.path = QString::fromWCharArray(buf, static_cast<int>(len));
	CloseHandle(h);
	if (info.path.isEmpty()) return info;
	auto wpath = info.path.toStdWString();
	DWORD dummy = 0;
	DWORD size = GetFileVersionInfoSizeW(wpath.c_str(), &dummy);
	if (size == 0) return info;
	QByteArray data(static_cast<int>(size), 0);
	if (!GetFileVersionInfoW(wpath.c_str(), 0, size, data.data())) return info;
	struct Lang {
		WORD lang;
		WORD codepage;
	};
	Lang* langs = nullptr;
	UINT langLen = 0;
	if (VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&langs), &langLen) && langLen >= sizeof(Lang)) {
		wchar_t key[64];
		swprintf_s(key, L"\\StringFileInfo\\%04x%04x\\FileDescription", langs[0].lang, langs[0].codepage);
		wchar_t* desc = nullptr;
		UINT descLen = 0;
		if (VerQueryValueW(data.data(), key, reinterpret_cast<void**>(&desc), &descLen) && descLen > 1) {
			info.description = QString::fromWCharArray(desc).trimmed();
		}
	}
	return info;
}

QString resolveIndirect(const QString& s) {
	if (!s.startsWith('@')) return s;
	wchar_t out[512];
	auto in = s.toStdWString();
	if (SUCCEEDED(SHLoadIndirectString(in.c_str(), out, 512, nullptr))) return QString::fromWCharArray(out);
	return {};
}

// Minimal IUnknown for callback objects.
template <typename I>
class ComCallback: public I {
public:
	ULONG STDMETHODCALLTYPE AddRef() override { return ++this->mRef; }
	ULONG STDMETHODCALLTYPE Release() override {
		auto r = --this->mRef;
		if (r == 0) delete this;
		return r;
	}
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
		if (riid == __uuidof(IUnknown) || riid == __uuidof(I)) {
			*out = static_cast<I*>(this);
			this->AddRef();
			return S_OK;
		}
		*out = nullptr;
		return E_NOINTERFACE;
	}

protected:
	virtual ~ComCallback() = default;

private:
	std::atomic<ULONG> mRef {1};
};

// Undocumented IPolicyConfig (Windows 7 - 11): the only way to change the default device.
// Only SetDefaultEndpoint (vtable slot 13) is used; the other slots are placeholders.
MIDL_INTERFACE("f8679f50-850a-41cf-9c72-430f290290c8")
IPolicyConfig: public IUnknown {
public:
	virtual HRESULT STDMETHODCALLTYPE Unused1() = 0;
	virtual HRESULT STDMETHODCALLTYPE Unused2() = 0;
	virtual HRESULT STDMETHODCALLTYPE Unused3() = 0;
	virtual HRESULT STDMETHODCALLTYPE Unused4() = 0;
	virtual HRESULT STDMETHODCALLTYPE Unused5() = 0;
	virtual HRESULT STDMETHODCALLTYPE Unused6() = 0;
	virtual HRESULT STDMETHODCALLTYPE Unused7() = 0;
	virtual HRESULT STDMETHODCALLTYPE Unused8() = 0;
	virtual HRESULT STDMETHODCALLTYPE Unused9() = 0;
	virtual HRESULT STDMETHODCALLTYPE Unused10() = 0;
	virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR deviceId, ERole role) = 0;
};
const CLSID kClsidPolicyConfig = {0x870af99c, 0x171d, 0x4f9e, {0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9}};

class Backend;

class VolumeCallback: public ComCallback<IAudioEndpointVolumeCallback> {
public:
	VolumeCallback(Backend* b, QString key): mBackend(b), mKey(std::move(key)) {}
	HRESULT STDMETHODCALLTYPE OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA data) override;

private:
	Backend* mBackend;
	QString mKey;
};

class SessionEvents: public ComCallback<IAudioSessionEvents> {
public:
	SessionEvents(Backend* b, QString key, int channels): mBackend(b), mKey(std::move(key)), mChannels(channels) {}
	HRESULT STDMETHODCALLTYPE OnDisplayNameChanged(LPCWSTR, LPCGUID) override;
	HRESULT STDMETHODCALLTYPE OnIconPathChanged(LPCWSTR, LPCGUID) override { return S_OK; }
	HRESULT STDMETHODCALLTYPE OnSimpleVolumeChanged(float volume, BOOL muted, LPCGUID ctx) override;
	HRESULT STDMETHODCALLTYPE OnChannelVolumeChanged(DWORD, float*, DWORD, LPCGUID) override { return S_OK; }
	HRESULT STDMETHODCALLTYPE OnGroupingParamChanged(LPCGUID, LPCGUID) override { return S_OK; }
	HRESULT STDMETHODCALLTYPE OnStateChanged(AudioSessionState) override;
	HRESULT STDMETHODCALLTYPE OnSessionDisconnected(AudioSessionDisconnectReason) override;

private:
	Backend* mBackend;
	QString mKey;
	int mChannels;
};

class SessionNotify: public ComCallback<IAudioSessionNotification> {
public:
	explicit SessionNotify(Backend* b): mBackend(b) {}
	HRESULT STDMETHODCALLTYPE OnSessionCreated(IAudioSessionControl*) override;

private:
	Backend* mBackend;
};

class DeviceNotify: public ComCallback<IMMNotificationClient> {
public:
	explicit DeviceNotify(Backend* b): mBackend(b) {}
	HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override;
	HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override;
	HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override;
	HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow, ERole, LPCWSTR) override;
	HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }

private:
	Backend* mBackend;
};

struct Endpoint {
	ComPtr<IMMDevice> device;
	ComPtr<IAudioEndpointVolume> volume;
	ComPtr<VolumeCallback> volumeCb;
	ComPtr<IAudioSessionManager2> sessions;
	ComPtr<SessionNotify> sessionCb;
	EDataFlow flow = eRender;
	NodeSnapshot info;
	UINT channels = 2;
};

struct Session {
	ComPtr<IAudioSessionControl2> control;
	ComPtr<ISimpleAudioVolume> volume;
	ComPtr<SessionEvents> events;
	QString endpointKey;
	EDataFlow flow = eRender;
	DWORD pid = 0;
};

class Backend: public WasapiBackend {
public:
	explicit Backend(PipewireService* svc): mService(svc), mWorker("qmlhost-audio") {
		CoCreateGuid(&this->mContext);
	}

	bool init() {
		bool ok = false;
		this->mWorker.postBlocking([&] {
			auto hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&this->mEnumerator));
			if (FAILED(hr)) {
				qCWarning(logPw) << "pipewire: MMDeviceEnumerator unavailable" << Qt::hex << static_cast<quint32>(hr);
				return;
			}
			this->mDeviceCb.Attach(new DeviceNotify(this));
			this->mEnumerator->RegisterEndpointNotificationCallback(this->mDeviceCb.Get());
			this->mTimer = new QTimer(this->mWorker.context());
			this->mTimer->setSingleShot(true);
			this->mTimer->setInterval(40);
			QObject::connect(this->mTimer, &QTimer::timeout, this->mWorker.context(), [this] {
				this->rescan();
				this->mService->postSnapshot(this->build());
			});
			ok = true;
		});
		this->mWorker.setShutdown([this] { this->shutdown(); });
		return ok;
	}

	AudioSnapshot snapshotBlocking() override {
		AudioSnapshot s;
		this->mWorker.postBlocking([&] {
			this->rescan();
			s = this->build();
		});
		return s;
	}

	void setVolume(const QString& key, float volume, const QList<float>& volumes) override {
		this->mWorker.post([this, key, volume, volumes] {
			if (auto it = this->mEndpoints.find(key); it != this->mEndpoints.end()) {
				if (!volumes.isEmpty() && static_cast<UINT>(volumes.size()) == it->channels) {
					for (UINT i = 0; i < it->channels; i++) it->volume->SetChannelVolumeLevelScalar(i, volumes[static_cast<qsizetype>(i)], &this->mContext);
				} else {
					it->volume->SetMasterVolumeLevelScalar(volume, &this->mContext);
				}
			} else if (auto si = this->mSessions.find(key); si != this->mSessions.end()) {
				si->volume->SetMasterVolume(volume, &this->mContext);
			}
		});
	}

	void setMute(const QString& key, bool muted) override {
		this->mWorker.post([this, key, muted] {
			if (auto it = this->mEndpoints.find(key); it != this->mEndpoints.end()) it->volume->SetMute(muted, &this->mContext);
			else if (auto si = this->mSessions.find(key); si != this->mSessions.end()) si->volume->SetMute(muted, &this->mContext);
		});
	}

	void setDefault(const QString& key) override {
		this->mWorker.post([key] {
			ComPtr<IPolicyConfig> policy;
			auto hr = CoCreateInstance(kClsidPolicyConfig, nullptr, CLSCTX_ALL, __uuidof(IPolicyConfig), reinterpret_cast<void**>(policy.GetAddressOf()));
			if (FAILED(hr) || !policy) {
				qCWarning(logPw) << "pipewire: cannot change the default device (IPolicyConfig unavailable)";
				return;
			}
			auto id = key.toStdWString();
			for (auto role: {eConsole, eMultimedia, eCommunications}) {
				hr = policy->SetDefaultEndpoint(id.c_str(), role);
				if (FAILED(hr)) {
					qCWarning(logPw) << "pipewire: SetDefaultEndpoint failed" << Qt::hex << static_cast<quint32>(hr);
					return;
				}
			}
		});
	}

	// From COM callback threads.
	void scheduleRescan() {
		this->mWorker.post([this] {
			if (this->mTimer && !this->mTimer->isActive()) this->mTimer->start();
		});
	}
	[[nodiscard]] bool isOwnContext(LPCGUID ctx) const { return ctx != nullptr && IsEqualGUID(*ctx, this->mContext); }
	void volumeChanged(const QString& key, bool muted, float volume, const QList<float>& volumes) {
		this->mService->postVolume(key, muted, volume, volumes);
	}

private:
	void openEndpoint(IMMDevice* device, const QString& key) {
		Endpoint ep;
		ep.device = device;
		ComPtr<IMMEndpoint> mep;
		if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&mep)))) mep->GetDataFlow(&ep.flow);
		ComPtr<IPropertyStore> store;
		QString friendly;
		QString desc;
		QString adapter;
		UINT formFactor = 10; // UnknownFormFactor
		if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &store))) {
			friendly = propString(store.Get(), PKEY_Device_FriendlyName);
			desc = propString(store.Get(), PKEY_Device_DeviceDesc);
			adapter = propString(store.Get(), PKEY_DeviceInterface_FriendlyName);
			formFactor = propUInt(store.Get(), PKEY_AudioEndpoint_FormFactor, 10);
		}
		if (SUCCEEDED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(ep.volume.GetAddressOf())))) {
			ep.volume->GetChannelCount(&ep.channels);
			ep.volumeCb.Attach(new VolumeCallback(this, key));
			ep.volume->RegisterControlChangeNotify(ep.volumeCb.Get());
		}
		if (SUCCEEDED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(ep.sessions.GetAddressOf())))) {
			ep.sessionCb.Attach(new SessionNotify(this));
			ep.sessions->RegisterSessionNotification(ep.sessionCb.Get());
		}
		bool sink = ep.flow == eRender;
		QString icon = sink ? "audio-speakers" : "audio-input-microphone";
		if (formFactor == 3) icon = "audio-headphones";              // Headphones
		else if (formFactor == 5) icon = "audio-headset";            // Headset
		else if (formFactor == 2) icon = "audio-card";               // LineLevel
		else if (formFactor == 8) icon = "video-display";            // DigitalAudioDisplayDevice
		auto& n = ep.info;
		n.key = key;
		n.name = key;
		n.description = friendly.isEmpty() ? desc : friendly;
		n.nickname = desc;
		n.isSink = sink;
		n.type = sink ? kAudioSink : kAudioSource;
		n.properties = {
		    {"node.name", key},
		    {"node.description", n.description},
		    {"node.nick", desc},
		    {"media.class", sink ? "Audio/Sink" : "Audio/Source"},
		    {"device.icon-name", icon},
		    {"device.description", adapter},
		    {"device.api", "wasapi"},
		};
		n.channels = channelLayout(ep.channels);
		this->mEndpoints.insert(key, ep);
	}

	static void closeEndpoint(Endpoint& ep) {
		if (ep.volume && ep.volumeCb) ep.volume->UnregisterControlChangeNotify(ep.volumeCb.Get());
		if (ep.sessions && ep.sessionCb) ep.sessions->UnregisterSessionNotification(ep.sessionCb.Get());
	}

	static void closeSession(Session& s) {
		if (s.control && s.events) s.control->UnregisterAudioSessionNotification(s.events.Get());
	}

	void rescan() {
		if (!this->mEnumerator) return;
		// Endpoints.
		QSet<QString> seen;
		ComPtr<IMMDeviceCollection> coll;
		if (SUCCEEDED(this->mEnumerator->EnumAudioEndpoints(eAll, DEVICE_STATE_ACTIVE, &coll))) {
			UINT count = 0;
			coll->GetCount(&count);
			for (UINT i = 0; i < count; i++) {
				ComPtr<IMMDevice> dev;
				if (FAILED(coll->Item(i, &dev))) continue;
				LPWSTR id = nullptr;
				if (FAILED(dev->GetId(&id))) continue;
				auto key = takeCoString(id);
				seen.insert(key);
				if (!this->mEndpoints.contains(key)) this->openEndpoint(dev.Get(), key);
			}
		}
		for (auto it = this->mEndpoints.begin(); it != this->mEndpoints.end();) {
			if (seen.contains(it.key())) {
				++it;
				continue;
			}
			closeEndpoint(*it);
			it = this->mEndpoints.erase(it);
		}

		// Sessions of every endpoint.
		QSet<QString> seenSessions;
		for (auto it = this->mEndpoints.begin(); it != this->mEndpoints.end(); ++it) {
			if (!it->sessions) continue;
			ComPtr<IAudioSessionEnumerator> en;
			if (FAILED(it->sessions->GetSessionEnumerator(&en))) continue;
			int count = 0;
			en->GetCount(&count);
			for (int i = 0; i < count; i++) {
				ComPtr<IAudioSessionControl> ctl;
				if (FAILED(en->GetSession(i, &ctl))) continue;
				ComPtr<IAudioSessionControl2> ctl2;
				if (FAILED(ctl.As(&ctl2))) continue;
				if (ctl2->IsSystemSoundsSession() == S_OK) continue;
				AudioSessionState state = AudioSessionStateExpired;
				ctl2->GetState(&state);
				if (state == AudioSessionStateExpired) continue;
				LPWSTR inst = nullptr;
				if (FAILED(ctl2->GetSessionInstanceIdentifier(&inst))) continue;
				auto key = "session:" + takeCoString(inst);
				seenSessions.insert(key);
				if (this->mSessions.contains(key)) continue;
				Session s;
				s.control = ctl2;
				s.endpointKey = it.key();
				s.flow = it->flow;
				ctl2->GetProcessId(&s.pid);
				if (FAILED(ctl2.As(&s.volume))) continue;
				s.events.Attach(new SessionEvents(this, key, static_cast<int>(it->channels)));
				ctl2->RegisterAudioSessionNotification(s.events.Get());
				this->mSessions.insert(key, s);
			}
		}
		for (auto it = this->mSessions.begin(); it != this->mSessions.end();) {
			if (seenSessions.contains(it.key())) {
				++it;
				continue;
			}
			closeSession(*it);
			it = this->mSessions.erase(it);
		}
	}

	AudioSnapshot build() {
		AudioSnapshot s;
		for (auto it = this->mEndpoints.begin(); it != this->mEndpoints.end(); ++it) {
			auto n = it->info;
			if (it->volume) {
				BOOL muted = FALSE;
				float master = 0;
				it->volume->GetMute(&muted);
				it->volume->GetMasterVolumeLevelScalar(&master);
				n.muted = muted != FALSE;
				n.volume = master;
				for (UINT c = 0; c < it->channels; c++) {
					float v = master;
					it->volume->GetChannelVolumeLevelScalar(c, &v);
					n.volumes.append(v);
				}
			}
			while (n.volumes.size() < n.channels.size()) n.volumes.append(n.volume);
			n.volumes.resize(n.channels.size());
			s.nodes.append(n);
		}
		for (auto it = this->mSessions.begin(); it != this->mSessions.end(); ++it) {
			NodeSnapshot n;
			n.key = it.key();
			n.isStream = true;
			n.isSink = it->flow == eRender;
			n.type = n.isSink ? kAudioOutStream : kAudioInStream;
			n.endpointKey = it->endpointKey;
			AudioSessionState state = AudioSessionStateInactive;
			it->control->GetState(&state);
			n.active = state == AudioSessionStateActive;
			LPWSTR dn = nullptr;
			QString display;
			if (SUCCEEDED(it->control->GetDisplayName(&dn))) display = resolveIndirect(takeCoString(dn));
			auto proc = this->mProcCache.contains(it->pid) ? this->mProcCache.value(it->pid) : processInfo(it->pid);
			this->mProcCache.insert(it->pid, proc);
			auto exe = QFileInfo(proc.path).fileName();
			auto base = QFileInfo(proc.path).completeBaseName();
			auto appName = !display.isEmpty() ? display : !proc.description.isEmpty() ? proc.description : base;
			if (appName.isEmpty()) appName = QString("Process %1").arg(it->pid);
			n.name = base.isEmpty() ? appName : base;
			n.description = appName;
			n.properties = {
			    {"node.name", n.name},
			    {"media.class", n.isSink ? "Stream/Output/Audio" : "Stream/Input/Audio"},
			    {"application.name", appName},
			    {"application.process.id", static_cast<int>(it->pid)},
			    {"application.process.binary", exe},
			    {"application.icon-name", base.toLower()},
			};
			if (!display.isEmpty()) n.properties.insert("media.name", display);
			BOOL muted = FALSE;
			float vol = 1;
			it->volume->GetMute(&muted);
			it->volume->GetMasterVolume(&vol);
			n.muted = muted != FALSE;
			n.volume = vol;
			auto ep = this->mEndpoints.find(it->endpointKey);
			n.channels = ep != this->mEndpoints.end() ? ep->info.channels : channelLayout(2);
			for (qsizetype c = 0; c < n.channels.size(); c++) n.volumes.append(vol);
			s.nodes.append(n);
		}
		for (auto [flow, slot]: {std::pair {eRender, &s.defaultSink}, std::pair {eCapture, &s.defaultSource}}) {
			ComPtr<IMMDevice> dev;
			if (SUCCEEDED(this->mEnumerator->GetDefaultAudioEndpoint(flow, eMultimedia, &dev))) {
				LPWSTR id = nullptr;
				if (SUCCEEDED(dev->GetId(&id))) *slot = takeCoString(id);
			}
		}
		if (this->mProcCache.size() > 256) this->mProcCache.clear();
		return s;
	}

	void shutdown() {
		for (auto& s: this->mSessions) closeSession(s);
		for (auto& e: this->mEndpoints) closeEndpoint(e);
		this->mSessions.clear();
		this->mEndpoints.clear();
		if (this->mEnumerator && this->mDeviceCb) this->mEnumerator->UnregisterEndpointNotificationCallback(this->mDeviceCb.Get());
		this->mDeviceCb.Reset();
		this->mEnumerator.Reset();
		delete this->mTimer;
		this->mTimer = nullptr;
	}

	PipewireService* mService;
	winsvc::ServiceWorker mWorker;
	GUID mContext {};
	ComPtr<IMMDeviceEnumerator> mEnumerator;
	ComPtr<DeviceNotify> mDeviceCb;
	QHash<QString, Endpoint> mEndpoints;
	QHash<QString, Session> mSessions;
	QHash<DWORD, ProcessInfo> mProcCache;
	QTimer* mTimer = nullptr;
};

HRESULT VolumeCallback::OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA data) {
	if (data == nullptr || this->mBackend->isOwnContext(&data->guidEventContext)) return S_OK;
	QList<float> vols;
	for (UINT i = 0; i < data->nChannels; i++) vols.append(data->afChannelVolumes[i]);
	this->mBackend->volumeChanged(this->mKey, data->bMuted != FALSE, data->fMasterVolume, vols);
	return S_OK;
}

HRESULT SessionEvents::OnDisplayNameChanged(LPCWSTR, LPCGUID) {
	this->mBackend->scheduleRescan();
	return S_OK;
}
HRESULT SessionEvents::OnSimpleVolumeChanged(float volume, BOOL muted, LPCGUID ctx) {
	if (this->mBackend->isOwnContext(ctx)) return S_OK;
	QList<float> vols;
	for (int i = 0; i < this->mChannels; i++) vols.append(volume);
	this->mBackend->volumeChanged(this->mKey, muted != FALSE, volume, vols);
	return S_OK;
}
HRESULT SessionEvents::OnStateChanged(AudioSessionState) {
	this->mBackend->scheduleRescan();
	return S_OK;
}
HRESULT SessionEvents::OnSessionDisconnected(AudioSessionDisconnectReason) {
	this->mBackend->scheduleRescan();
	return S_OK;
}
HRESULT SessionNotify::OnSessionCreated(IAudioSessionControl*) {
	this->mBackend->scheduleRescan();
	return S_OK;
}
HRESULT DeviceNotify::OnDeviceStateChanged(LPCWSTR, DWORD) {
	this->mBackend->scheduleRescan();
	return S_OK;
}
HRESULT DeviceNotify::OnDeviceAdded(LPCWSTR) {
	this->mBackend->scheduleRescan();
	return S_OK;
}
HRESULT DeviceNotify::OnDeviceRemoved(LPCWSTR) {
	this->mBackend->scheduleRescan();
	return S_OK;
}
HRESULT DeviceNotify::OnDefaultDeviceChanged(EDataFlow, ERole role, LPCWSTR) {
	if (role == eMultimedia) this->mBackend->scheduleRescan();
	return S_OK;
}

} // namespace

WasapiBackend* WasapiBackend::create(PipewireService* service) {
	auto* b = new Backend(service); // NOLINT: process lifetime
	if (!b->init()) return nullptr; // leaked on purpose: its worker may still be referenced
	return b;
}

} // namespace qmlhost::pipewire
