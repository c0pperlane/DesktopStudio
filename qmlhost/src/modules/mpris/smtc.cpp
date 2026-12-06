// System Media Transport Controls backend for Quickshell.Services.Mpris. All WinRT objects
// live on one MTA worker thread (`.get()` is legal there); event handlers post back to it.
// WinRT headers come first so Qt's keyword macros (emit, signals, slots) cannot touch them.
#include <winrt/base.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Media.h>
#include <winrt/Windows.Storage.Streams.h>

#include "smtc.hpp"

#include <chrono>
#include <memory>
#include <vector>

#include <qcryptographichash.h>
#include <qdatetime.h>
#include <qdir.h>
#include <qfile.h>
#include <qhash.h>
#include <qloggingcategory.h>
#include <qregularexpression.h>
#include <qtimer.h>
#include <qurl.h>

#include "modules/winsvc/winsvc.hpp"
#include "mpris.hpp"

Q_DECLARE_LOGGING_CATEGORY(logMpris);

namespace qmlhost::mpris {

namespace {

namespace wmc = winrt::Windows::Media::Control;
namespace wss = winrt::Windows::Storage::Streams;
using winrt::Windows::Media::MediaPlaybackAutoRepeatMode;

QString qstr(const winrt::hstring& s) { return QString::fromWCharArray(s.c_str(), static_cast<int>(s.size())); }

double seconds(winrt::Windows::Foundation::TimeSpan t) {
	return std::chrono::duration<double>(t).count();
}

void identify(const QString& aumid, QString* identity, QString* entry) {
	struct Known {
		const char* aumid;
		const char* identity;
		const char* entry;
	};
	static const Known known[] = {
	    {"308046B0AF4A39CB", "Firefox", "firefox"},
	    {"6F193CCC56814779", "Firefox Developer Edition", "firefox-developer-edition"},
	    {"Chrome", "Google Chrome", "google-chrome"},
	    {"MSEdge", "Microsoft Edge", "microsoft-edge"},
	    {"Brave", "Brave", "brave-browser"},
	    {"Opera", "Opera", "opera"},
	};
	for (const auto& k: known) {
		if (aumid.compare(QLatin1String(k.aumid), Qt::CaseInsensitive) == 0) {
			*identity = k.identity;
			*entry = k.entry;
			return;
		}
	}
	QString base = aumid;
	if (base.contains('!')) {
		// Packaged: "Publisher.App_hash!AppId" -> "publisher.app".
		auto family = base.section('!', 0, 0).section('_', 0, 0);
		*entry = family.toLower();
		base = family.section('.', -1);
	} else {
		base = base.section('\\', -1);
		if (base.endsWith(".exe", Qt::CaseInsensitive)) base.chop(4);
		*entry = base.toLower();
	}
	*identity = base.isEmpty() ? aumid : base.left(1).toUpper() + base.mid(1);
	try {
		auto info = winrt::Windows::ApplicationModel::AppInfo::GetFromAppUserModelId(winrt::hstring(aumid.toStdWString()));
		auto name = qstr(info.DisplayInfo().DisplayName());
		if (!name.isEmpty()) *identity = name;
	} catch (...) {
		// Unpackaged or unknown AUMID: keep the derived name.
	}
}

QString artDir() {
	static QString dir = [] {
		auto d = QDir::tempPath() + "/qmlhost-art";
		QDir().mkpath(d);
		return d;
	}();
	return dir;
}

struct Tracked {
	QString key;
	wmc::GlobalSystemMediaTransportControlsSession session {nullptr};
	wmc::GlobalSystemMediaTransportControlsSession::MediaPropertiesChanged_revoker mediaRevoker;
	wmc::GlobalSystemMediaTransportControlsSession::PlaybackInfoChanged_revoker playbackRevoker;
	wmc::GlobalSystemMediaTransportControlsSession::TimelinePropertiesChanged_revoker timelineRevoker;
	PlayerSnapshot snap;
	QString artSig;   // track whose art is in snap.artUrl
	int artTries = 0; // thumbnail retries for the current track
	double startSec = 0;
};

class Backend: public SmtcBackend {
public:
	explicit Backend(MprisService* svc): mService(svc), mWorker("qmlhost-smtc") {}

