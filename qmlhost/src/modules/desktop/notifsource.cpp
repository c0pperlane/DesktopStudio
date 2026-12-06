#include "notifsource.hpp"

#include <algorithm>

#include <qcoreapplication.h>
#include <qcryptographichash.h>
#include <qdir.h>
#include <qfileinfo.h>
#include <qhash.h>
#include <qimage.h>
#include <qset.h>
#include <qthread.h>
#include <qtimer.h>
#include <qurl.h>
#include <qxmlstream.h>

#include <windows.h>
// windows.h first
#include <knownfolders.h>
#include <shlobj.h>
#include <shobjidl.h>

#include "common.hpp"
#include "core/dshooks.hpp"
#include "winrt_bridge.hpp"

namespace qmlhost::desktop {

namespace {

NotificationSource* gSource = nullptr; // NOLINT

// ---- winsqlite3.dll, loaded from System32 at runtime ---------------------------------------
struct Sqlite {
	using Open = int(WINAPI*)(const char*, void**, int, const char*);
	using Busy = int(WINAPI*)(void*, int);
	using Prepare = int(WINAPI*)(void*, const char*, int, void**, const char**);
	using Step = int(WINAPI*)(void*);
	using Int64 = qint64(WINAPI*)(void*, int);
	using Blob = const void*(WINAPI*)(void*, int);
	using Bytes = int(WINAPI*)(void*, int);
	using Finalize = int(WINAPI*)(void*);
	using Close = int(WINAPI*)(void*);
	Open open = nullptr;
	Busy busy = nullptr;
	Prepare prepare = nullptr;
	Step step = nullptr;
	Int64 int64 = nullptr;
	Blob blob = nullptr;
	Bytes bytes = nullptr;
	Finalize finalize = nullptr;
	Close close = nullptr;
	bool ok = false;

	static constexpr int kOk = 0;
	static constexpr int kRow = 100;
	static constexpr int kReadOnly = 0x1;
	static constexpr int kUri = 0x40;

	static Sqlite& get() {
		static Sqlite s = [] {
			Sqlite x;
			auto* mod = LoadLibraryExW(L"winsqlite3.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
			if (!mod) return x;
			auto sym = [mod](const char* name) { return GetProcAddress(mod, name); };
			x.open = reinterpret_cast<Open>(sym("sqlite3_open_v2"));
			x.busy = reinterpret_cast<Busy>(sym("sqlite3_busy_timeout"));
			x.prepare = reinterpret_cast<Prepare>(sym("sqlite3_prepare_v2"));
			x.step = reinterpret_cast<Step>(sym("sqlite3_step"));
			x.int64 = reinterpret_cast<Int64>(sym("sqlite3_column_int64"));
			x.blob = reinterpret_cast<Blob>(sym("sqlite3_column_blob"));
			x.bytes = reinterpret_cast<Bytes>(sym("sqlite3_column_bytes"));
			x.finalize = reinterpret_cast<Finalize>(sym("sqlite3_finalize"));
			x.close = reinterpret_cast<Close>(sym("sqlite3_close"));
			x.ok = x.open && x.busy && x.prepare && x.step && x.int64 && x.blob && x.bytes && x.finalize && x.close;
			return x;
		}();
		return s;
	}

	QString text(void* st, int col) const {
		auto n = this->bytes(st, col);
		const auto* data = static_cast<const char*>(this->blob(st, col));
		if (!data || n <= 0) return {};
		auto s = QString::fromUtf8(data, n);
		while (s.endsWith(QChar(0))) s.chop(1);
		return s;
	}
};

QString databasePath() {
	PWSTR raw = nullptr;
	QString base;
	if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &raw)) && raw) base = QString::fromWCharArray(raw);
	CoTaskMemFree(raw);
	if (base.isEmpty()) base = qEnvironmentVariable("LOCALAPPDATA");
	return QDir::fromNativeSeparators(base) + "/Microsoft/Windows/Notifications/wpndatabase.db";
}

struct RawRow {
	qint64 order = 0;
	qint64 arrival = 0;
	qint64 expiry = 0;
	QString payload;
	QString aumid;
};

