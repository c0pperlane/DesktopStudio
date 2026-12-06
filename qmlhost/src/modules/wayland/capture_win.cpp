// Screen / window capture for ScreencopyView (see capture_win.hpp).
// The only C++/WinRT translation unit of the Wayland module.
#include "capture_win.hpp"

#include <atomic>
#include <cmath>
#include <mutex>

#include <windows.h>
// windows.h first
#include <d3d11_4.h>
#include <dxgi1_2.h>
#include <inspectable.h>
#include <Windows.Graphics.Capture.Interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>

#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Metadata.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Graphics.h>
#include <winrt/Windows.Security.Authorization.AppCapabilityAccess.h>

#include <qloggingcategory.h>
#include <qpainter.h>
#include <qpainterpath.h>

Q_LOGGING_CATEGORY(logCapture, "qmlhost.screencopy", QtInfoMsg);

namespace qmlhost::wayland::capture {

namespace {

namespace wgc = winrt::Windows::Graphics::Capture;
namespace wd3d = winrt::Windows::Graphics::DirectX::Direct3D11;
using winrt::Windows::Graphics::DirectX::DirectXPixelFormat;

void ensureMta() {
	try {
		winrt::init_apartment(winrt::apartment_type::multi_threaded);
	} catch (...) { // already initialised: Qt's GUI thread is STA (OleInitialize); WGC is free-threaded anyway
	}
}

// ---- shared CPU-path device ---------------------------------------------------------------------
struct Device {
	winrt::com_ptr<ID3D11Device> d3d;
	winrt::com_ptr<ID3D11DeviceContext> context;
	wd3d::IDirect3DDevice winrt {nullptr};
	std::mutex contextMutex; // the immediate context is not thread-safe
};

wd3d::IDirect3DDevice wrapDevice(ID3D11Device* d3d) {
	winrt::com_ptr<IDXGIDevice> dxgi;
	winrt::check_hresult(d3d->QueryInterface(IID_PPV_ARGS(dxgi.put())));
	winrt::com_ptr<IInspectable> inspectable;
	winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgi.get(), inspectable.put()));
	return inspectable.as<wd3d::IDirect3DDevice>();
}

void protectMultithread(ID3D11Device* d3d) {
	winrt::com_ptr<ID3D11DeviceContext> ctx;
	d3d->GetImmediateContext(ctx.put());
	if (auto mt = ctx.try_as<ID3D11Multithread>()) mt->SetMultithreadProtected(TRUE);
}

Device* sharedDevice() {
	static std::once_flag once;
	static Device* device = nullptr; // NOLINT: lives for the process
	std::call_once(once, [] {
		auto* d = new Device();
		UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
		D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1};
		auto hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, 3, D3D11_SDK_VERSION,
		                            d->d3d.put(), nullptr, d->context.put());
		if (FAILED(hr)) {
			hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels, 3, D3D11_SDK_VERSION,
			                       d->d3d.put(), nullptr, d->context.put());
		}
		if (FAILED(hr)) {
			qCInfo(logCapture) << "D3D11CreateDevice failed" << Qt::hex << static_cast<quint32>(hr);
			delete d;
			return;
		}
		protectMultithread(d->d3d.get());
		try {
			d->winrt = wrapDevice(d->d3d.get());
		} catch (const winrt::hresult_error& e) {
			qCInfo(logCapture) << "CreateDirect3D11DeviceFromDXGIDevice failed" << Qt::hex << static_cast<quint32>(e.code());
			delete d;
			return;
		}
		device = d;
	});
	return device;
}

bool wgcSupported() {
	static const bool supported = [] {
		ensureMta();
		try {
			return wgc::GraphicsCaptureSession::IsSupported();
		} catch (...) {
			return false;
		}
	}();
	return supported;
}

// Borderless capture (Windows 11): ask once; unpackaged apps are normally allowed silently.
void requestBorderless() {
	static std::once_flag once;
	std::call_once(once, [] {
		try {
			if (winrt::Windows::Foundation::Metadata::ApiInformation::IsTypePresent(L"Windows.Graphics.Capture.GraphicsCaptureAccess")) {
				auto status = wgc::GraphicsCaptureAccess::RequestAccessAsync(wgc::GraphicsCaptureAccessKind::Borderless).get();
				qCInfo(logCapture) << "borderless capture access" << static_cast<int>(status);
			}
		} catch (const winrt::hresult_error& e) {
			qCInfo(logCapture) << "borderless capture access request failed" << Qt::hex << static_cast<quint32>(e.code());
		}
	});
}

