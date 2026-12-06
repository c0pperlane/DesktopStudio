// Windows virtual desktops as Hyprland workspaces.
//
// Public API: IVirtualDesktopManager (window -> desktop GUID).
// Undocumented API (twinui.pcshell, reached through CLSID_ImmersiveShell's IServiceProvider):
// IVirtualDesktopManagerInternal (enumeration, current desktop, switching, moving views),
// IApplicationViewCollection (HWND -> view) and IVirtualDesktopNotificationService (events).
// The interface IIDs change between Windows builds; every candidate set is verified at runtime
// with QueryService/QueryInterface (a wrong IID fails cleanly with E_NOINTERFACE), guarded by the
// build number (>= 22621). Unknown builds fall back to a single workspace.
//
// Only vtable slots that are identical in the 22H2/23H2 and 24H2+ layouts are used:
//   manager: GetCount(3) MoveViewToDesktop(4) GetCurrentDesktop(6) GetDesktops(7) SwitchDesktop(9)
//   desktop: GetId(4) GetName(5)
// The notification sink treats every method as "something changed" and never reads arguments, so
// a reordered notification vtable cannot be misinterpreted (x64 has one caller-cleans convention).
#include "workspaces.hpp"

#include <atomic>

#include <qcoreapplication.h>
#include <qobject.h>
#include <qtimer.h>

#include <objbase.h>
#include <objectarray.h>
#include <servprov.h>
#include <shobjidl.h>
#include <winstring.h>

#include "common.hpp"

