#include "trayfeed.hpp"

#include <qcoreapplication.h>
#include <qdir.h>
#include <qfileinfo.h>

#include <windows.h>
// windows.h first
#include <objbase.h>
#include <shellapi.h>

#include "common.hpp"

namespace qmlhost::desktop {

namespace {

// ---- copied from runtime\tray_feed.h (keep in sync; not included across projects) ----------
#define QMLHOST_TRAY_FEED_CLASS L"DesktopStudio.TrayFeed.1"
#define QMLHOST_TRAY_ACTIVE_PROP L"DesktopStudio.TrayHook.Active"
#define QMLHOST_TRAY_REPLAY_MESSAGE L"DesktopStudio.TrayHook.Replay.1"
enum : DWORD { TrayFeedMagic = 0x31465344, TrayFeedUpdate = 0, TrayFeedDelete = 1, TrayFeedReplayDone = 2 };

struct TrayFeedRecord {
	DWORD op;
	DWORD hwnd; // The app window that receives the icon's callback message (32 significant bits).
	UINT uid;
	GUID guid;
	DWORD hasGuid;
	UINT callback; // uCallbackMessage; 0 when the app never set one.
	UINT version;  // NIM_SETVERSION value (0, 3 or 4).
	DWORD icon;    // HICON owned by Explorer's hook copy; valid while the record is being handled.
	DWORD state;   // NIS_HIDDEN and friends.
	WCHAR tip[128];
};
// ---- end of copy ------------------------------------------------------------------------

TrayFeedBackend* gFeed = nullptr; // NOLINT

HWND trayHandle(DWORD value) { return reinterpret_cast<HWND>(static_cast<LONG_PTR>(static_cast<LONG>(value))); }

QString windowImage(DWORD hwnd) {
	DWORD pid = 0;
	if (!GetWindowThreadProcessId(trayHandle(hwnd), &pid) || !pid) return {};
	HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
	if (!process) return {};
	wchar_t image[MAX_PATH * 2];
	DWORD size = MAX_PATH * 2;
	QString path;
	if (QueryFullProcessImageNameW(process, 0, image, &size)) path = QString::fromWCharArray(image, static_cast<int>(size));
	CloseHandle(process);
	return QDir::fromNativeSeparators(path);
}

LRESULT CALLBACK feedProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
	if (m == WM_COPYDATA) {
		const auto* copy = reinterpret_cast<const COPYDATASTRUCT*>(lp);
		if (!copy || copy->dwData != TrayFeedMagic || copy->cbData != sizeof(TrayFeedRecord) || !copy->lpData) return 0;
		const auto& rec = *static_cast<const TrayFeedRecord*>(copy->lpData);
		TrayIconData d;
		d.hwnd = rec.hwnd;
		d.uid = rec.uid;
		d.hasGuid = rec.hasGuid != 0;
		if (d.hasGuid) {
			wchar_t buf[64];
			StringFromGUID2(rec.guid, buf, 64);
			d.guid = QString::fromWCharArray(buf);
			d.key = d.guid;
		} else {
			d.key = QString("%1:%2").arg(rec.hwnd, 0, 16).arg(rec.uid);
		}
		d.callback = rec.callback;
		d.version = rec.version;
		d.state = rec.state;
		WCHAR tip[128];
		memcpy(tip, rec.tip, sizeof(tip));
		tip[127] = 0;
		d.tip = QString::fromWCharArray(tip);
		if (rec.op == TrayFeedUpdate) {
			DWORD pid = 0;
			if (GetWindowThreadProcessId(trayHandle(rec.hwnd), &pid)) d.pid = pid;
			d.exePath = windowImage(rec.hwnd);
			// The hook's HICON lives only while this message is handled: render it now.
			if (rec.icon) {
				if (HICON copyIcon = CopyIcon(reinterpret_cast<HICON>(static_cast<LONG_PTR>(static_cast<LONG>(rec.icon))))) {
					d.icon = QImage::fromHICON(copyIcon);
					DestroyIcon(copyIcon);
				}
			}
		}
		auto op = rec.op;
		if (gFeed) {
			QMetaObject::invokeMethod(gFeed, [op, d = std::move(d)]() mutable { gFeed->apply(op, std::move(d)); }, Qt::QueuedConnection);
		}
		return 1;
	}
	return DefWindowProcW(w, m, wp, lp);
}

struct ThreadStart {
	HANDLE ready = nullptr;
	HWND window = nullptr;
};

DWORD WINAPI feedThread(void* raw) {
	auto* start = static_cast<ThreadStart*>(raw);
	WNDCLASSW wc {};
	wc.lpfnWndProc = feedProc;
	wc.hInstance = GetModuleHandleW(nullptr);
	wc.lpszClassName = QMLHOST_TRAY_FEED_CLASS;
	RegisterClassW(&wc);
	HWND w = CreateWindowExW(0, QMLHOST_TRAY_FEED_CLASS, L"QmlHost", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
	// Explorer runs at the same integrity level; let its copies through any message filter.
	if (w) ChangeWindowMessageFilterEx(w, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
	start->window = w;
	SetEvent(start->ready);
	MSG msg;
	while (w && GetMessageW(&msg, nullptr, 0, 0) > 0) DispatchMessageW(&msg);
	if (w) DestroyWindow(w);
	return 0;
}

} // namespace

TrayTooltip splitTrayTooltip(const QString& tip, const QString& exePath) {
	TrayTooltip t;
	auto raw = QString(tip).replace("\r\n", "\n").replace('\r', '\n').split('\n');
	for (auto& l: raw) l = l.trimmed();
	t.tipTitle = raw.value(0);
	t.description = raw.mid(1).join('\n').trimmed();
	for (const auto& l: raw)
		if (!l.isEmpty() && t.lines.size() < 4) t.lines << l;
	t.title = t.tipTitle.isEmpty() ? QFileInfo(exePath).completeBaseName() : t.tipTitle;
	return t;
}

QString trayItemBaseId(const QString& exePath, const QString& guid, bool hasGuid, const std::function<bool(const QString&)>& exists) {
	QFileInfo info(QDir::fromNativeSeparators(exePath));
	auto base = info.completeBaseName().toLower();
	if (base == "runtime" || base == "studio") {
		auto dir = info.path();
		if (!dir.isEmpty() && exists(dir + "/Runtime.exe") && exists(dir + "/Studio.exe")) return QStringLiteral("desktopstudio");
	}
	if (base.isEmpty() && hasGuid) base = guid.mid(1, 8).toLower();
	return base;
}

bool trayFeedSameIcon(const TrayIconData& a, const TrayIconData& b) {
	if (a.hasGuid || b.hasGuid) return a.hasGuid && b.hasGuid && a.guid.compare(b.guid, Qt::CaseInsensitive) == 0;
	return a.hwnd == b.hwnd && a.uid == b.uid;
}

QStringList trayFeedPrune(QList<TrayIconData>& items, const std::function<bool(quint32)>& alive) {
	QStringList removed;
	for (qsizetype i = items.size() - 1; i >= 0; i--) {
		if (alive(items[i].hwnd)) continue;
		removed.prepend(items[i].key);
		items.removeAt(i);
	}
	return removed;
}

TrayFeedChange trayFeedApply(
    QList<TrayIconData>& items,
    quint32 op,
    TrayIconData data,
    const std::function<bool(quint32)>& alive
) {
	TrayFeedChange change;
	qsizetype at = -1;
	for (qsizetype i = 0; i < items.size(); i++) {
		if (trayFeedSameIcon(items[i], data)) {
			at = i;
			break;
		}
	}
	auto removeAt = [&](qsizetype i) {
		change.removed << items[i].key;
		items.removeAt(i);
	};
	if (op == TrayFeedDelete || (op == TrayFeedUpdate && !alive(data.hwnd))) {
		// A record for a window that no longer exists is a stale replay: the icon is gone.
		if (at >= 0) removeAt(at);
		return change;
	}
	if (op != TrayFeedUpdate) return change;
	if (at < 0 && !data.hasGuid && data.pid) {
		// The same process re-adding the same icon from another window: one icon, not two.
		for (qsizetype i = 0; i < items.size(); i++) {
			const auto& it = items[i];
			if (!it.hasGuid && it.pid == data.pid && it.uid == data.uid && it.callback == data.callback && it.hwnd != data.hwnd) {
				at = i;
				break;
			}
		}
	}
	// Anything else whose window died goes too (it would only ever show a dead icon).
	for (qsizetype i = items.size() - 1; i >= 0; i--) {
		if (i == at || alive(items[i].hwnd)) continue;
		removeAt(i);
		if (at > i) at--;
	}
	if (at < 0) {
		change.added = data.key;
		items.append(std::move(data));
	} else {
		// Keep the first key so QML objects stay attached to the same entry.
		data.key = items[at].key;
		if (data.exePath.isEmpty() && data.hwnd == items[at].hwnd) data.exePath = items[at].exePath;
		if (!data.pid && data.hwnd == items[at].hwnd) data.pid = items[at].pid;
		change.changed = data.key;
		items[at] = std::move(data);
	}
	return change;
}

namespace {
bool windowAlive(quint32 hwnd) { return IsWindow(trayHandle(hwnd)) != FALSE; }
} // namespace

TrayFeedBackend* TrayFeedBackend::instance() {
	if (!gFeed) {
		gFeed = new TrayFeedBackend(QCoreApplication::instance());
		gFeed->start();
	}
	return gFeed;
}

TrayFeedBackend::TrayFeedBackend(QObject* parent): QObject(parent) {
	this->replayTimeout.setSingleShot(true);
	this->replayTimeout.setInterval(2500);
	QObject::connect(&this->replayTimeout, &QTimer::timeout, this, [this] {
		if (this->received == 0)
			this->setStatus(false, "tray feed unavailable (Desktop Studio runtime not running)");
	});
	// Apps that exit without NIM_DELETE: Explorer drops their icons silently, so do we.
	this->pruneTimer.setInterval(2000);
	QObject::connect(&this->pruneTimer, &QTimer::timeout, this, &TrayFeedBackend::prune);
}

void TrayFeedBackend::prune() {
	for (const auto& key: trayFeedPrune(this->mItems, windowAlive)) {
		qCInfo(logDesktop).noquote() << "systemtray: dropped" << key << "(its window is gone)";
		emit this->itemRemoved(key);
	}
	// Explorer restarted (new Shell_TrayWnd): ask the hook again once it is back.
	auto tray = reinterpret_cast<quintptr>(FindWindowW(L"Shell_TrayWnd", nullptr));
	if (tray && tray != this->shellTray && this->hookActive()) {
		if (this->shellTray) qCInfo(logDesktop).noquote() << "systemtray: Explorer restarted; asking for the icons again";
		if (this->requestReplay()) this->shellTray = tray;
	}
}

void TrayFeedBackend::start() {
	ThreadStart start;
	start.ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	DWORD tid = 0;
	HANDLE thread = CreateThread(nullptr, 0, feedThread, &start, 0, &tid);
	if (thread) {
		WaitForSingleObject(start.ready, 3000);
		CloseHandle(thread); // runs until WM_QUIT; never joined
	}
	CloseHandle(start.ready);
	this->window = reinterpret_cast<quintptr>(start.window);
	this->threadId = tid;
	if (!this->window) {
		this->setStatus(false, "tray feed window could not be created");
		return;
	}
	if (QCoreApplication::instance()) {
		onShutdown(this, [this] {
			if (this->threadId) PostThreadMessageW(this->threadId, WM_QUIT, 0, 0);
			this->threadId = 0;
			gFeed = nullptr; // the feed window may still deliver a record; drop it
		});
	}
	if (!renderMode()) this->pruneTimer.start();
	if (this->requestReplay()) {
		this->shellTray = reinterpret_cast<quintptr>(FindWindowW(L"Shell_TrayWnd", nullptr));
		this->setStatus(false, "tray feed waiting for Explorer's hook");
		this->replayTimeout.start();
	} else {
		this->setStatus(false, "tray feed unavailable (Desktop Studio runtime not running)");
	}
}

void TrayFeedBackend::setStatus(bool available, const QString& status) {
	if (available == this->mAvailable && status == this->mStatus) return;
	bool log = status != this->mStatus;
	this->mAvailable = available;
	this->mStatus = status;
	if (log) qCInfo(logDesktop).noquote() << "systemtray:" << status;
	emit this->statusChanged();
}

bool TrayFeedBackend::hookActive() const {
	HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
	return tray && GetPropW(tray, QMLHOST_TRAY_ACTIVE_PROP);
}

bool TrayFeedBackend::requestReplay() {
	HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
	static const UINT message = RegisterWindowMessageW(QMLHOST_TRAY_REPLAY_MESSAGE);
	return tray && GetPropW(tray, QMLHOST_TRAY_ACTIVE_PROP) && PostMessageW(tray, message, 0, 0);
}

const TrayIconData* TrayFeedBackend::item(const QString& key) const {
	for (const auto& i: this->mItems)
		if (i.key == key) return &i;
	return nullptr;
}

void TrayFeedBackend::apply(quint32 op, TrayIconData data) {
	this->received++;
	if (op == TrayFeedReplayDone) {
		this->setStatus(true, QString("tray feed connected (%1 icons)").arg(this->mItems.size()));
		return;
	}
	if (!this->mAvailable) this->setStatus(true, "tray feed connected");
	if (op == TrayFeedUpdate) data.iconSerial = ++this->serials;
	auto change = trayFeedApply(this->mItems, op, std::move(data), windowAlive);
	for (const auto& key: change.removed) emit this->itemRemoved(key);
	if (!change.added.isEmpty()) emit this->itemAdded(change.added);
	if (!change.changed.isEmpty()) emit this->itemChanged(change.changed);
}

bool TrayFeedBackend::deliverClick(const QString& key, Click click, QPoint at) {
	const auto* it = this->item(key);
	if (!it) return false;
	if (renderMode()) {
		logOnce("render-tray-click", "systemtray: clicks are ignored in --render mode");
		return false;
	}
	// As Explorer: button messages, then the version-3/4 notification (traymenu.hpp trayCallbackMessages).
	// Right clicks from SystemTrayItem go through TrayMenuEngine (Show) instead.
	HWND window = trayHandle(it->hwnd);
	if (!it->callback || !IsWindow(window)) return false;
	DWORD pid = 0;
	GetWindowThreadProcessId(window, &pid);
	// The app opens its menu or window with SetForegroundWindow; pass on our click's permission.
	AllowSetForegroundWindow(pid ? pid : ASFW_ANY);
	// Native tray menus need their owner in front (TrackPopupMenu closes on focus loss otherwise);
	// Explorer does the same before a right click. We just received the click, so this is allowed.
	if (click == Click::Right) SetForegroundWindow(window);
	auto button = click == Click::Right ? TrayButton::Right : click == Click::Middle ? TrayButton::Middle : TrayButton::Left;
	for (const auto& m: trayCallbackMessages(it->version, it->uid, button, at))
		if (!PostMessageW(window, it->callback, static_cast<WPARAM>(m.wParam), static_cast<LPARAM>(m.lParam))) return false;
	return true;
}

bool TrayFeedBackend::menuTarget(const QString& key, QPoint at, TrayMenuTarget* out) const {
	const auto* it = this->item(key);
	if (!it || !it->callback || !IsWindow(trayHandle(it->hwnd))) return false;
	out->hwnd = reinterpret_cast<quintptr>(trayHandle(it->hwnd));
	out->uid = it->uid;
	out->callback = it->callback;
	out->version = it->version;
	out->at = at;
	return true;
}

} // namespace qmlhost::desktop