	void start() {
		this->mWorker.setShutdown([this] {
			this->mSessionsRevoker.revoke();
			this->mTracked.clear();
			this->mManager = nullptr;
			delete this->mPublish;
			this->mPublish = nullptr;
		});
		this->mWorker.post([this] {
			this->mPublish = new QTimer(this->mWorker.context());
			this->mPublish->setSingleShot(true);
			this->mPublish->setInterval(30);
			QObject::connect(this->mPublish, &QTimer::timeout, this->mWorker.context(), [this] { this->publish(); });
			qCDebug(logMpris) << "mpris: requesting manager";
			try {
				this->mManager = wmc::GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
				qCDebug(logMpris) << "mpris: manager ready";
			} catch (const winrt::hresult_error& e) {
				qCWarning(logMpris).noquote() << "mpris: SMTC unavailable:" << qstr(e.message());
				return;
			} catch (...) {
				qCWarning(logMpris) << "mpris: SMTC unavailable";
				return;
			}
			this->mSessionsRevoker = this->mManager.SessionsChanged(winrt::auto_revoke, [this](auto&&, auto&&) {
				this->mWorker.post([this] { this->rescan(); });
			});
			this->rescan();
		});
	}

	void command(const QString& key, const QString& name, double arg) override {
		this->mWorker.post([this, key, name, arg] {
			for (auto& t: this->mTracked) {
				if (t->key != key) continue;
				try {
					auto& s = t->session;
					if (name == "play") s.TryPlayAsync().get();
					else if (name == "pause") s.TryPauseAsync().get();
					else if (name == "toggle") s.TryTogglePlayPauseAsync().get();
					else if (name == "stop") s.TryStopAsync().get();
					else if (name == "next") s.TrySkipNextAsync().get();
					else if (name == "previous") s.TrySkipPreviousAsync().get();
					else if (name == "setPosition") {
						auto ticks = static_cast<int64_t>((arg + t->startSec) * 1e7);
						s.TryChangePlaybackPositionAsync(std::max<int64_t>(0, ticks)).get();
					} else if (name == "setShuffle") s.TryChangeShuffleActiveAsync(arg != 0).get();
					else if (name == "setLoop") {
						auto mode = arg == 1 ? MediaPlaybackAutoRepeatMode::Track
						          : arg == 2 ? MediaPlaybackAutoRepeatMode::List
						                     : MediaPlaybackAutoRepeatMode::None;
						s.TryChangeAutoRepeatModeAsync(mode).get();
					} else if (name == "setRate") s.TryChangePlaybackRateAsync(arg).get();
				} catch (...) {
					qCWarning(logMpris).noquote() << "mpris:" << name << "failed for" << t->snap.identity;
				}
				this->refreshPlayback(*t);
				this->refreshTimeline(*t);
				this->schedulePublish();
			}
		});
	}

	int sessionCountBlocking() override {
		int count = -1;
		this->mWorker.postBlocking([&] {
			if (!this->mManager) {
				// start() may not have run yet: request synchronously here.
				try {
					auto mgr = wmc::GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
					count = static_cast<int>(mgr.GetSessions().Size());
				} catch (...) {
					count = -1;
				}
				return;
			}
			try {
				count = static_cast<int>(this->mManager.GetSessions().Size());
			} catch (...) {
				count = -1;
			}
		});
		return count;
	}

private:
	void schedulePublish() {
		if (this->mPublish && !this->mPublish->isActive()) this->mPublish->start();
	}

	void publish() {
		QList<PlayerSnapshot> list;
		QHash<QString, int> names;
		for (auto& t: this->mTracked) {
			auto s = t->snap;
			auto base = "org.mpris.MediaPlayer2." + QString(s.desktopEntry).replace(QRegularExpression("[^A-Za-z0-9_.]"), "_");
			auto n = names.value(base, 0);
			names.insert(base, n + 1);
			s.dbusName = n == 0 ? base : base + QString(".instance%1").arg(n);
			list.append(s);
		}
		this->mService->postSnapshot(list);
	}