namespace qmlhost::desktop {

namespace {

// {C2F03A33-21F5-47FA-B4BB-156362A2F239}
const CLSID kClsidImmersiveShell = {0xC2F03A33, 0x21F5, 0x47FA, {0xB4, 0xBB, 0x15, 0x63, 0x62, 0xA2, 0xF2, 0x39}};
// {C5E0CDCA-7B6E-41B2-9FC4-D93975CC467B}
const CLSID kClsidVDManagerInternal = {0xC5E0CDCA, 0x7B6E, 0x41B2, {0x9F, 0xC4, 0xD9, 0x39, 0x75, 0xCC, 0x46, 0x7B}};
// {A501FDEC-4A09-464C-AE4E-1B9C21B84918}
const CLSID kClsidVDNotificationService = {0xA501FDEC, 0x4A09, 0x464C, {0xAE, 0x4E, 0x1B, 0x9C, 0x21, 0xB8, 0x49, 0x18}};
// IVirtualDesktopNotificationService {0CD45E71-D927-4F15-8B0A-8FEF525337BF}
const IID kIidNotificationService = {0x0CD45E71, 0xD927, 0x4F15, {0x8B, 0x0A, 0x8F, 0xEF, 0x52, 0x53, 0x37, 0xBF}};
// IApplicationViewCollection {1841C6D7-4F9D-42C0-AF41-8747538F10E5}
const IID kIidViewCollection = {0x1841C6D7, 0x4F9D, 0x42C0, {0xAF, 0x41, 0x87, 0x47, 0x53, 0x8F, 0x10, 0xE5}};
// IVirtualDesktop {3F07F4BE-B107-441A-AF0F-39D82529072C} (22621.2215+ and 24H2+)
const IID kIidVirtualDesktop = {0x3F07F4BE, 0xB107, 0x441A, {0xAF, 0x0F, 0x39, 0xD8, 0x25, 0x29, 0x07, 0x2C}};
// CLSID_VirtualDesktopPinnedApps {B5A399E7-1C87-46B8-88E9-FC5747B171BD}
const CLSID kClsidVDPinnedApps = {0xB5A399E7, 0x1C87, 0x46B8, {0x88, 0xE9, 0xFC, 0x57, 0x47, 0xB1, 0x71, 0xBD}};
// IID_IVirtualDesktopPinnedApps {4CE81583-1E4C-4632-A621-07A53543148F}
const IID kIidVDPinnedApps = {0x4CE81583, 0x1E4C, 0x4632, {0xA6, 0x21, 0x07, 0xA5, 0x35, 0x43, 0x14, 0x8F}};

struct IidSet {
	const char* label;
	unsigned long minBuild;
	IID manager;
	IID notification;
};

const IidSet kIidSets[] = {
    {"Windows 11 24H2/25H2/26H1 (26100+)", 26100,
     // IVirtualDesktopManagerInternal {53F5CA0B-158F-4124-900C-057158060B27}
     {0x53F5CA0B, 0x158F, 0x4124, {0x90, 0x0C, 0x05, 0x71, 0x58, 0x06, 0x0B, 0x27}},
     // IVirtualDesktopNotification {B9E5E94D-233E-49AB-AF5C-2B4541C3AADE}
     {0xB9E5E94D, 0x233E, 0x49AB, {0xAF, 0x5C, 0x2B, 0x45, 0x41, 0xC3, 0xAA, 0xDE}}},
    {"Windows 11 22H2/23H2 (22621+)", 22621,
     // {A3175F2D-239C-4BD2-8AA0-EEBA8B0B138E}
     {0xA3175F2D, 0x239C, 0x4BD2, {0x8A, 0xA0, 0xEE, 0xBA, 0x8B, 0x0B, 0x13, 0x8E}},
     // {B287FA1C-7771-471A-A2DF-9B6B21F0D675}
     {0xB287FA1C, 0x7771, 0x471A, {0xA2, 0xDF, 0x9B, 0x6B, 0x21, 0xF0, 0xD6, 0x75}}},
};

struct IVDesktop: public IUnknown {
	virtual HRESULT STDMETHODCALLTYPE IsViewVisible(IUnknown* view, BOOL* visible) = 0;
	virtual HRESULT STDMETHODCALLTYPE GetId(GUID* id) = 0;
	virtual HRESULT STDMETHODCALLTYPE GetName(HSTRING* name) = 0;
};

struct IVDManagerInternal: public IUnknown {
	virtual HRESULT STDMETHODCALLTYPE GetCount(UINT* count) = 0;
	virtual HRESULT STDMETHODCALLTYPE MoveViewToDesktop(IUnknown* view, IVDesktop* desktop) = 0;
	virtual HRESULT STDMETHODCALLTYPE CanViewMoveDesktops(IUnknown* view, BOOL* can) = 0;
	virtual HRESULT STDMETHODCALLTYPE GetCurrentDesktop(IVDesktop** desktop) = 0;
	virtual HRESULT STDMETHODCALLTYPE GetDesktops(IObjectArray** desktops) = 0;
	virtual HRESULT STDMETHODCALLTYPE GetAdjacentDesktop(IVDesktop* from, int direction, IVDesktop** desktop) = 0;
	virtual HRESULT STDMETHODCALLTYPE SwitchDesktop(IVDesktop* desktop) = 0;
};

struct IAppViewCollection: public IUnknown {
	virtual HRESULT STDMETHODCALLTYPE GetViews(IObjectArray** views) = 0;
	virtual HRESULT STDMETHODCALLTYPE GetViewsByZOrder(IObjectArray** views) = 0;
	virtual HRESULT STDMETHODCALLTYPE GetViewsByAppUserModelId(PCWSTR id, IObjectArray** views) = 0;
	virtual HRESULT STDMETHODCALLTYPE GetViewForHwnd(HWND hwnd, IUnknown** view) = 0;
};

struct IVDNotificationService: public IUnknown {
	virtual HRESULT STDMETHODCALLTYPE Register(IUnknown* notification, DWORD* cookie) = 0;
	virtual HRESULT STDMETHODCALLTYPE Unregister(DWORD cookie) = 0;
};

struct IVDPinnedApps: public IUnknown {
	virtual HRESULT STDMETHODCALLTYPE IsAppIdPinned(PCWSTR appId, BOOL* isPinned) = 0;
	virtual HRESULT STDMETHODCALLTYPE PinAppID(PCWSTR appId) = 0;
	virtual HRESULT STDMETHODCALLTYPE UnpinAppID(PCWSTR appId) = 0;
	virtual HRESULT STDMETHODCALLTYPE IsViewPinned(IUnknown* applicationView, BOOL* isPinned) = 0;
	virtual HRESULT STDMETHODCALLTYPE PinView(IUnknown* applicationView) = 0;
	virtual HRESULT STDMETHODCALLTYPE UnpinView(IUnknown* applicationView) = 0;
};

template <typename T>
void release(T*& p) {
	if (p) p->Release();
	p = nullptr;
}

QByteArray guidKey(const GUID& g) {
	wchar_t buf[64];
	StringFromGUID2(g, buf, 64);
	return QString::fromWCharArray(buf).toLatin1();
}

QString hstringText(HSTRING s) {
	if (!s) return {};
	UINT32 len = 0;
	const wchar_t* raw = WindowsGetStringRawBuffer(s, &len);
	return QString::fromWCharArray(raw, static_cast<int>(len));
}

// ---- notification sink (manual vtable, see file header) ------------------------------
struct NotifySink {
	const void* const* vtbl;
	std::atomic<ULONG> refs {1};
	IID iid {};
	std::function<void()> changed; // thread-safe trampoline into the GUI thread
};

HRESULT STDMETHODCALLTYPE sinkQueryInterface(NotifySink* self, REFIID riid, void** out) {
	if (!out) return E_POINTER;
	if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, self->iid)) {
		*out = self;
		self->refs++;
		return S_OK;
	}
	*out = nullptr;
	return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE sinkAddRef(NotifySink* self) { return ++self->refs; }
ULONG STDMETHODCALLTYPE sinkRelease(NotifySink* self) {
	auto left = --self->refs;
	if (left == 0) delete self;
	return left;
}
HRESULT STDMETHODCALLTYPE sinkEvent(NotifySink* self) {
	if (self->changed) self->changed();
	return S_OK;
}

#define QMLHOST_SINK_EVENT reinterpret_cast<const void*>(&sinkEvent)
const void* const kSinkVtbl[] = {
    reinterpret_cast<const void*>(&sinkQueryInterface), reinterpret_cast<const void*>(&sinkAddRef),
    reinterpret_cast<const void*>(&sinkRelease),
    // 24H2 has 11 notification methods, 23H2 10; extra slots are never called.
    QMLHOST_SINK_EVENT, QMLHOST_SINK_EVENT, QMLHOST_SINK_EVENT, QMLHOST_SINK_EVENT, QMLHOST_SINK_EVENT,
    QMLHOST_SINK_EVENT, QMLHOST_SINK_EVENT, QMLHOST_SINK_EVENT, QMLHOST_SINK_EVENT, QMLHOST_SINK_EVENT,
    QMLHOST_SINK_EVENT, QMLHOST_SINK_EVENT, QMLHOST_SINK_EVENT, QMLHOST_SINK_EVENT, QMLHOST_SINK_EVENT,
    QMLHOST_SINK_EVENT};
#undef QMLHOST_SINK_EVENT

// ---- backends ----------------------------------------------------------------------------
class SingleWorkspaceBackend: public WorkspaceBackend {
public:
	explicit SingleWorkspaceBackend(QString why): why(std::move(why)) {}
	[[nodiscard]] QString kind() const override { return "single"; }
	[[nodiscard]] QString status() const override { return "single workspace (" + this->why + ")"; }
	QList<WorkspaceInfo> workspaces() override { return {WorkspaceInfo {1, "1", "single"}}; }
	int current() override { return 1; }
	int windowWorkspace(HWND /*hwnd*/) override { return 1; }
	bool switchTo(int id) override { return id == 1; }
	bool moveWindow(HWND /*hwnd*/, int id) override { return id == 1; }

private:
	QString why;
};

class VirtualDesktopBackend: public WorkspaceBackend {
public:
	~VirtualDesktopBackend() override { this->shutdown(); }

