#pragma once
// Screen / window capture for ScreencopyView (Windows.Graphics.Capture, with GDI fallbacks).
//
//   Windows.Graphics.Capture: GraphicsCaptureItem from IGraphicsCaptureItemInterop
//     (CreateForMonitor / CreateForWindow), a free-threaded Direct3D11CaptureFramePool, the
//     yellow border off (GraphicsCaptureAccess::RequestAccessAsync(Borderless) once, then
//     IsBorderRequired = false; older Windows keep the border), IsCursorCaptureEnabled =
//     paintCursor.
//   CPU frames: the frame is copied to a staging texture and mapped into a QImage (any Qt
//     scene graph backend). GPU frames (Stream with a Qt D3D11 device): the frame pool uses
//     Qt's own device and the render thread copies the latest frame into a texture that is
//     wrapped as a BGRA8 QRhiTexture (createFrom) for the scene graph (no CPU round trip).
//   Fallbacks when Graphics Capture is unavailable or fails: BitBlt of the monitor (plus the
//     cursor when asked) and PrintWindow(PW_RENDERFULLCONTENT) for windows.
// Windows marked WDA_EXCLUDEFROMCAPTURE (the lock surfaces) never appear in any of these.

#include <functional>
#include <memory>

#include <qimage.h>
#include <qsize.h>
#include <qstring.h>

namespace qmlhost::wayland::capture {

struct Target {
	quintptr monitor = 0; // HMONITOR
	quintptr window = 0;  // HWND
	[[nodiscard]] bool valid() const { return monitor != 0 || window != 0; }
};

// One frame, synchronously (call from a worker thread or the GUI thread; never blocks on a
// message loop). `via` (optional) gets "wgc", "bitblt" or "printwindow".
QImage captureOnce(const Target& target, bool cursor, int timeoutMs = 1500, QString* via = nullptr);

// Live capture. CPU mode: `onImage` runs on a capture thread with each new frame.
// GPU mode (d3d11Device = Qt's ID3D11Device*): `onFrameReady` runs on a capture thread; the
// render thread then calls acquireTexture() with Qt's immediate context.
class Stream {
public:
	virtual ~Stream() = default;
	// Copies the newest frame into an internal texture on `device` (render thread) and returns
	// it (ID3D11Texture2D*, owned by the stream) with its size; nullptr when nothing new.
	virtual void* acquireTexture(void* d3d11Context, QSize* size) = 0;
	[[nodiscard]] virtual bool gpu() const = 0;
};

std::unique_ptr<Stream> startStream(const Target& target, bool cursor, void* d3d11Device,
                                    std::function<void(QImage)> onImage, std::function<void()> onFrameReady);

// Deterministic stand-in for --render --fake-data (gradient, soft shapes, grid).
QImage testImage(QSize size, int seed);

} // namespace qmlhost::wayland::capture