// Reads rows with Order > after (newest first, at most `limit`) and the set of present orders.
bool readDatabase(qint64 after, int limit, QList<RawRow>& rows, QList<qint64>* present, QString& status) {
	auto& sql = Sqlite::get();
	if (!sql.ok) {
		status = "winsqlite3.dll not available";
		return false;
	}
	auto path = databasePath();
	if (!QFileInfo::exists(path)) {
		status = "notification database not found (" + QDir::toNativeSeparators(path) + ")";
		return false;
	}
	auto uri = (QUrl::fromLocalFile(path).toString(QUrl::FullyEncoded) + "?mode=ro").toUtf8();
	void* db = nullptr;
	auto rc = sql.open(uri.constData(), &db, Sqlite::kReadOnly | Sqlite::kUri, nullptr);
	if (rc != Sqlite::kOk) {
		if (db) sql.close(db);
		status = QString("notification database could not be opened read-only (sqlite %1; access denied?)").arg(rc);
		return false;
	}
	sql.busy(db, 400);
	bool ok = true;
	auto query = QString("SELECT n.\"Order\", n.ArrivalTime, n.Payload, h.PrimaryId, n.ExpiryTime FROM Notification n "
	                     "LEFT JOIN NotificationHandler h ON h.RecordId = n.HandlerId "
	                     "WHERE n.Type = 'toast' AND n.\"Order\" > %1 ORDER BY n.\"Order\" DESC LIMIT %2")
	                 .arg(after)
	                 .arg(limit)
	                 .toUtf8();
	void* st = nullptr;
	if (sql.prepare(db, query.constData(), -1, &st, nullptr) != Sqlite::kOk || !st) {
		status = "notification database has an unexpected format";
		ok = false;
	} else {
		while (sql.step(st) == Sqlite::kRow) {
			RawRow r;
			r.order = sql.int64(st, 0);
			r.arrival = sql.int64(st, 1);
			r.payload = sql.text(st, 2);
			r.aumid = sql.text(st, 3);
			r.expiry = sql.int64(st, 4);
			rows.append(r);
		}
		sql.finalize(st);
	}
	if (ok && present) {
		st = nullptr;
		if (sql.prepare(db, "SELECT \"Order\" FROM Notification WHERE Type = 'toast'", -1, &st, nullptr) == Sqlite::kOk && st) {
			while (sql.step(st) == Sqlite::kRow) present->append(sql.int64(st, 0));
			sql.finalize(st);
		}
	}
	sql.close(db);
	if (ok) status = "mirroring Windows notification history (wpndatabase.db, read-only)";
	return ok;
}

QDateTime fromFileTime(qint64 ft) {
	if (ft <= 0) return {};
	// 100 ns ticks since 1601-01-01 -> ms since 1970.
	auto ms = (ft - 116444736000000000LL) / 10000;
	return QDateTime::fromMSecsSinceEpoch(ms);
}

QString fileUrl(const QString& src) {
	if (src.startsWith("file:", Qt::CaseInsensitive)) {
		auto local = QUrl(src).toLocalFile();
		return local.isEmpty() ? src : QDir::fromNativeSeparators(local);
	}
	if (src.size() > 2 && src[1] == ':') return QDir::fromNativeSeparators(src);
	return {};
}

struct AppIdentity {
	QString name;
	QString icon;
};

// Display name (and a cached PNG icon) for an AUMID, from the shell's AppsFolder.
AppIdentity resolveApp(const QString& aumid) {
	static QHash<QString, AppIdentity> cache; // worker thread only
	if (aumid.isEmpty()) return {};
	if (auto it = cache.constFind(aumid); it != cache.constEnd()) return *it;
	AppIdentity id;
	auto parse = ("shell:AppsFolder\\" + aumid).toStdWString();
	IShellItem* item = nullptr;
	if (SUCCEEDED(SHCreateItemFromParsingName(parse.c_str(), nullptr, IID_PPV_ARGS(&item))) && item) {
		PWSTR name = nullptr;
		if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &name)) && name) {
			id.name = QString::fromWCharArray(name);
			CoTaskMemFree(name);
		}
		IShellItemImageFactory* factory = nullptr;
		if (SUCCEEDED(item->QueryInterface(IID_PPV_ARGS(&factory))) && factory) {
			HBITMAP bmp = nullptr;
			if (SUCCEEDED(factory->GetImage(SIZE {64, 64}, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &bmp)) && bmp) {
				auto img = QImage::fromHBITMAP(bmp);
				DeleteObject(bmp);
				if (!img.isNull()) {
					auto dir = homeDir() + "/.cache/qmlhost/app-icons";
					QDir().mkpath(dir);
					auto file = dir + '/' + QCryptographicHash::hash(aumid.toUtf8(), QCryptographicHash::Sha1).toHex().left(16) + ".png";
					if (img.save(file, "PNG")) id.icon = QDir::fromNativeSeparators(file);
				}
			}
			factory->Release();
		}
		item->Release();
	}
	if (id.name.isEmpty() || id.name == aumid) {
		// Registry-registered AUMIDs (unpackaged apps).
		HKEY key = nullptr;
		auto sub = ("Software\\Classes\\AppUserModelId\\" + aumid).toStdWString();
		if (RegOpenKeyExW(HKEY_CURRENT_USER, sub.c_str(), 0, KEY_READ, &key) == ERROR_SUCCESS) {
			wchar_t buf[256];
			DWORD size = sizeof(buf);
			DWORD type = 0;
			if (RegQueryValueExW(key, L"DisplayName", nullptr, &type, reinterpret_cast<BYTE*>(buf), &size) == ERROR_SUCCESS && type == REG_SZ)
				id.name = QString::fromWCharArray(buf);
			RegCloseKey(key);
		}
	}
	if (id.name.isEmpty()) {
		id.name = aumid.section('!', 0, 0);
		if (id.name.contains('\\') || id.name.contains('/')) id.name = QFileInfo(id.name).completeBaseName();
	}
	cache.insert(aumid, id);
	return id;
}