	bool init(QString* why) {
		auto hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
		this->comInit = SUCCEEDED(hr); // S_FALSE counts; RPC_E_CHANGED_MODE (MTA) is fine too

		auto build = windowsBuild();
		if (build < 22621) {
			*why = QString("Windows build %1 predates the supported virtual desktop interfaces").arg(build);
			return false;
		}
		hr = CoCreateInstance(CLSID_VirtualDesktopManager, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&this->pub));
		if (FAILED(hr)) {
			*why = QString("IVirtualDesktopManager unavailable (0x%1)").arg(static_cast<quint32>(hr), 8, 16, QChar('0'));
			return false;
		}
		hr = CoCreateInstance(kClsidImmersiveShell, nullptr, CLSCTX_LOCAL_SERVER, IID_IServiceProvider,
		                      reinterpret_cast<void**>(&this->shell));
		if (FAILED(hr)) {
			*why = QString("ImmersiveShell unavailable (0x%1; is Explorer running?)").arg(static_cast<quint32>(hr), 8, 16, QChar('0'));
			return false;
		}
		for (const auto& set: kIidSets) {
			if (build < set.minBuild) continue;
			IVDManagerInternal* m = nullptr;
			if (FAILED(this->shell->QueryService(kClsidVDManagerInternal, set.manager, reinterpret_cast<void**>(&m))) || !m)
				continue;
			// Verify the layout: GetCount and GetDesktops must agree and yield IVirtualDesktop objects.
			UINT count = 0;
			IObjectArray* arr = nullptr;
			UINT arrCount = 0;
			IVDesktop* first = nullptr;
			bool ok = SUCCEEDED(m->GetCount(&count)) && SUCCEEDED(m->GetDesktops(&arr)) && arr &&
			          SUCCEEDED(arr->GetCount(&arrCount)) && arrCount == count && count >= 1 &&
			          SUCCEEDED(arr->GetAt(0, kIidVirtualDesktop, reinterpret_cast<void**>(&first))) && first;
			release(first);
			release(arr);
			if (!ok) {
				m->Release();
				continue;
			}
			this->manager = m;
			this->set = &set;
			break;
		}
		if (!this->manager) {
			*why = QString("virtual desktop interfaces unknown on build %1").arg(build);
			return false;
		}
		this->shell->QueryService(kIidViewCollection, kIidViewCollection, reinterpret_cast<void**>(&this->views));
		this->shell->QueryService(kClsidVDPinnedApps, kIidVDPinnedApps, reinterpret_cast<void**>(&this->pinnedApps));

