#pragma once
// Quickshell.Wayland.ScreencopyView on Windows (upstream src/wayland/screencopy/view.hpp).
//
// captureSource: a ShellScreen (monitor) or a Toplevel (window; a HyprlandToplevel's `wayland`
// toplevel works too). Non-live views capture one frame when the source is set (and again on
// captureFrame()); live views stream. Backend in capture_win.hpp: Windows.Graphics.Capture
// (no yellow border where Windows allows it), GDI fallbacks. Live views on the D3D11 scene graph
// share Qt's device (GPU copy, no CPU round trip); everything else goes through a QImage texture.
// Lock surfaces are excluded from capture, so a lock's ScreencopyView shows the desktop.
// --render --fake-data: a deterministic test image instead of the real screen.

#include <memory>

#include <qimage.h>
#include <qobject.h>
#include <qpointer.h>
#include <qqmlintegration.h>
#include <qquickitem.h>
#include <qsize.h>

namespace qmlhost::wayland {

namespace capture {
class Stream;
struct Target;
} // namespace capture

class ScreencopyView: public QQuickItem {
	Q_OBJECT;
	QML_ELEMENT;
	Q_PROPERTY(QObject* captureSource READ captureSource WRITE setCaptureSource NOTIFY captureSourceChanged);
	Q_PROPERTY(bool paintCursor READ paintCursors WRITE setPaintCursors NOTIFY paintCursorsChanged);
	Q_PROPERTY(bool live READ live WRITE setLive NOTIFY liveChanged);
	Q_PROPERTY(bool hasContent READ hasContent NOTIFY hasContentChanged);
	Q_PROPERTY(QSize sourceSize READ sourceSize NOTIFY sourceSizeChanged);
	Q_PROPERTY(QSizeF constraintSize READ constraintSize WRITE setConstraintSize NOTIFY constraintSizeChanged);

public:
	explicit ScreencopyView(QQuickItem* parent = nullptr);
	~ScreencopyView() override;
	ScreencopyView(const ScreencopyView&) = delete;
	ScreencopyView& operator=(const ScreencopyView&) = delete;

	void componentComplete() override;

	Q_INVOKABLE void captureFrame();

	[[nodiscard]] QObject* captureSource() const { return this->mCaptureSource; }
	void setCaptureSource(QObject* captureSource);
	[[nodiscard]] bool paintCursors() const { return this->mPaintCursors; }
	void setPaintCursors(bool paintCursors);
	[[nodiscard]] bool live() const { return this->mLive; }
	void setLive(bool live);
	[[nodiscard]] bool hasContent() const { return this->mHasContent; }
	[[nodiscard]] QSize sourceSize() const { return this->mSourceSize; }
	[[nodiscard]] QSizeF constraintSize() const { return this->mConstraintSize; }
	void setConstraintSize(QSizeF size);

	// Self-test hook: the current CPU frame (null for GPU frames).
	[[nodiscard]] QImage currentImage() const { return this->image; }

	// Pure helpers (self-tested): a frame that is (nearly) all black, as captures taken while the
	// Windows lock screen / secure desktop is up come out; and the per-monitor cache of the last
	// good monitor frame (used while a capture is not possible).
	static bool looksBlank(const QImage& img);
	static void rememberMonitorFrame(quintptr monitor, const QImage& img);
	static QImage lastMonitorFrame(quintptr monitor);
	// Retry policy of a one-shot monitor capture that came back unusable: the delay in ms before
	// the next try, or -1 to give up (then the last good frame, else the unusable one, is shown).
	static int retryDelay(bool windowsLocked, int lockedTries, int otherTries);

	struct Sink; // shared with capture threads
	void captureUnusable(const QImage& img, bool windowsLocked);

signals:
	void stopped();
	void captureSourceChanged();
	void paintCursorsChanged();
	void liveChanged();
	void hasContentChanged();
	void sourceSizeChanged();
	void constraintSizeChanged();

protected:
	QSGNode* updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData* data) override;

private slots:
	void onCaptureSourceDestroyed();

private:
	void createContext();
	void destroyContext(bool update = true);
	void captureOnce();
	void startLive();
	void setFrame(const QImage& frame);
	void setSourceSize(QSize size);
	void setHasContent(bool has);
	void updateImplicitSize();
	[[nodiscard]] bool resolveTarget(capture::Target* target, QSize* size) const;

	QPointer<QObject> mCaptureSource;
	bool mPaintCursors = false;
	bool mLive = false;
	bool mHasContent = false;
	QSize mSourceSize;
	QSizeF mConstraintSize;
	bool completed = false;
	bool active = false; // a context exists (source captureable)
	bool mWindowTarget = false; // the source is a window (alpha handling, see StreamNode)
	int generation = 0;
	int lockedTries = 0; // one-shot captures put off while Windows was locked
	int otherTries = 0;  // ... that came back empty / black

	QImage image;
	bool imageDirty = false;
	std::shared_ptr<capture::Stream> stream;
	std::shared_ptr<Sink> sink;
};

} // namespace qmlhost::wayland
