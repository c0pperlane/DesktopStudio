#pragma once
// Shared helpers for the Windows service backends (UPower, Pipewire, Mpris, Networking,
// Bluetooth). Header-only, no moc.
//
//   ServiceWorker: a QThread with COM initialised multithreaded (MTA), so WinRT `.get()` and
//                  MTA-only COM callbacks (audio session notifications) are legal there.
//                  `post(fn)` runs fn on the worker; `toGui(ctx, fn)` runs fn on ctx's thread.
//   onGuiThread(): true on the application thread.
//   Every backend keeps its heavy or blocking work on a worker and only posts plain value
//   snapshots to the GUI thread, where the QML-facing QObjects live.

#include <functional>
#include <utility>

#include <qcoreapplication.h>
#include <qloggingcategory.h>
#include <qobject.h>
#include <qpointer.h>
#include <qthread.h>

#include <objbase.h>

namespace qmlhost::winsvc {

inline bool onGuiThread() {
	auto* app = QCoreApplication::instance();
	return app != nullptr && QThread::currentThread() == app->thread();
}

// Runs fn on the thread of ctx (queued), if ctx is still alive by then.
template <typename F>
void toGui(QObject* ctx, F&& fn) {
	QPointer<QObject> guard(ctx);
	QMetaObject::invokeMethod(
	    ctx,
	    [guard, fn = std::forward<F>(fn)]() mutable {
		    if (guard) fn();
	    },
	    Qt::QueuedConnection
	);
}

class ServiceWorker {
public:
	explicit ServiceWorker(const char* name) {
		this->mThread = new QThread();
		this->mThread->setObjectName(QString::fromLatin1(name));
		this->mContext = new QObject();
		this->mContext->moveToThread(this->mThread);
		QObject::connect(this->mThread, &QThread::started, this->mContext, [] {
			CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		});
		this->mThread->start();
		// Stop the thread before static destruction / application teardown.
		if (auto* app = QCoreApplication::instance()) {
			QObject::connect(app, &QCoreApplication::aboutToQuit, app, [this] { this->stop(); });
		}
	}

	~ServiceWorker() { this->stop(); }
	ServiceWorker(const ServiceWorker&) = delete;
	ServiceWorker& operator=(const ServiceWorker&) = delete;

	void post(std::function<void()> fn) {
		if (this->mStopped) return;
		QMetaObject::invokeMethod(this->mContext, std::move(fn), Qt::QueuedConnection);
	}

	// Runs fn on the worker and waits (only for teardown and the self-test).
	void postBlocking(std::function<void()> fn) {
		if (this->mStopped) return;
		if (QThread::currentThread() == this->mThread) {
			fn();
			return;
		}
		QMetaObject::invokeMethod(this->mContext, std::move(fn), Qt::BlockingQueuedConnection);
	}

	// Registers a callback run on the worker right before it exits (unregister callbacks etc).
	void setShutdown(std::function<void()> fn) { this->mShutdown = std::move(fn); }

	[[nodiscard]] QObject* context() const { return this->mContext; }
	[[nodiscard]] bool stopped() const { return this->mStopped; }

	// Runs the shutdown callback on the worker, then ends the thread. Never blocks for more
	// than 2 s: a worker stuck in a slow system call is abandoned (the process is exiting).
	void stop() {
		if (this->mStopped) return;
		this->mStopped = true;
		auto shutdown = this->mShutdown;
		QMetaObject::invokeMethod(
		    this->mContext,
		    [shutdown] {
			    if (shutdown) shutdown();
			    CoUninitialize();
			    QThread::currentThread()->quit();
		    },
		    Qt::QueuedConnection
		);
		if (!this->mThread->wait(2000)) {
			qWarning("qmlhost: service worker %s did not stop in time", qPrintable(this->mThread->objectName()));
		}
	}

private:
	QThread* mThread = nullptr;
	QObject* mContext = nullptr;
	std::function<void()> mShutdown;
	bool mStopped = false;
};

// Initialises COM on the calling thread if nobody did (QCoreApplication modes: --self-test).
inline void ensureComOnThisThread() {
	auto hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
	(void) hr; // S_OK, S_FALSE or RPC_E_CHANGED_MODE are all fine: COM is usable here.
}

// Assigns and emits only on change. Use as `set(this, &T::mFoo, value, &T::fooChanged)`.
template <typename O, typename M, typename V, typename S>
bool set(O* obj, M O::*member, const V& value, S signal) {
	if (obj->*member == value) return false;
	obj->*member = value;
	emit(obj->*signal)();
	return true;
}

} // namespace qmlhost::winsvc