		// Events: register a sink; fall back to polling when that is refused.
		this->relay = new QObject();
		auto* relayPtr = this->relay;
		auto* self = this;
		auto trampoline = [relayPtr, self] {
			QMetaObject::invokeMethod(relayPtr, [self] { self->scheduleChanged(); }, Qt::QueuedConnection);
		};
		if (SUCCEEDED(this->shell->QueryService(kClsidVDNotificationService, kIidNotificationService,
		                                        reinterpret_cast<void**>(&this->notifyService))) &&
		    this->notifyService) {
			auto* sink = new NotifySink {kSinkVtbl};
			sink->iid = this->set->notification;
			sink->changed = trampoline;
			if (SUCCEEDED(this->notifyService->Register(reinterpret_cast<IUnknown*>(sink), &this->cookie)) && this->cookie) {
				this->sink = sink;
			} else {
				sinkRelease(sink);
				this->cookie = 0;
			}
		}
		this->debounce = new QTimer(this->relay);
		this->debounce->setSingleShot(true);
		this->debounce->setInterval(40);
		QObject::connect(this->debounce, &QTimer::timeout, this->relay, [self] {
			if (self->onChanged) self->onChanged();
		});
		if (!this->sink) {
			// Poll the current desktop and the count instead.
			this->poll = new QTimer(this->relay);
			this->poll->setInterval(750);
			QObject::connect(this->poll, &QTimer::timeout, this->relay, [self] { self->pollOnce(); });
			this->poll->start();
		}
		if (QCoreApplication::instance()) {
			onShutdown(this->relay, [self] {
				self->unregister();
			});
		}
		this->statusText = QString("virtual desktops via %1 interfaces, %2").arg(this->set->label)
		                       .arg(this->sink ? "change notifications" : "polling (notification sink refused)");
		*why = this->statusText;
		return true;
	}

	[[nodiscard]] QString kind() const override { return "virtual-desktops"; }
	[[nodiscard]] QString status() const override { return this->statusText; }