	void rescan() {
		if (!this->mManager) return;
		std::vector<wmc::GlobalSystemMediaTransportControlsSession> sessions;
		try {
			for (const auto& s: this->mManager.GetSessions()) sessions.push_back(s);
		} catch (const winrt::hresult_error& e) {
			qCWarning(logMpris).noquote() << "mpris: GetSessions failed:" << qstr(e.message());
			return;
		}
		std::vector<std::unique_ptr<Tracked>> next;
		for (auto& s: sessions) {
			std::unique_ptr<Tracked> found;
			for (auto& t: this->mTracked) {
				if (t && t->session == s) {
					found = std::move(t);
					break;
				}
			}
			if (!found) {
				found = std::make_unique<Tracked>();
				found->key = QString("smtc-%1").arg(++this->mNextKey);
				found->session = s;
				QString aumid;
				try {
					aumid = qstr(s.SourceAppUserModelId());
				} catch (...) {}
				qCDebug(logMpris) << "mpris: new session" << aumid;
				identify(aumid, &found->snap.identity, &found->snap.desktopEntry);
				qCDebug(logMpris) << "mpris: identified" << found->snap.identity;
				found->snap.key = found->key;
				auto* raw = found.get();
				auto key = found->key;
				auto onMedia = [this, key](auto&&, auto&&) {
					this->mWorker.post([this, key] { this->withKey(key, [this](Tracked& t) { this->refreshMedia(t); }); });
				};
				auto onPlayback = [this, key](auto&&, auto&&) {
					this->mWorker.post([this, key] { this->withKey(key, [this](Tracked& t) { this->refreshPlayback(t); }); });
				};
				auto onTimeline = [this, key](auto&&, auto&&) {
					this->mWorker.post([this, key] { this->withKey(key, [this](Tracked& t) { this->refreshTimeline(t); }); });
				};
				try {
					raw->mediaRevoker = s.MediaPropertiesChanged(winrt::auto_revoke, onMedia);
					raw->playbackRevoker = s.PlaybackInfoChanged(winrt::auto_revoke, onPlayback);
					raw->timelineRevoker = s.TimelinePropertiesChanged(winrt::auto_revoke, onTimeline);
				} catch (...) {}
				this->refreshMedia(*raw);
				this->refreshPlayback(*raw);
				this->refreshTimeline(*raw);
			}
			next.push_back(std::move(found));
		}
		for (auto& t: this->mTracked) {
			if (t && !t->snap.artUrl.isEmpty()) QFile::remove(QUrl(t->snap.artUrl).toLocalFile());
		}
		this->mTracked = std::move(next);
		qCDebug(logMpris) << "mpris: rescan" << this->mTracked.size() << "session(s)";
		this->schedulePublish();
	}

	template <typename F>
	void withKey(const QString& key, F&& fn) {
		for (auto& t: this->mTracked) {
			if (t->key == key) {
				fn(*t);
				this->schedulePublish();
				return;
			}
		}
	}

	void refreshMedia(Tracked& t) {
		wmc::GlobalSystemMediaTransportControlsSessionMediaProperties props {nullptr};
		try {
			props = t.session.TryGetMediaPropertiesAsync().get();
		} catch (...) {
			return;
		}
		if (!props) return;
		auto& s = t.snap;
		s.title = qstr(props.Title());
		s.artist = qstr(props.Artist());
		s.album = qstr(props.AlbumTitle());
		s.albumArtist = qstr(props.AlbumArtist());
		auto sig = s.title + '\x1f' + s.artist + '\x1f' + s.album;
		if (sig != t.artSig) {
			t.artTries = 0;
			if (!s.artUrl.isEmpty()) QFile::remove(QUrl(s.artUrl).toLocalFile());
			s.artUrl.clear();
		}
		if (s.artUrl.isEmpty() && t.artTries < 4) {
			t.artTries++;
			auto url = this->fetchArt(props, t.key, sig);
			if (!url.isEmpty()) {
				s.artUrl = url;
				t.artSig = sig;
			}
		}
		if (s.artUrl.isEmpty()) t.artSig = sig;
	}