wgc::GraphicsCaptureItem createItem(const Target& t) {
	auto interop = winrt::get_activation_factory<wgc::GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
	wgc::GraphicsCaptureItem item {nullptr};
	if (t.window) {
		winrt::check_hresult(interop->CreateForWindow(reinterpret_cast<HWND>(t.window), winrt::guid_of<wgc::GraphicsCaptureItem>(),
		                                              winrt::put_abi(item)));
	} else {
		winrt::check_hresult(interop->CreateForMonitor(reinterpret_cast<HMONITOR>(t.monitor), winrt::guid_of<wgc::GraphicsCaptureItem>(),
		                                               winrt::put_abi(item)));
	}
	return item;
}

void configureSession(const wgc::GraphicsCaptureSession& session, bool cursor) {
	try {
		session.IsCursorCaptureEnabled(cursor);
	} catch (...) {
	}
	try {
		session.IsBorderRequired(false);
	} catch (...) { // Windows 10: the border stays
	}
}

winrt::com_ptr<ID3D11Texture2D> frameTexture(const wgc::Direct3D11CaptureFrame& frame) {
	auto access = frame.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
	winrt::com_ptr<ID3D11Texture2D> tex;
	winrt::check_hresult(access->GetInterface(IID_PPV_ARGS(tex.put())));
	return tex;
}

QImage readback(Device* dev, ID3D11Texture2D* tex, QSize content, bool opaque) {
	D3D11_TEXTURE2D_DESC desc {};
	tex->GetDesc(&desc);
	auto w = std::min<int>(content.width() > 0 ? content.width() : desc.Width, static_cast<int>(desc.Width));
	auto h = std::min<int>(content.height() > 0 ? content.height() : desc.Height, static_cast<int>(desc.Height));
	if (w <= 0 || h <= 0) return {};
	desc.Usage = D3D11_USAGE_STAGING;
	desc.BindFlags = 0;
	desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	desc.MiscFlags = 0;
	desc.MipLevels = 1;
	desc.ArraySize = 1;
	winrt::com_ptr<ID3D11Texture2D> staging;
	if (FAILED(dev->d3d->CreateTexture2D(&desc, nullptr, staging.put()))) return {};
	std::lock_guard lock(dev->contextMutex);
	dev->context->CopyResource(staging.get(), tex);
	D3D11_MAPPED_SUBRESOURCE mapped {};
	if (FAILED(dev->context->Map(staging.get(), 0, D3D11_MAP_READ, 0, &mapped))) return {};
	QImage img(w, h, opaque ? QImage::Format_RGB32 : QImage::Format_ARGB32_Premultiplied);
	for (int y = 0; y < h; y++) {
		const auto* src = static_cast<const uchar*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch;
		if (!opaque) {
			memcpy(img.scanLine(y), src, static_cast<size_t>(w) * 4);
			continue;
		}
		// RGB32 must be 0xffRRGGBB. Window frames keep the window's alpha, which is 0 for
		// GDI-drawn windows (most Win32 apps): uploaded as is, the preview was transparent.
		const auto* in = reinterpret_cast<const quint32*>(src);
		auto* out = reinterpret_cast<quint32*>(img.scanLine(y));
		for (int x = 0; x < w; x++) out[x] = in[x] | 0xff000000u;
	}
	dev->context->Unmap(staging.get(), 0);
	return img;
}

// ---- GDI fallbacks ---------------------------------------------------------------------------------
QImage fromBitmap(HDC dc, HBITMAP bmp, int w, int h, bool opaque) {
	BITMAPINFO bi {};
	bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	bi.bmiHeader.biWidth = w;
	bi.bmiHeader.biHeight = -h;
	bi.bmiHeader.biPlanes = 1;
	bi.bmiHeader.biBitCount = 32;
	bi.bmiHeader.biCompression = BI_RGB;
	QImage img(w, h, QImage::Format_ARGB32);
	if (!GetDIBits(dc, bmp, 0, static_cast<UINT>(h), img.bits(), &bi, DIB_RGB_COLORS)) return {};
	if (opaque) return img.convertToFormat(QImage::Format_RGB32);
	return img;
}