	QList<WorkspaceInfo> workspaces() override {
		QList<WorkspaceInfo> out;
		IObjectArray* arr = nullptr;
		if (FAILED(this->manager->GetDesktops(&arr)) || !arr) return this->cached;
		UINT n = 0;
		arr->GetCount(&n);
		for (UINT i = 0; i < n; i++) {
			IVDesktop* d = nullptr;
			if (FAILED(arr->GetAt(i, kIidVirtualDesktop, reinterpret_cast<void**>(&d))) || !d) continue;
			GUID id {};
			d->GetId(&id);
			HSTRING name = nullptr;
			QString text;
			if (SUCCEEDED(d->GetName(&name))) text = hstringText(name);
			if (name) WindowsDeleteString(name);
			d->Release();
			WorkspaceInfo w;
			w.id = static_cast<int>(i) + 1;
			w.name = text.trimmed().isEmpty() ? QString::number(w.id) : text;
			w.key = guidKey(id);
			out.append(w);
		}
		arr->Release();
		this->cached = out;
		return out;
	}

	int current() override {
		auto key = this->currentKey();
		if (this->cached.isEmpty()) this->workspaces();
		for (const auto& w: this->cached)
			if (w.key == key) return w.id;
		this->workspaces();
		for (const auto& w: this->cached)
			if (w.key == key) return w.id;
		return 1;
	}

	int windowWorkspace(HWND hwnd) override {
		GUID id {};
		if (FAILED(this->pub->GetWindowDesktopId(hwnd, &id))) return kWorkspaceQueryFailed;
		if (IsEqualGUID(id, GUID_NULL)) {
			if (this->pinnedApps && this->views) {
				IUnknown* view = nullptr;
				if (SUCCEEDED(this->views->GetViewForHwnd(hwnd, &view)) && view) {
					BOOL pinned = FALSE;
					bool okPin = SUCCEEDED(this->pinnedApps->IsViewPinned(view, &pinned)) && pinned;
					view->Release();
					if (okPin) return kWorkspacePinned;
				}
			}
			return 0;
		}
		auto key = guidKey(id);
		if (this->cached.isEmpty()) this->workspaces();
		for (const auto& w: this->cached)
			if (w.key == key) return w.id;
		// Refresh once in case a virtual desktop was just created.
		this->workspaces();
		for (const auto& w: this->cached)
			if (w.key == key) return w.id;
		return kWorkspacePinned; // pinned windows / apps report a desktop GUID that is not in the list
	}

	bool pinWindow(HWND hwnd) override {
		if (!this->pinnedApps || !this->views || !hwnd || !IsWindow(hwnd)) return false;
		IUnknown* view = nullptr;
		if (FAILED(this->views->GetViewForHwnd(hwnd, &view)) || !view) return false;
		BOOL already = FALSE;
		bool ok = (SUCCEEDED(this->pinnedApps->IsViewPinned(view, &already)) && already)
		       || SUCCEEDED(this->pinnedApps->PinView(view));
		view->Release();
		return ok;
	}

	bool moveWindowToCurrentDesktop(HWND hwnd) override {
		if (!hwnd || !IsWindow(hwnd)) return false;
		IVDesktop* cur = nullptr;
		if (FAILED(this->manager->GetCurrentDesktop(&cur)) || !cur) return false;
		GUID curId {};
		cur->GetId(&curId);
		bool ok = SUCCEEDED(this->pub->MoveWindowToDesktop(hwnd, curId));
		if (this->views) {
			IUnknown* view = nullptr;
			if (SUCCEEDED(this->views->GetViewForHwnd(hwnd, &view)) && view) {
				ok = SUCCEEDED(this->manager->MoveViewToDesktop(view, cur)) || ok;
				view->Release();
			}
		}
		cur->Release();
		return ok;
	}

	bool switchTo(int id) override {
		auto* d = this->desktopAt(id);
		if (!d) return false;
		auto ok = SUCCEEDED(this->manager->SwitchDesktop(d));
		d->Release();
		return ok;
	}

	bool moveWindow(HWND hwnd, int id) override {
		if (!this->views) return false;
		auto* d = this->desktopAt(id);
		if (!d) return false;
		IUnknown* view = nullptr;
		bool ok = false;
		if (SUCCEEDED(this->views->GetViewForHwnd(hwnd, &view)) && view) {
			ok = SUCCEEDED(this->manager->MoveViewToDesktop(view, d));
			view->Release();
		}
		d->Release();
		return ok;
	}

