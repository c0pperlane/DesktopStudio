#include "mpris.hpp"

#include <algorithm>
#include <cmath>

#include <qloggingcategory.h>

#include "modules/support/stubhost.hpp"
#include "modules/winsvc/winsvc.hpp"
#include "smtc.hpp"

Q_LOGGING_CATEGORY(logMpris, "qmlhost.mpris", QtInfoMsg);

namespace qmlhost::mpris {

namespace {
constexpr int kStopped = 0;
constexpr int kPlaying = 1;
constexpr int kPaused = 2;
} // namespace

// ---- MprisPlayer ------------------------------------------------------------------------

MprisPlayer::MprisPlayer(const PlayerSnapshot& s, bool fake, QObject* parent): QObject(parent), mFake(fake) {
	this->d.key = s.key;
	this->d.dbusName = s.dbusName;
	this->apply(s);
}

QVariantMap MprisPlayer::buildMetadata() const {
	QVariantMap m;
	m["mpris:trackid"] = QString("/org/mpris/MediaPlayer2/Track/%1").arg(this->mUniqueId);
	if (this->d.lengthSupported) m["mpris:length"] = static_cast<qlonglong>(std::llround(this->d.length * 1e6));
	if (!this->d.title.isEmpty()) m["xesam:title"] = this->d.title;
	if (!this->d.artist.isEmpty()) m["xesam:artist"] = QStringList {this->d.artist};
	if (!this->d.album.isEmpty()) m["xesam:album"] = this->d.album;
	if (!this->d.albumArtist.isEmpty()) m["xesam:albumArtist"] = QStringList {this->d.albumArtist};
	if (!this->d.artUrl.isEmpty()) m["mpris:artUrl"] = this->d.artUrl;
	return m;
}

void MprisPlayer::apply(const PlayerSnapshot& s) {
	auto old = this->d;
	bool first = this->mUniqueId == 0;
	bool track = first || s.title != old.title || s.artist != old.artist || s.album != old.album;
	double oldPos = first ? 0 : this->position();
	bool oldToggle = this->canTogglePlaying();

	if (track && !first) emit this->trackChanged();
	if (track) {
		this->mUniqueId++;
		if (!first) emit this->uniqueIdChanged();
	}
	this->d = s;

#define QH_CHANGED(field, sig)                                                                     \
	if (first || old.field != s.field) emit this->sig();
	QH_CHANGED(canPlay, canPlayChanged)
	QH_CHANGED(canPause, canPauseChanged)
	QH_CHANGED(canSeek, canSeekChanged)
	QH_CHANGED(canGoNext, canGoNextChanged)
	QH_CHANGED(canGoPrevious, canGoPreviousChanged)
	QH_CHANGED(identity, identityChanged)
	QH_CHANGED(desktopEntry, desktopEntryChanged)
	QH_CHANGED(positionSupported, positionSupportedChanged)
	QH_CHANGED(lengthSupported, lengthSupportedChanged)
	QH_CHANGED(title, trackTitleChanged)
	QH_CHANGED(artist, trackArtistChanged)
	QH_CHANGED(artist, trackArtistsChanged)
	QH_CHANGED(album, trackAlbumChanged)
	QH_CHANGED(albumArtist, trackAlbumArtistChanged)
	QH_CHANGED(artUrl, trackArtUrlChanged)
	QH_CHANGED(loopState, loopStateChanged)
	QH_CHANGED(loopSupported, loopSupportedChanged)
	QH_CHANGED(shuffle, shuffleChanged)
	QH_CHANGED(shuffleSupported, shuffleSupportedChanged)
	QH_CHANGED(rate, rateChanged)
	QH_CHANGED(length, lengthChanged)
#undef QH_CHANGED
	if (first || old.rateSupported != s.rateSupported) {
		emit this->minRateChanged();
		emit this->maxRateChanged();
	}
	if (first || old.playbackState != s.playbackState) {
		emit this->playbackStateChanged();
		if ((old.playbackState == kPlaying) != (s.playbackState == kPlaying) || first) emit this->isPlayingChanged();
	}
	if (oldToggle != this->canTogglePlaying()) emit this->canTogglePlayingChanged();

	auto meta = this->buildMetadata();
	if (meta != this->mMetadata) {
		this->mMetadata = meta;
		emit this->metadataChanged();
	}
	// positionChanged only for nonlinear changes (upstream semantics).
	double newPos = this->position();
	if (first || track || old.playbackState != s.playbackState || std::abs(newPos - oldPos) > 1.5) emit this->positionChanged();
	if (track && !first) emit this->postTrackChanged();
}

qreal MprisPlayer::position() const {
	if (!this->d.positionSupported) return 0;
	double pos = this->d.position;
	if (!this->mFake && this->d.playbackState == kPlaying && this->d.positionSampledMs > 0) {
		auto elapsed = static_cast<double>(QDateTime::currentMSecsSinceEpoch() - this->d.positionSampledMs) / 1000.0;
		pos += std::max(0.0, elapsed) * (this->d.rate > 0 ? this->d.rate : 1.0);
	}
	if (this->d.lengthSupported && this->d.length > 0) pos = std::min(pos, this->d.length);
	return std::max(0.0, pos);
}

void MprisPlayer::command(const QString& name, double arg) {
	if (this->mFake) {
		StubHost::warnUnsupported("Quickshell.Services.Mpris", "MprisPlayer." + name + " (fake data)");
		return;
	}
	MprisService::instance()->command(this->d.key, name, arg);
}

void MprisPlayer::setPosition(qreal position) {
	if (!this->d.canSeek || !this->d.positionSupported) return;
	// Optimistic local update so bound sliders do not jump back.
	this->d.position = std::max<qreal>(0, position);
	this->d.positionSampledMs = QDateTime::currentMSecsSinceEpoch();
	emit this->positionChanged();
	this->command("setPosition", position);
}

void MprisPlayer::seek(qreal offset) {
	if (!this->d.canSeek) return;
	this->setPosition(this->position() + offset);
}

void MprisPlayer::setVolume(qreal /*volume*/) {
	StubHost::warnUnsupported("Quickshell.Services.Mpris", "MprisPlayer.volume (SMTC has no player volume)");
}

void MprisPlayer::setPlaybackState(int state) {
	if (state == kPlaying) this->play();
	else if (state == kPaused) this->pause();
	else if (state == kStopped) this->stop();
}

void MprisPlayer::setPlaying(bool playing) {
	if (playing) this->play();
	else this->pause();
}

void MprisPlayer::setLoopState(int state) {
	if (!this->d.loopSupported) return;
	this->command("setLoop", state);
}

void MprisPlayer::setRate(qreal rate) {
	if (!this->d.rateSupported || rate < this->minRate() || rate > this->maxRate()) return;
	this->command("setRate", rate);
}

void MprisPlayer::setShuffle(bool shuffle) {
	if (!this->d.shuffleSupported) return;
	this->command("setShuffle", shuffle ? 1 : 0);
}

void MprisPlayer::setFullscreen(bool /*fullscreen*/) {}

void MprisPlayer::raise() { StubHost::warnUnsupported("Quickshell.Services.Mpris", "MprisPlayer.raise"); }
void MprisPlayer::quit() { StubHost::warnUnsupported("Quickshell.Services.Mpris", "MprisPlayer.quit"); }
void MprisPlayer::openUri(const QString& /*uri*/) {
	StubHost::warnUnsupported("Quickshell.Services.Mpris", "MprisPlayer.openUri");
}
void MprisPlayer::next() {
	if (this->d.canGoNext) this->command("next");
}
void MprisPlayer::previous() {
	if (this->d.canGoPrevious) this->command("previous");
}
void MprisPlayer::play() {
	if (this->d.canPlay) this->command("play");
}
void MprisPlayer::pause() {
	if (this->d.canPause) this->command("pause");
}
void MprisPlayer::stop() { this->command("stop"); }
void MprisPlayer::togglePlaying() {
	if (this->canTogglePlaying()) this->command("toggle");
}

// ---- MprisService -----------------------------------------------------------------------

MprisService* MprisService::instance() {
	static auto* svc = new MprisService(); // NOLINT: process lifetime, shared by engines
	return svc;
}

MprisService::MprisService() {
	this->mFake = stubConfig().fakeData;
	if (this->mFake) {
		PlayerSnapshot s;
		s.key = "fake";
		s.identity = "Music Player";
		s.desktopEntry = "music-player";
		s.dbusName = "org.mpris.MediaPlayer2.musicplayer";
		s.canPlay = s.canPause = s.canSeek = s.canGoNext = s.canGoPrevious = s.canStop = true;
		s.playbackState = kPlaying;
		s.loopSupported = true;
		s.shuffleSupported = true;
		s.title = "Sample Track";
		s.artist = "Sample Artist";
		s.album = "Sample Album";
		s.albumArtist = "Sample Artist";
		s.position = 72;
		s.length = 240;
		s.positionSupported = true;
		s.lengthSupported = true;
		this->apply({s});
		return;
	}
	this->mBackend = SmtcBackend::create(this);
}

void MprisService::postSnapshot(const QList<PlayerSnapshot>& players) {
	winsvc::toGui(this, [this, players] { this->apply(players); });
}

void MprisService::command(const QString& key, const QString& name, double arg) {
	if (this->mBackend) this->mBackend->command(key, name, arg);
}

int MprisService::sessionCountBlocking() {
	if (this->mFake) return static_cast<int>(this->mPlayers.valueList().size());
	return this->mBackend ? this->mBackend->sessionCountBlocking() : -1;
}

void MprisService::apply(const QList<PlayerSnapshot>& players) {
	QList<MprisPlayer*> next;
	auto old = this->mPlayers.valueList();
	for (const auto& s: players) {
		MprisPlayer* p = nullptr;
		for (auto* o: old) {
			if (o->key() == s.key) p = o;
		}
		if (p == nullptr) p = new MprisPlayer(s, this->mFake, this);
		else p->apply(s);
		next.append(p);
	}
	this->mPlayers.diffUpdate(next);
	for (auto* o: old) {
		if (!next.contains(o)) o->deleteLater();
	}
}

} // namespace qmlhost::mpris