QImage bitbltMonitor(HMONITOR mon, bool cursor) {
	MONITORINFO mi {sizeof(mi)};
	if (!GetMonitorInfoW(mon, &mi)) return {};
	auto r = mi.rcMonitor;
	int w = r.right - r.left;
	int h = r.bottom - r.top;
	auto* screen = GetDC(nullptr);
	auto* mem = CreateCompatibleDC(screen);
	auto* bmp = CreateCompatibleBitmap(screen, w, h);
	auto* old = SelectObject(mem, bmp);
	BitBlt(mem, 0, 0, w, h, screen, r.left, r.top, SRCCOPY | CAPTUREBLT);
	if (cursor) {
		CURSORINFO ci {sizeof(ci)};
		if (GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING)) {
			ICONINFO ii {};
			if (GetIconInfo(ci.hCursor, &ii)) {
				DrawIconEx(mem, ci.ptScreenPos.x - r.left - static_cast<int>(ii.xHotspot), ci.ptScreenPos.y - r.top - static_cast<int>(ii.yHotspot),
				           ci.hCursor, 0, 0, 0, nullptr, DI_NORMAL);
				if (ii.hbmMask) DeleteObject(ii.hbmMask);
				if (ii.hbmColor) DeleteObject(ii.hbmColor);
			}
		}
	}
	SelectObject(mem, old);
	auto img = fromBitmap(mem, bmp, w, h, true);
	DeleteObject(bmp);
	DeleteDC(mem);
	ReleaseDC(nullptr, screen);
	return img;
}

QImage printWindow(HWND hwnd) {
	RECT r {};
	if (!GetWindowRect(hwnd, &r)) return {};
	int w = r.right - r.left;
	int h = r.bottom - r.top;
	if (w <= 0 || h <= 0) return {};
	auto* screen = GetDC(nullptr);
	auto* mem = CreateCompatibleDC(screen);
	auto* bmp = CreateCompatibleBitmap(screen, w, h);
	auto* old = SelectObject(mem, bmp);
	auto ok = PrintWindow(hwnd, mem, PW_RENDERFULLCONTENT);
	SelectObject(mem, old);
	QImage img = ok ? fromBitmap(mem, bmp, w, h, true) : QImage();
	DeleteObject(bmp);
	DeleteDC(mem);
	ReleaseDC(nullptr, screen);
	return img;
}

QImage fallback(const Target& t, bool cursor, QString* via) {
	if (t.window) {
		if (via) *via = "printwindow";
		return printWindow(reinterpret_cast<HWND>(t.window));
	}
	if (via) *via = "bitblt";
	return bitbltMonitor(reinterpret_cast<HMONITOR>(t.monitor), cursor);
}

// ---- live stream ----------------------------------------------------------------------------------
// State shared with the free-threaded FrameArrived handler (kept alive by it, so a callback that
// races with the stream's destruction never touches freed memory).
struct StreamState {
	std::function<void(QImage)> onImage;
	std::function<void()> onReady;
	wd3d::IDirect3DDevice device {nullptr};
	winrt::Windows::Graphics::SizeInt32 size {};
	winrt::com_ptr<ID3D11Device> qtDevice;
	wgc::Direct3D11CaptureFrame latest {nullptr};
	std::mutex mutex;
	bool closing = false;
	bool opaque = true;
};

void onStreamFrame(const std::shared_ptr<StreamState>& st, const wgc::Direct3D11CaptureFramePool& sender) {
	std::lock_guard lock(st->mutex);
	if (st->closing) return;
	try {
		auto frame = sender.TryGetNextFrame();
		if (!frame) return;
		auto content = frame.ContentSize();
		if (content.Width != st->size.Width || content.Height != st->size.Height) {
			// Window resized: recreate the buffers (the next frame has the new size).
			st->size = content;
			sender.Recreate(st->device, DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, content);
		}
		if (st->qtDevice) {
			st->latest = frame;
			if (st->onReady) st->onReady();
			return;
		}
		auto* dev = sharedDevice();
		if (!dev) return;
		auto img = readback(dev, frameTexture(frame).get(), QSize(content.Width, content.Height), st->opaque);
		if (!img.isNull() && st->onImage) st->onImage(std::move(img));
	} catch (const winrt::hresult_error& e) {
		qCInfo(logCapture) << "capture frame failed" << Qt::hex << static_cast<quint32>(e.code());
	}
}

class WgcStream: public Stream {
public:
	WgcStream(const Target& t, bool cursor, ID3D11Device* qtDevice, std::function<void(QImage)> onImage, std::function<void()> onReady) {
		ensureMta();
		requestBorderless();
		auto st = std::make_shared<StreamState>();
		st->onImage = std::move(onImage);
		st->onReady = std::move(onReady);
		st->opaque = true; // previews are shown opaque (see readback)
		this->item = createItem(t);
		if (qtDevice) {
			st->qtDevice.copy_from(qtDevice);
			protectMultithread(qtDevice);
			st->device = wrapDevice(qtDevice);
		} else {
			auto* dev = sharedDevice();
			if (!dev) throw winrt::hresult_error(E_FAIL);
			st->device = dev->winrt;
		}
		st->size = this->item.Size();
		this->pool = wgc::Direct3D11CaptureFramePool::CreateFreeThreaded(st->device, DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, st->size);
		this->session = this->pool.CreateCaptureSession(this->item);
		configureSession(this->session, cursor);
		this->token = this->pool.FrameArrived([st](const wgc::Direct3D11CaptureFramePool& sender, const auto&) { onStreamFrame(st, sender); });
		this->state = st;
		this->session.StartCapture();
	}