	bool createWorkspace() override {
		// IVirtualDesktopManagerInternal::CreateDesktop is slot 11 only in the 24H2+ layout
		// (after SwitchDesktopAndMoveForegroundView); other layouts are not called.
		if (!this->set || this->set->minBuild < 26100) return false;
		UINT before = 0;
		if (FAILED(this->manager->GetCount(&before))) return false;
		using CreateFn = HRESULT(STDMETHODCALLTYPE*)(IVDManagerInternal*, IVDesktop**);
		auto fn = reinterpret_cast<CreateFn>((*reinterpret_cast<void***>(this->manager))[11]);
		IVDesktop* d = nullptr;
		auto hr = fn(this->manager, &d);
		if (d) d->Release();
		UINT after = 0;
		bool ok = SUCCEEDED(hr) && SUCCEEDED(this->manager->GetCount(&after)) && after == before + 1;
		if (ok) this->workspaces();
		return ok;
	}

private:
	QByteArray currentKey() {
		IVDesktop* d = nullptr;
		if (FAILED(this->manager->GetCurrentDesktop(&d)) || !d) return {};
		GUID id {};
		d->GetId(&id);
		d->Release();
		return guidKey(id);
	}

	IVDesktop* desktopAt(int id) {
		IObjectArray* arr = nullptr;
		if (id < 1 || FAILED(this->manager->GetDesktops(&arr)) || !arr) return nullptr;
		IVDesktop* d = nullptr;
		UINT n = 0;
		arr->GetCount(&n);
		if (static_cast<UINT>(id) <= n) arr->GetAt(id - 1, kIidVirtualDesktop, reinterpret_cast<void**>(&d));
		arr->Release();
		return d;
	}

	void scheduleChanged() {
		if (this->debounce) this->debounce->start();
	}

	void pollOnce() {
		UINT n = 0;
		this->manager->GetCount(&n);
		auto key = this->currentKey();
		if (n != this->lastCount || key != this->lastKey) {
			this->lastCount = n;
			this->lastKey = key;
			this->scheduleChanged();
		}
	}

	void unregister() {
		if (this->notifyService && this->cookie) this->notifyService->Unregister(this->cookie);
		this->cookie = 0;
		if (this->sink) {
			this->sink->changed = nullptr;
			sinkRelease(this->sink);
			this->sink = nullptr;
		}
	}

	void shutdown() {
		this->unregister();
		delete this->relay;
		this->relay = nullptr;
		release(this->notifyService);
		release(this->pinnedApps);
		release(this->views);
		release(this->manager);
		release(this->shell);
		release(this->pub);
	}

	bool comInit = false;
	const IidSet* set = nullptr;
	IVirtualDesktopManager* pub = nullptr;
	IServiceProvider* shell = nullptr;
	IVDManagerInternal* manager = nullptr;
	IAppViewCollection* views = nullptr;
	IVDPinnedApps* pinnedApps = nullptr;
	IVDNotificationService* notifyService = nullptr;
	NotifySink* sink = nullptr;
	DWORD cookie = 0;
	QObject* relay = nullptr;
	QTimer* debounce = nullptr;
	QTimer* poll = nullptr;
	UINT lastCount = 0;
	QByteArray lastKey;
	QList<WorkspaceInfo> cached;
	QString statusText;
};

} // namespace

std::unique_ptr<WorkspaceBackend> createWorkspaceBackend(QString* why) {
	QString reason;
	if (qEnvironmentVariable("QMLHOST_WORKSPACES") != "single") {
		auto vd = std::make_unique<VirtualDesktopBackend>();
		if (vd->init(&reason)) {
			if (why) *why = reason;
			return vd;
		}
	} else {
		reason = "QMLHOST_WORKSPACES=single";
	}
	// Future: komorebi (`komorebic state`) / GlazeWM IPC backends slot in here.
	auto single = std::make_unique<SingleWorkspaceBackend>(reason);
	if (why) *why = single->status();
	return single;
}

} // namespace qmlhost::desktop