NotificationRecord recordFromRow(const RawRow& row) {
	NotificationRecord r;
	r.order = row.order;
	r.id = static_cast<quint32>(row.order & 0xFFFFFFFF);
	r.aumid = row.aumid;
	r.time = fromFileTime(row.arrival);

	QStringList lines;
	QString scenario;
	QString duration;
	QXmlStreamReader xml(row.payload);
	bool inBinding = false;
	bool bindingDone = false;
	while (!xml.atEnd()) {
		auto token = xml.readNext();
		if (token == QXmlStreamReader::StartElement) {
			auto name = xml.name();
			auto attrs = xml.attributes();
			if (name == u"toast") {
				scenario = attrs.value("scenario").toString();
				duration = attrs.value("duration").toString();
			} else if (name == u"binding" && !bindingDone) {
				inBinding = true;
			} else if (name == u"text" && inBinding) {
				auto placement = attrs.value("placement").toString();
				auto text = xml.readElementText(QXmlStreamReader::IncludeChildElements).trimmed();
				if (placement != "attribution" && !text.isEmpty()) lines.append(text);
			} else if (name == u"image" && inBinding) {
				auto placement = attrs.value("placement").toString();
				auto url = fileUrl(attrs.value("src").toString());
				if (placement == "appLogoOverride") r.appIcon = url;
				else if (r.image.isEmpty()) r.image = url;
			} else if (name == u"action") {
				auto content = attrs.value("content").toString();
				if (!content.isEmpty()) r.actions.append({attrs.value("arguments").toString(), content});
			}
		} else if (token == QXmlStreamReader::EndElement && xml.name() == u"binding") {
			inBinding = false;
			bindingDone = true;
		}
	}
	r.summary = lines.isEmpty() ? QString("Notification") : lines.first();
	r.body = lines.mid(1).join('\n');
	if (scenario == "urgent" || scenario == "alarm" || scenario == "incomingCall") r.urgency = 2;
	r.expireTimeout = duration == "long" ? 25 : 5;
	r.hints = QVariantMap {{"aumid", row.aumid}, {"scenario", scenario}, {"windows-order", row.order}};
	auto app = resolveApp(row.aumid);
	r.appName = app.name.isEmpty() ? QString("Windows") : app.name;
	if (r.appIcon.isEmpty()) r.appIcon = app.icon;
	return r;
}

// Worker-thread poller.
class Poller {
public:
	void poll(NotificationSource* src) {
		QList<NotificationRecord> added;
		QList<qint64> present;
		QString status;
		QString mode;
		if (!this->probed) {
			this->probed = true;
			std::wstring why;
			this->useListener = winrt_bridge::listenerAvailable(why);
			this->listenerStatus = QString::fromStdWString(why);
			logOnce("notif-listener", "notifications: " + this->listenerStatus);
		}
		if (this->useListener) {
			mode = "listener";
			status = "mirroring notifications through UserNotificationListener";
			for (const auto& t: winrt_bridge::listenerRead()) {
				present.append(t.id);
				if (this->known.contains(t.id)) continue;
				NotificationRecord r;
				r.order = t.id;
				r.id = t.id;
				r.aumid = QString::fromStdWString(t.aumid);
				r.appName = QString::fromStdWString(t.appName);
				r.time = fromFileTime(t.createdFileTime);
				QStringList lines;
				for (const auto& line: t.texts) lines.append(QString::fromStdWString(line).trimmed());
				lines.removeAll(QString());
				r.summary = lines.isEmpty() ? QString("Notification") : lines.first();
				r.body = lines.mid(1).join('\n');
				r.appIcon = resolveApp(r.aumid).icon;
				added.append(r);
			}
		} else {
			QList<RawRow> rows;
			if (readDatabase(this->last, this->first ? 50 : 200, rows, &present, status)) {
				mode = "database";
				std::ranges::reverse(rows);
				for (const auto& row: rows) {
					if (this->known.contains(row.order)) continue;
					added.append(recordFromRow(row));
				}
			} else {
				mode = "unavailable";
				status = "notifications unavailable: " + status + "; " + this->listenerStatus;
			}
		}
		for (const auto& r: added) {
			this->known.insert(r.order);
			this->last = std::max(this->last, r.order);
		}
		this->first = false;
		QMetaObject::invokeMethod(
		    src, [src, added, present, mode, status] { src->applyRead(added, present, mode, status); }, Qt::QueuedConnection
		);
	}

private:
	bool probed = false;
	bool useListener = false;
	bool first = true;
	qint64 last = 0;
	QSet<qint64> known;
	QString listenerStatus;
};

} // namespace