	~WgcStream() override {
		{
			std::lock_guard lock(this->state->mutex);
			this->state->closing = true;
			this->state->latest = nullptr;
		}
		try {
			this->pool.FrameArrived(this->token);
			this->session.Close();
			this->pool.Close();
		} catch (...) {
		}
	}

	[[nodiscard]] bool gpu() const override { return this->state->qtDevice != nullptr; }

	void* acquireTexture(void* d3d11Context, QSize* outSize) override {
		auto& st = *this->state;
		if (!st.qtDevice) return nullptr;
		std::lock_guard lock(st.mutex);
		auto frame = st.latest;
		st.latest = nullptr;
		if (!frame) return nullptr;
		try {
			auto tex = frameTexture(frame);
			auto content = frame.ContentSize();
			D3D11_TEXTURE2D_DESC desc {};
			tex->GetDesc(&desc);
			UINT w = std::min<UINT>(static_cast<UINT>(content.Width), desc.Width);
			UINT h = std::min<UINT>(static_cast<UINT>(content.Height), desc.Height);
			if (w == 0 || h == 0) return nullptr;
			if (!this->texture || this->texSize != QSize(static_cast<int>(w), static_cast<int>(h))) {
				D3D11_TEXTURE2D_DESC td {};
				td.Width = w;
				td.Height = h;
				td.MipLevels = 1;
				td.ArraySize = 1;
				td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
				td.SampleDesc.Count = 1;
				td.Usage = D3D11_USAGE_DEFAULT;
				td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
				this->texture = nullptr;
				if (FAILED(st.qtDevice->CreateTexture2D(&td, nullptr, this->texture.put()))) return nullptr;
				this->texSize = QSize(static_cast<int>(w), static_cast<int>(h));
			}
			D3D11_BOX box {0, 0, 0, w, h, 1};
			static_cast<ID3D11DeviceContext*>(d3d11Context)->CopySubresourceRegion(this->texture.get(), 0, 0, 0, 0, tex.get(), 0, &box);
			*outSize = this->texSize;
			return this->texture.get();
		} catch (...) {
			return nullptr;
		}
	}

private:
	std::shared_ptr<StreamState> state;
	wgc::GraphicsCaptureItem item {nullptr};
	wgc::Direct3D11CaptureFramePool pool {nullptr};
	wgc::GraphicsCaptureSession session {nullptr};
	winrt::event_token token {};
	winrt::com_ptr<ID3D11Texture2D> texture;
	QSize texSize;
};

// GDI polling stream (Graphics Capture unavailable): ~10 fps.
class PollStream: public Stream {
public:
	PollStream(const Target& t, bool cursor, std::function<void(QImage)> onImage): target(t), cursor(cursor), onImage(std::move(onImage)) {
		this->thread = CreateThread(nullptr, 0, &PollStream::run, this, 0, nullptr);
	}
	~PollStream() override {
		this->stop = true;
		if (this->thread) {
			WaitForSingleObject(this->thread, 2000);
			CloseHandle(this->thread);
		}
	}
	[[nodiscard]] bool gpu() const override { return false; }
	void* acquireTexture(void*, QSize*) override { return nullptr; }

private:
	static DWORD WINAPI run(LPVOID p) {
		auto* self = static_cast<PollStream*>(p);
		while (!self->stop) {
			auto img = fallback(self->target, self->cursor, nullptr);
			if (!img.isNull() && self->onImage) self->onImage(std::move(img));
			for (int i = 0; i < 10 && !self->stop; i++) Sleep(10);
		}
		return 0;
	}
	Target target;
	bool cursor;
	std::function<void(QImage)> onImage;
	std::atomic<bool> stop {false};
	HANDLE thread = nullptr;
};

} // namespace