	QString fetchArt(const wmc::GlobalSystemMediaTransportControlsSessionMediaProperties& props, const QString& key,
	                 const QString& sig) {
		try {
			auto ref = props.Thumbnail();
			if (!ref) return {};
			auto stream = ref.OpenReadAsync().get();
			auto size = static_cast<uint32_t>(std::min<uint64_t>(stream.Size(), 16u * 1024 * 1024));
			if (size == 0) return {};
			wss::Buffer buf(size);
			auto read = stream.ReadAsync(buf, size, wss::InputStreamOptions::None).get();
			QByteArray bytes(reinterpret_cast<const char*>(read.data()), static_cast<int>(read.Length()));
			if (bytes.isEmpty()) return {};
			QString ext = bytes.startsWith("\x89PNG") ? "png" : bytes.startsWith("\xFF\xD8") ? "jpg" : "img";
			auto hash = QCryptographicHash::hash((key + sig).toUtf8(), QCryptographicHash::Sha1).toHex().left(16);
			auto path = artDir() + "/" + key + "-" + hash + "." + ext;
			QFile f(path);
			if (!f.open(QFile::WriteOnly | QFile::Truncate)) return {};
			f.write(bytes);
			f.close();
			return QUrl::fromLocalFile(path).toString();
		} catch (...) {
			return {};
		}
	}

	void refreshPlayback(Tracked& t) {
		try {
			auto info = t.session.GetPlaybackInfo();
			auto& s = t.snap;
			auto controls = info.Controls();
			s.canPlay = controls.IsPlayEnabled();
			s.canPause = controls.IsPauseEnabled();
			s.canStop = controls.IsStopEnabled();
			s.canGoNext = controls.IsNextEnabled();
			s.canGoPrevious = controls.IsPreviousEnabled();
			s.canSeek = controls.IsPlaybackPositionEnabled();
			s.shuffleSupported = controls.IsShuffleEnabled();
			s.loopSupported = controls.IsRepeatEnabled();
			s.rateSupported = controls.IsPlaybackRateEnabled();
			using Status = wmc::GlobalSystemMediaTransportControlsSessionPlaybackStatus;
			switch (info.PlaybackStatus()) {
			case Status::Playing: s.playbackState = 1; break;
			case Status::Paused: s.playbackState = 2; break;
			case Status::Changing: break; // keep the previous state
			default: s.playbackState = 0; break;
			}
			if (auto sh = info.IsShuffleActive()) s.shuffle = sh.Value();
			if (auto rep = info.AutoRepeatMode()) {
				auto m = rep.Value();
				s.loopState = m == MediaPlaybackAutoRepeatMode::Track ? 1 : m == MediaPlaybackAutoRepeatMode::List ? 2 : 0;
			}
			if (auto rate = info.PlaybackRate()) s.rate = rate.Value() > 0 ? rate.Value() : 1.0;
		} catch (...) {}
	}

	void refreshTimeline(Tracked& t) {
		try {
			auto tl = t.session.GetTimelineProperties();
			auto& s = t.snap;
			auto start = seconds(tl.StartTime());
			auto end = seconds(tl.EndTime());
			t.startSec = start;
			s.length = std::max(0.0, end - start);
			s.lengthSupported = s.length > 0;
			s.positionSupported = s.lengthSupported || seconds(tl.Position()) > 0;
			s.position = std::max(0.0, seconds(tl.Position()) - start);
			auto updated = winrt::clock::to_sys(tl.LastUpdatedTime());
			auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(updated.time_since_epoch()).count();
			auto now = QDateTime::currentMSecsSinceEpoch();
			// Missing or future timestamps: treat the sample as taken now.
			s.positionSampledMs = (ms < 946684800000LL || ms > now + 5000) ? now : ms;
		} catch (...) {}
	}

	MprisService* mService;
	winsvc::ServiceWorker mWorker;
	wmc::GlobalSystemMediaTransportControlsSessionManager mManager {nullptr};
	wmc::GlobalSystemMediaTransportControlsSessionManager::SessionsChanged_revoker mSessionsRevoker;
	std::vector<std::unique_ptr<Tracked>> mTracked;
	QTimer* mPublish = nullptr;
	int mNextKey = 0;
};

} // namespace

SmtcBackend* SmtcBackend::create(MprisService* service) {
	auto* b = new Backend(service); // NOLINT: process lifetime
	b->start();
	return b;
}

} // namespace qmlhost::mpris
