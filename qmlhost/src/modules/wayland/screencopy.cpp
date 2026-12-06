#include "screencopy.hpp"

#include <atomic>
#include <mutex>

#include <qhash.h>
#include <qloggingcategory.h>
#include <qtimer.h>

#include <windows.h>

#include <qcoreapplication.h>
#include <qguiapplication.h>
#include <qqmlinfo.h>
#include <qquickwindow.h>
#include <qrunnable.h>
#include <qscreen.h>
#include <qsgimagenode.h>
#include <qsgsimplerectnode.h>
#include <qsgrendererinterface.h>
#include <qsgsimpletexturenode.h>
#include <qsgtexture_platform.h>
#include <rhi/qrhi.h>
#include <qthreadpool.h>
#include <QtGui/qscreen_platform.h>

#include "capture_win.hpp"
#include "core/qmlscreen.hpp"
#include "modules/desktop/common.hpp"
#include "modules/support/sessionlock.hpp"
#include "modules/support/idlestate.hpp"
#include "modules/support/stubhost.hpp"
#include "toplevel.hpp"

namespace qmlhost::wayland {

// Frames from capture threads reach the GUI thread through this (the view pointer is only
// dereferenced on the GUI thread).
struct ScreencopyView::Sink {
	QPointer<ScreencopyView> view;
	int generation = 0;
	std::mutex mutex;
	QImage latest;
	bool posted = false;

	void deliver(QImage img) {
		{
			std::lock_guard lock(this->mutex);
			this->latest = std::move(img);
			if (this->posted) return;
			this->posted = true;
		}
		post();
	}

	void post() {
		auto* app = QCoreApplication::instance();
		if (!app) return;
		// `self` keeps the sink alive until the GUI thread ran.
		QMetaObject::invokeMethod(app, [self = this->shared()]() {
			QImage img;
			{
				std::lock_guard lock(self->mutex);
				img = std::move(self->latest);
				self->latest = QImage();
				self->posted = false;
			}
			if (self->view && self->view->generation == self->generation && !img.isNull()) self->view->setFrame(img);
		}, Qt::QueuedConnection);
	}

	// The capture came back unusable (Windows locked, black or failed): the GUI thread retries.
	void unusable(QImage img, bool locked) {
		auto* app = QCoreApplication::instance();
		if (!app) return;
		QMetaObject::invokeMethod(app, [self = this->shared(), img = std::move(img), locked]() {
			if (self && self->view && self->view->generation == self->generation) self->view->captureUnusable(img, locked);
		}, Qt::QueuedConnection);
	}

	void frameReady() {
		auto* app = QCoreApplication::instance();
		if (!app) return;
		QMetaObject::invokeMethod(app, [self = this->shared()]() {
			if (self->view && self->view->generation == self->generation) {
				self->view->setHasContent(true);
				self->view->setFlag(QQuickItem::ItemHasContents);
				// Idle governor hook: a live view nobody can see does not re-render its window
				// (the next frame after it is shown again updates it).
				if (self->view->hasContent() && !idle::itemShown(self->view)) return;
				self->view->update();
			}
		}, Qt::QueuedConnection);
	}