QImage captureOnce(const Target& target, bool cursor, int timeoutMs, QString* via) {
	if (!target.valid()) return {};
	if (wgcSupported() && sharedDevice()) {
		struct State {
			std::mutex mutex;
			QImage image;
			HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
			~State() { CloseHandle(event); }
		};
		auto state = std::make_shared<State>();
		try {
			ensureMta();
			requestBorderless();
			auto* dev = sharedDevice();
			auto item = createItem(target);
			auto size = item.Size();
			auto pool = wgc::Direct3D11CaptureFramePool::CreateFreeThreaded(dev->winrt, DirectXPixelFormat::B8G8R8A8UIntNormalized, 1, size);
			auto session = pool.CreateCaptureSession(item);
			configureSession(session, cursor);
			bool opaque = true; // see readback
			auto token = pool.FrameArrived([state, dev, opaque](const wgc::Direct3D11CaptureFramePool& sender, const auto&) {
				std::lock_guard lock(state->mutex);
				if (!state->image.isNull()) return;
				try {
					auto frame = sender.TryGetNextFrame();
					if (!frame) return;
					auto content = frame.ContentSize();
					state->image = readback(dev, frameTexture(frame).get(), QSize(content.Width, content.Height), opaque);
				} catch (...) {
				}
				SetEvent(state->event);
			});
			session.StartCapture();
			WaitForSingleObject(state->event, static_cast<DWORD>(timeoutMs));
			pool.FrameArrived(token);
			session.Close();
			pool.Close();
			std::lock_guard lock(state->mutex);
			if (!state->image.isNull()) {
				if (via) *via = "wgc";
				return state->image;
			}
			qCInfo(logCapture) << "Graphics Capture returned no frame; using the GDI fallback";
		} catch (const winrt::hresult_error& e) {
			qCInfo(logCapture) << "Graphics Capture failed" << Qt::hex << static_cast<quint32>(e.code()) << "; using the GDI fallback";
		}
	}
	return fallback(target, cursor, via);
}

std::unique_ptr<Stream> startStream(const Target& target, bool cursor, void* d3d11Device,
                                    std::function<void(QImage)> onImage, std::function<void()> onFrameReady) {
	if (!target.valid()) return nullptr;
	if (wgcSupported()) {
		try {
			return std::make_unique<WgcStream>(target, cursor, static_cast<ID3D11Device*>(d3d11Device), onImage, onFrameReady);
		} catch (const winrt::hresult_error& e) {
			qCInfo(logCapture) << "Graphics Capture stream failed" << Qt::hex << static_cast<quint32>(e.code());
			if (d3d11Device) {
				try { // retry on the CPU path
					return std::make_unique<WgcStream>(target, cursor, nullptr, onImage, onFrameReady);
				} catch (...) {
				}
			}
		}
	}
	return std::make_unique<PollStream>(target, cursor, onImage);
}

QImage testImage(QSize size, int seed) {
	if (size.isEmpty()) size = QSize(1920, 1080);
	QImage img(size, QImage::Format_RGB32);
	QPainter p(&img);
	p.setRenderHint(QPainter::Antialiasing);
	QLinearGradient bg(0, 0, size.width(), size.height());
	bg.setColorAt(0, QColor::fromHsv((200 + seed * 37) % 360, 160, 90));
	bg.setColorAt(1, QColor::fromHsv((280 + seed * 37) % 360, 140, 40));
	p.fillRect(img.rect(), bg);
	// Soft shapes: something for the blur to work on.
	const QColor colors[] = {QColor(255, 120, 90), QColor(90, 200, 255), QColor(255, 220, 110), QColor(150, 255, 160)};
	for (int i = 0; i < 4; i++) {
		double cx = size.width() * (0.2 + 0.2 * i);
		double cy = size.height() * (0.35 + 0.25 * std::sin(i * 1.7 + seed));
		double r = size.height() * (0.12 + 0.03 * i);
		QRadialGradient g(cx, cy, r);
		g.setColorAt(0, colors[i]);
		auto edge = colors[i];
		edge.setAlpha(0);
		g.setColorAt(1, edge);
		p.setPen(Qt::NoPen);
		p.setBrush(g);
		p.drawEllipse(QPointF(cx, cy), r, r);
	}
	// A fake window and a taskbar.
	p.setBrush(QColor(30, 30, 40, 220));
	p.drawRoundedRect(QRectF(size.width() * 0.12, size.height() * 0.15, size.width() * 0.4, size.height() * 0.45), 12, 12);
	p.setBrush(QColor(245, 245, 250, 230));
	p.drawRoundedRect(QRectF(size.width() * 0.55, size.height() * 0.25, size.width() * 0.3, size.height() * 0.4), 12, 12);
	p.setBrush(QColor(20, 20, 26, 235));
	p.drawRect(QRectF(0, size.height() - 48, size.width(), 48));
	p.setPen(QColor(255, 255, 255, 30));
	for (int x = 0; x < size.width(); x += 64) p.drawLine(x, 0, x, size.height());
	return img;
}

} // namespace qmlhost::wayland::capture