NotificationSource* NotificationSource::instance() {
	if (!gSource) gSource = new NotificationSource(QCoreApplication::instance());
	return gSource;
}

NotificationSource::NotificationSource(QObject* parent): QObject(parent) {
	qRegisterMetaType<qmlhost::desktop::NotificationRecord>();
	if (fakeData()) {
		this->mMode = "fake";
		this->mStatus = "fake data";
		this->mReady = true;
		auto now = qs::ds::currentDateTime();
		NotificationRecord a;
		a.order = 1;
		a.id = 1;
		a.appName = "Desktop Studio";
		a.summary = "Build finished";
		a.body = "QmlHost built in 42 s";
		a.time = now.addSecs(-15 * 60);
		NotificationRecord b;
		b.order = 2;
		b.id = 2;
		b.appName = "Calendar";
		b.summary = "Standup in 10 minutes";
		b.body = "Daily sync, room 4";
		b.urgency = 2;
		b.time = now.addSecs(-2 * 60);
		b.actions = {{"snooze", "Snooze"}, {"dismiss", "Dismiss"}};
		this->mRecords = {a, b};
		return;
	}
	// Unparented on purpose: a QThread destroyed while running is fatal, and the worker can sit in a
	// blocking WinRT/sqlite call when the host exits without aboutToQuit (render mode). The OS ends it.
	this->thread = new QThread();
	this->thread->setObjectName("qmlhost-notifications");
	auto* ctx = new QObject();
	ctx->moveToThread(this->thread);
	QObject::connect(this->thread, &QThread::finished, ctx, &QObject::deleteLater);
	this->thread->start(QThread::LowPriority);
	QMetaObject::invokeMethod(
	    ctx,
	    [ctx, this] {
		    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		    auto* poller = new Poller(); // lives as long as the thread
		    auto* timer = new QTimer(ctx);
		    timer->setInterval(2000);
		    QObject::connect(timer, &QTimer::timeout, ctx, [poller, this] { poller->poll(this); });
		    QObject::connect(ctx, &QObject::destroyed, [poller] { delete poller; });
		    poller->poll(this);
		    timer->start();
	    },
	    Qt::QueuedConnection
	);
	if (QCoreApplication::instance()) {
		onShutdown(this, [this] {
			if (!this->thread) return;
			this->thread->quit();
			if (this->thread->wait(1500)) {
				delete this->thread;
				this->thread = nullptr;
			}
		});
	}
}

qint64 NotificationSource::latestOrder() const {
	qint64 v = 0;
	for (const auto& r: this->mRecords) v = std::max(v, r.order);
	return v;
}

void NotificationSource::applyRead(const QList<NotificationRecord>& added, const QList<qint64>& present,
                                   const QString& mode, const QString& status) {
	if (mode != this->mMode || status != this->mStatus) {
		if (status != this->mStatus) qCInfo(logDesktop).noquote() << "notifications:" << status;
		this->mMode = mode;
		this->mStatus = status;
		emit this->statusChanged();
	}
	if (mode == "unavailable") {
		if (!this->mReady) {
			this->mReady = true;
			emit this->readyChanged();
		}
		return;
	}
	// Removed first (dismissed in Windows' notification center).
	QSet<qint64> presentSet(present.begin(), present.end());
	for (qsizetype i = 0; i < this->mRecords.size();) {
		if (presentSet.contains(this->mRecords[i].order)) {
			i++;
			continue;
		}
		auto order = this->mRecords[i].order;
		this->mRecords.removeAt(i);
		emit this->removed(order);
	}
	bool wasReady = this->mReady;
	for (const auto& r: added) {
		this->mRecords.append(r);
		// The first read is history; only later reads are arrivals.
		if (wasReady) emit this->arrived(r);
	}
	if (!wasReady) {
		this->mReady = true;
		emit this->readyChanged();
	}
}

bool NotificationSource::probeDatabase(int* count, QString* status) {
	QList<RawRow> rows;
	QList<qint64> present;
	QString st;
	auto ok = readDatabase(0, 5, rows, &present, st);
	if (count) *count = static_cast<int>(present.size());
	if (status) *status = st;
	return ok;
}

QStringList NotificationSource::payloadText(const QString& xml) {
	RawRow row;
	row.payload = xml;
	auto r = recordFromRow(row);
	QStringList lines;
	if (r.summary != "Notification" || !r.body.isEmpty()) lines.append(r.summary);
	if (!r.body.isEmpty()) lines.append(r.body.split('\n'));
	return lines;
}

} // namespace qmlhost::desktop