	std::weak_ptr<Sink> weak;
	[[nodiscard]] std::shared_ptr<Sink> shared() const { return this->weak.lock(); }
};

namespace {

Q_LOGGING_CATEGORY(logScreencopyView, "qmlhost.screencopy", QtInfoMsg);

// The input desktop is not "Default": Windows' lock screen, UAC or Ctrl+Alt+Del is up, and a
// screen capture now is black (or shows nothing of the desktop).
bool windowsInputLocked() {
	auto* desk = ::OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
	if (desk == nullptr) return true;
	wchar_t name[64] = {};
	DWORD needed = 0;
	bool locked = false;
	if (::GetUserObjectInformationW(desk, UOI_NAME, name, sizeof(name), &needed)) locked = _wcsicmp(name, L"Default") != 0;
	::CloseDesktop(desk);
	return locked;
}

std::mutex gFrameMutex;                    // NOLINT
QHash<quintptr, QImage> gLastMonitorFrame; // NOLINT: last good one-shot monitor frame
std::atomic<int> gUnusableLogs {0};        // NOLINT

// Keeps the GPU stream (and so its texture) alive as long as the node shows it.
// Window frames from Graphics Capture keep the window's own alpha, and GDI-drawn windows (most
// Win32 apps) have alpha 0 everywhere: drawn as an opaque texture into Qt's alpha window (or a
// ClippingRectangle layer) the preview came out fully transparent, the "empty dark preview".
// GPU window frames are therefore blended (premultiplied) over an opaque black backing, which
// gives the right colours with alpha 1 for both GDI and DirectX windows; CPU frames get their
// alpha forced in the readback (capture_win.cpp).
class StreamNode: public QSGNode {
public:
	StreamNode() {
		this->backing = new QSGSimpleRectNode(QRectF(), Qt::black);
		this->appendChildNode(this->backing);
		this->tex = new QSGSimpleTextureNode();
		this->tex->setOwnsTexture(true);
		this->tex->setFiltering(QSGTexture::Linear);
		this->appendChildNode(this->tex);
	}
	QSGSimpleRectNode* backing = nullptr;
	QSGSimpleTextureNode* tex = nullptr;
	std::shared_ptr<capture::Stream> stream;
	void* nativeTexture = nullptr;
};

quintptr monitorOf(QScreen* screen) {
	if (screen == nullptr) return 0;
	if (auto* ws = screen->nativeInterface<QNativeInterface::QWindowsScreen>()) {
		if (auto* mon = ws->handle()) return reinterpret_cast<quintptr>(mon);
	}
	const auto g = screen->geometry();
	const qreal dpr = screen->devicePixelRatio();
	const QPoint c = g.topLeft() + QPoint(qRound(g.width() * dpr / 2.0), qRound(g.height() * dpr / 2.0));
	return reinterpret_cast<quintptr>(MonitorFromPoint(POINT {c.x(), c.y()}, MONITOR_DEFAULTTONEAREST));
}

} // namespace

ScreencopyView::ScreencopyView(QQuickItem* parent): QQuickItem(parent) {}

ScreencopyView::~ScreencopyView() {
	this->generation++;
	if (this->sink) this->sink->view = nullptr;
}

bool ScreencopyView::resolveTarget(capture::Target* target, QSize* size) const {
	QObject* src = this->mCaptureSource;
	if (src == nullptr) return false;
	if (auto* screen = qobject_cast<QuickshellScreenInfo*>(src)) {
		*size = QSize(screen->width(), screen->height());
		if (screen->screen && !stubConfig().renderMode) {
			*size = screen->screen->geometry().size() * screen->screen->devicePixelRatio();
			target->monitor = monitorOf(screen->screen);
		}
		if (stubConfig().renderMode && screen->screen) target->monitor = monitorOf(screen->screen);
		return true;
	}
	// HyprlandToplevel and similar wrappers expose the Wayland toplevel as `wayland`.
	auto* outer = src;
	if (auto* inner = qvariant_cast<QObject*>(src->property("wayland")); inner && inner != src) src = inner;
	if (auto* top = qobject_cast<Toplevel*>(src)) {
		target->window = static_cast<quintptr>(top->dsHwnd());
	} else if (auto v = src->property("dsHwnd"); v.isValid()) {
		target->window = static_cast<quintptr>(v.toULongLong());
	} else if (auto v = src->property("_dsHwnd"); v.isValid()) {
		target->window = static_cast<quintptr>(v.toULongLong());
	} else if (auto a = outer->property("address"); a.isValid() && a.canConvert<QString>() && outer->metaObject()->indexOfProperty("lastIpcObject") >= 0) {
		// A HyprlandToplevel passed directly (its address is the HWND in hex).
		target->window = desktop::parseAddress(a.toString());
		if (target->window == 0) return false;
	} else {
		return false;
	}
	// --render: window captures can be pointed at one test window the caller owns
	// (QMLHOST_RENDER_CAPTURE_HWND), so a render shows a real live preview without ever
	// capturing the user's windows. Fake-data toplevels have no real HWND.
	if (stubConfig().renderMode) {
		auto redirect = qEnvironmentVariable("QMLHOST_RENDER_CAPTURE_HWND");
		target->window = redirect.isEmpty() ? (stubConfig().fakeData ? 0 : target->window) : desktop::parseAddress(redirect);
		if (target->window == 0) {
			*size = QSize(1280, 800);
			return true; // test image
		}
	}
	RECT r {};
	if (target->window && GetWindowRect(reinterpret_cast<HWND>(target->window), &r)) *size = QSize(r.right - r.left, r.bottom - r.top);
	else *size = QSize(800, 600);
	return true;
}

void ScreencopyView::setCaptureSource(QObject* captureSource) {
	if (captureSource == this->mCaptureSource) return;
	auto hadContext = this->active;
	if (this->mCaptureSource) QObject::disconnect(this->mCaptureSource, &QObject::destroyed, this, &ScreencopyView::onCaptureSourceDestroyed);
	this->destroyContext(false);
	this->mCaptureSource = captureSource;
	if (captureSource) {
		QObject::connect(captureSource, &QObject::destroyed, this, &ScreencopyView::onCaptureSourceDestroyed);
		if (this->completed) this->createContext();
	}
	if (!this->active && hadContext) this->update();
	emit this->captureSourceChanged();
}

void ScreencopyView::onCaptureSourceDestroyed() {
	this->mCaptureSource = nullptr;
	this->destroyContext();
}

void ScreencopyView::setPaintCursors(bool paintCursors) {
	if (paintCursors == this->mPaintCursors) return;
	this->mPaintCursors = paintCursors;
	if (this->completed && this->active) this->createContext();
	emit this->paintCursorsChanged();
}

void ScreencopyView::setLive(bool live) {
	if (live == this->mLive) return;
	this->mLive = live;
	if (this->completed && this->active) {
		if (live) this->startLive();
		else this->stream.reset(); // keep the last frame
	}
	emit this->liveChanged();
}

void ScreencopyView::setConstraintSize(QSizeF size) {
	if (size == this->mConstraintSize) return;
	this->mConstraintSize = size;
	this->updateImplicitSize();
	emit this->constraintSizeChanged();
}

void ScreencopyView::updateImplicitSize() {
	auto constraint = this->mConstraintSize;
	auto size = this->mSourceSize.toSizeF();
	// An unset QSizeF is (-1, -1): only positive constraints count.
	if (constraint.width() > 0 && constraint.height() > 0) {
		size.scale(constraint.width(), constraint.height(), Qt::KeepAspectRatio);
	} else if (constraint.width() > 0 && size.width() > 0) {
		size = QSizeF(constraint.width(), size.height() * constraint.width() / size.width());
	} else if (constraint.height() > 0 && size.height() > 0) {
		size = QSizeF(size.width() * constraint.height() / size.height(), constraint.height());
	}
	this->setImplicitSize(size.width(), size.height());
}

void ScreencopyView::setSourceSize(QSize size) {
	if (size == this->mSourceSize) return;
	this->mSourceSize = size;
	this->updateImplicitSize();
	emit this->sourceSizeChanged();
}

void ScreencopyView::setHasContent(bool has) {
	if (has == this->mHasContent) return;
	this->mHasContent = has;
	emit this->hasContentChanged();
}

void ScreencopyView::createContext() {
	this->destroyContext(false);
	this->lockedTries = 0;
	this->otherTries = 0;
	capture::Target target;
	QSize size;
	if (!this->resolveTarget(&target, &size)) {
		qmlWarning(this) << "Capture source set to non captureable object.";
		return;
	}
	this->active = true;
	this->mWindowTarget = target.window != 0;
	this->generation++;
	this->sink = std::make_shared<Sink>();
	this->sink->weak = this->sink;
	this->sink->view = this;
	this->sink->generation = this->generation;

	if (stubConfig().renderMode && ((stubConfig().fakeData && target.window == 0) || !target.valid())) {
		// Deterministic stand-in: renders never depend on what is on the real screen.
		this->setFrame(capture::testImage(size, target.window ? 2 : 0));
		return;
	}
	if (!target.valid()) {
		qmlWarning(this) << "Capture source has no native monitor/window.";
		return;
	}
	if (this->mLive) this->startLive();
	else this->captureOnce();
}

void ScreencopyView::destroyContext(bool update) {
	auto had = this->active;
	this->active = false;
	this->generation++;
	if (this->sink) this->sink->view = nullptr;
	this->sink.reset();
	this->stream.reset();
	this->image = QImage();
	this->imageDirty = false;
	this->setHasContent(false);
	this->setSourceSize(QSize());
	if (had && update) this->update();
}

bool ScreencopyView::looksBlank(const QImage& img) {
	if (img.isNull() || img.width() < 1 || img.height() < 1) return true;
	// 24 x 24 samples: every one (nearly) black means the capture saw nothing.
	for (int y = 0; y < 24; y++) {
		for (int x = 0; x < 24; x++) {
			auto px = img.pixel((img.width() - 1) * x / 23, (img.height() - 1) * y / 23);
			if (qRed(px) > 6 || qGreen(px) > 6 || qBlue(px) > 6) return false;
		}
	}
	return true;
}

void ScreencopyView::rememberMonitorFrame(quintptr monitor, const QImage& img) {
	if (monitor == 0 || img.isNull()) return;
	std::lock_guard lock(gFrameMutex);
	gLastMonitorFrame.insert(monitor, img);
}

QImage ScreencopyView::lastMonitorFrame(quintptr monitor) {
	std::lock_guard lock(gFrameMutex);
	return gLastMonitorFrame.value(monitor);
}

int ScreencopyView::retryDelay(bool windowsLocked, int lockedTries, int otherTries) {
	if (windowsLocked) return lockedTries < 1200 ? 500 : -1; // up to 10 min behind Windows' lock
	return otherTries < 4 ? 250 * (otherTries + 1) : -1;
}

void ScreencopyView::captureUnusable(const QImage& img, bool windowsLocked) {
	capture::Target target;
	QSize size;
	if (!this->resolveTarget(&target, &size)) return;
	auto delay = retryDelay(windowsLocked, this->lockedTries, this->otherTries);
	if (gUnusableLogs.fetch_add(1) < 6)
		qCInfo(logScreencopyView).noquote()
		    << "screen capture" << (windowsLocked ? "put off: Windows' lock screen / secure desktop is up" : img.isNull() ? "failed" : "came back black")
		    << (delay < 0 ? QString("- giving up, showing the last good frame") : QString("- retrying in %1 ms").arg(delay));
	auto last = lastMonitorFrame(target.monitor);
	if (delay < 0) {
		if (!last.isNull()) this->setFrame(last);
		else if (!img.isNull()) this->setFrame(img);
		return;
	}
	if (windowsLocked) this->lockedTries++;
	else this->otherTries++;
	// Meanwhile the last good frame of this monitor (a blurred lock background, a preview).
	if (!last.isNull() && !this->mHasContent) this->setFrame(last);
	auto gen = this->generation;
	QPointer<ScreencopyView> self(this);
	QTimer::singleShot(delay, this, [self, gen] {
		if (self && self->active && self->generation == gen && !self->mLive) self->captureOnce();
	});
}

void ScreencopyView::captureOnce() {
	capture::Target target;
	QSize size;
	if (!this->resolveTarget(&target, &size) || !target.valid()) return;
	// A lock surface that could not be excluded from capture: use the snapshot taken before it
	// was shown.
	if (target.monitor) { // snapshots only exist while a lock is up
		auto snap = takeLockSnapshot(target.monitor);
		if (!snap.isNull()) {
			this->setFrame(snap);
			return;
		}
	}
	const bool monitor = target.monitor != 0 && !stubConfig().renderMode;
	if (monitor && windowsInputLocked()) {
		// Windows' lock screen is up (e.g. right after Win+L): a capture now is black. Try again
		// once the desktop is back, showing the last good frame meanwhile.
		this->captureUnusable(QImage(), true);
		return;
	}
	auto sink = this->sink;
	auto cursor = this->mPaintCursors;
	QThreadPool::globalInstance()->start([sink, target, cursor, monitor] {
		auto img = capture::captureOnce(target, cursor);
		if (!monitor) {
			if (!img.isNull()) sink->deliver(std::move(img));
			return;
		}
		// The secure desktop may have come up while capturing.
		bool locked = windowsInputLocked();
		if (!locked && !img.isNull() && !looksBlank(img)) {
			rememberMonitorFrame(target.monitor, img);
			sink->deliver(std::move(img));
			return;
		}
		sink->unusable(std::move(img), locked);
	});
}

void ScreencopyView::startLive() {
	capture::Target target;
	QSize size;
	if (!this->resolveTarget(&target, &size) || !target.valid()) return;
	void* device = nullptr;
	auto* win = this->window();
	if (win && !stubConfig().renderMode && win->isSceneGraphInitialized()) {
		auto* ri = win->rendererInterface();
		if (ri && ri->graphicsApi() == QSGRendererInterface::Direct3D11) {
			device = ri->getResource(win, QSGRendererInterface::DeviceResource);
		}
	}
	auto sink = this->sink;
	auto s = capture::startStream(target, this->mPaintCursors, device,
	                              [sink](QImage img) { sink->deliver(std::move(img)); }, [sink] { sink->frameReady(); });
	this->stream = std::move(s);
	if (this->stream && this->stream->gpu()) this->setSourceSize(size);
}

void ScreencopyView::captureFrame() {
	if (!this->active) {
		qmlWarning(this) << "Cannot capture frame, as no recording context is ready.";
		return;
	}
	if (this->mLive) return;
	if (stubConfig().renderMode && stubConfig().fakeData && qEnvironmentVariableIsEmpty("QMLHOST_RENDER_CAPTURE_HWND")) return; // the test image stays
	this->captureOnce();
}

void ScreencopyView::setFrame(const QImage& frame) {
	this->image = frame;
	this->imageDirty = true;
	this->setFlag(QQuickItem::ItemHasContents);
	this->setSourceSize(frame.size());
	this->setHasContent(true);
	this->update();
}

void ScreencopyView::componentComplete() {
	this->QQuickItem::componentComplete();
	this->completed = true;
	if (this->mCaptureSource) this->createContext();
}

QSGNode* ScreencopyView::updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData* /*data*/) {
	auto* win = this->window();
	if (!this->active || !this->mHasContent || win == nullptr) {
		delete oldNode;
		this->setFlag(QQuickItem::ItemHasContents, false);
		return nullptr;
	}
	auto* node = static_cast<StreamNode*>(oldNode);
	if (!node) node = new StreamNode();

	if (this->stream && this->stream->gpu()) {
		auto* ctx = win->rendererInterface()->getResource(win, QSGRendererInterface::DeviceContextResource);
		QSize size;
		if (auto* tex = this->stream->acquireTexture(ctx, &size)) {
			if (tex != node->nativeTexture || !node->tex->texture()) {
				// The capture texture is BGRA8; QSGD3D11Texture::fromNative would assume RGBA8 (the
				// shader resource view would fail), so wrap it as a QRhiTexture with the right format.
				// The QSGTexture takes ownership of the QRhiTexture wrapper (not of the D3D texture).
				auto* rt = win->rhi()->newTexture(QRhiTexture::BGRA8, size, 1, {});
				if (rt->createFrom({static_cast<quint64>(reinterpret_cast<quintptr>(tex)), 0})) {
					node->tex->setTexture(win->createTextureFromRhiTexture(
					    rt, this->mWindowTarget ? QQuickWindow::TextureHasAlphaChannel : QQuickWindow::CreateTextureOptions()));
					node->nativeTexture = tex;
					node->stream = this->stream;
				} else {
					delete rt;
				}
			}
			if (size != this->mSourceSize) {
				QPointer<ScreencopyView> self(this);
				QMetaObject::invokeMethod(this, [self, size] { if (self) self->setSourceSize(size); }, Qt::QueuedConnection);
			}
		}
		node->tex->markDirty(QSGNode::DirtyMaterial);
	} else if (this->imageDirty && !this->image.isNull()) {
		node->tex->setTexture(win->createTextureFromImage(this->image));
		node->nativeTexture = nullptr;
		node->stream.reset();
		this->imageDirty = false;
	}

	if (!node->tex->texture()) {
		delete node;
		return nullptr;
	}
	node->tex->setRect(this->boundingRect());
	auto backing = this->mWindowTarget && node->stream ? this->boundingRect() : QRectF();
	if (node->backing->rect() != backing) node->backing->setRect(backing);
	return node;
}

} // namespace qmlhost::wayland
