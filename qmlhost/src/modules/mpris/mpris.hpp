#pragma once
// Quickshell.Services.Mpris on Windows: one MprisPlayer per System Media Transport Controls
// session (WinRT GlobalSystemMediaTransportControlsSessionManager, in-process).
//
//   identity / desktopEntry come from the session's AppUserModelId (packaged apps: the
//   AppInfo display name). trackArtUrl is a file:// URL of the thumbnail cached under
//   %TEMP%\qmlhost-art. position follows upstream: reading it extrapolates from the last
//   timeline sample while playing; positionChanged fires only on nonlinear changes (seek,
//   track change, play/pause), so configs that poll or emit positionChanged themselves work.
//   Controls map to TryPlay/Pause/TogglePlayPause/Stop/SkipNext/SkipPrevious,
//   TryChangePlaybackPosition, TryChangeShuffleActive, TryChangeAutoRepeatMode and
//   TryChangePlaybackRate. volume is not exposed by SMTC (volumeSupported false).
// The WinRT side (smtc.cpp) runs on an MTA worker thread and posts snapshots here.
// --fake-data: one playing "Music Player" (the stub sample).

#include <qdatetime.h>
#include <qlist.h>
#include <qobject.h>
#include <qqmlintegration.h>
#include <qstring.h>
#include <qvariant.h>

#include "core/model.hpp"

namespace qmlhost::mpris {

struct PlayerSnapshot {
	QString key;
	QString identity;
	QString desktopEntry;
	QString dbusName;
	bool canPlay = false;
	bool canPause = false;
	bool canSeek = false;
	bool canGoNext = false;
	bool canGoPrevious = false;
	bool canStop = false;
	int playbackState = 0; // MprisPlaybackState
	int loopState = 0;     // MprisLoopState
	bool loopSupported = false;
	bool shuffle = false;
	bool shuffleSupported = false;
	double rate = 1;
	bool rateSupported = false;
	QString title;
	QString artist;
	QString album;
	QString albumArtist;
	QString artUrl;
	double position = 0;    // seconds, at positionSampledMs
	qint64 positionSampledMs = 0;
	double length = 0;      // seconds
	bool positionSupported = false;
	bool lengthSupported = false;
};

class MprisPlayer: public QObject {
	Q_OBJECT;
	QML_ELEMENT;
	QML_UNCREATABLE("MprisPlayer instances come from Mpris.players");
	// clang-format off
	Q_PROPERTY(bool canControl READ canControl NOTIFY canControlChanged);
	Q_PROPERTY(bool canPlay READ canPlay NOTIFY canPlayChanged);
	Q_PROPERTY(bool canPause READ canPause NOTIFY canPauseChanged);
	Q_PROPERTY(bool canTogglePlaying READ canTogglePlaying NOTIFY canTogglePlayingChanged);
	Q_PROPERTY(bool canSeek READ canSeek NOTIFY canSeekChanged);
	Q_PROPERTY(bool canGoNext READ canGoNext NOTIFY canGoNextChanged);
	Q_PROPERTY(bool canGoPrevious READ canGoPrevious NOTIFY canGoPreviousChanged);
	Q_PROPERTY(bool canQuit READ falseValue NOTIFY canQuitChanged);
	Q_PROPERTY(bool canRaise READ falseValue NOTIFY canRaiseChanged);
	Q_PROPERTY(bool canSetFullscreen READ falseValue NOTIFY canSetFullscreenChanged);
	Q_PROPERTY(QString identity READ identity NOTIFY identityChanged);
	Q_PROPERTY(QString desktopEntry READ desktopEntry NOTIFY desktopEntryChanged);
	Q_PROPERTY(QString dbusName READ dbusName CONSTANT);
	Q_PROPERTY(qreal position READ position WRITE setPosition NOTIFY positionChanged);
	Q_PROPERTY(bool positionSupported READ positionSupported NOTIFY positionSupportedChanged);
	Q_PROPERTY(qreal length READ length NOTIFY lengthChanged);
	Q_PROPERTY(bool lengthSupported READ lengthSupported NOTIFY lengthSupportedChanged);
	Q_PROPERTY(qreal volume READ volume WRITE setVolume NOTIFY volumeChanged);
	Q_PROPERTY(bool volumeSupported READ falseValue NOTIFY volumeSupportedChanged);
	Q_PROPERTY(QVariantMap metadata READ metadata NOTIFY metadataChanged);
	Q_PROPERTY(quint32 uniqueId READ uniqueId NOTIFY uniqueIdChanged);
	Q_PROPERTY(QString trackTitle READ trackTitle NOTIFY trackTitleChanged);
	Q_PROPERTY(QString trackArtist READ trackArtist NOTIFY trackArtistChanged);
	Q_PROPERTY(QString trackArtists READ trackArtist NOTIFY trackArtistsChanged);
	Q_PROPERTY(QString trackAlbum READ trackAlbum NOTIFY trackAlbumChanged);
	Q_PROPERTY(QString trackAlbumArtist READ trackAlbumArtist NOTIFY trackAlbumArtistChanged);
	Q_PROPERTY(QString trackArtUrl READ trackArtUrl NOTIFY trackArtUrlChanged);
	Q_PROPERTY(int playbackState READ playbackState WRITE setPlaybackState NOTIFY playbackStateChanged);
	Q_PROPERTY(bool isPlaying READ isPlaying WRITE setPlaying NOTIFY isPlayingChanged);
	Q_PROPERTY(int loopState READ loopState WRITE setLoopState NOTIFY loopStateChanged);
	Q_PROPERTY(bool loopSupported READ loopSupported NOTIFY loopSupportedChanged);
	Q_PROPERTY(qreal rate READ rate WRITE setRate NOTIFY rateChanged);
	Q_PROPERTY(qreal minRate READ minRate NOTIFY minRateChanged);
	Q_PROPERTY(qreal maxRate READ maxRate NOTIFY maxRateChanged);
	Q_PROPERTY(bool shuffle READ shuffle WRITE setShuffle NOTIFY shuffleChanged);
	Q_PROPERTY(bool shuffleSupported READ shuffleSupported NOTIFY shuffleSupportedChanged);
	Q_PROPERTY(bool fullscreen READ falseValue WRITE setFullscreen NOTIFY fullscreenChanged);
	Q_PROPERTY(QList<QString> supportedUriSchemes READ emptyList NOTIFY supportedUriSchemesChanged);
	Q_PROPERTY(QList<QString> supportedMimeTypes READ emptyList NOTIFY supportedMimeTypesChanged);
	// clang-format on

public:
	MprisPlayer(const PlayerSnapshot& s, bool fake, QObject* parent);

	[[nodiscard]] QString key() const { return this->d.key; }
	void apply(const PlayerSnapshot& s);

	[[nodiscard]] bool falseValue() const { return false; }
	[[nodiscard]] QList<QString> emptyList() const { return {}; }
	[[nodiscard]] bool canControl() const { return true; }
	[[nodiscard]] bool canPlay() const { return this->d.canPlay; }
	[[nodiscard]] bool canPause() const { return this->d.canPause; }
	[[nodiscard]] bool canTogglePlaying() const { return this->isPlaying() ? this->d.canPause : this->d.canPlay; }
	[[nodiscard]] bool canSeek() const { return this->d.canSeek; }
	[[nodiscard]] bool canGoNext() const { return this->d.canGoNext; }
	[[nodiscard]] bool canGoPrevious() const { return this->d.canGoPrevious; }
	[[nodiscard]] QString identity() const { return this->d.identity; }
	[[nodiscard]] QString desktopEntry() const { return this->d.desktopEntry; }
	[[nodiscard]] QString dbusName() const { return this->d.dbusName; }
	[[nodiscard]] qreal position() const;
	void setPosition(qreal position);
	[[nodiscard]] bool positionSupported() const { return this->d.positionSupported; }
	[[nodiscard]] qreal length() const { return this->d.lengthSupported ? this->d.length : this->position(); }
	[[nodiscard]] bool lengthSupported() const { return this->d.lengthSupported; }
	[[nodiscard]] qreal volume() const { return 1.0; }
	void setVolume(qreal volume);
	[[nodiscard]] QVariantMap metadata() const { return this->mMetadata; }
	[[nodiscard]] quint32 uniqueId() const { return this->mUniqueId; }
	[[nodiscard]] QString trackTitle() const { return this->d.title; }
	[[nodiscard]] QString trackArtist() const { return this->d.artist; }
	[[nodiscard]] QString trackAlbum() const { return this->d.album; }
	[[nodiscard]] QString trackAlbumArtist() const { return this->d.albumArtist; }
	[[nodiscard]] QString trackArtUrl() const { return this->d.artUrl; }
	[[nodiscard]] int playbackState() const { return this->d.playbackState; }
	void setPlaybackState(int state);
	[[nodiscard]] bool isPlaying() const { return this->d.playbackState == 1; }
	void setPlaying(bool playing);
	[[nodiscard]] int loopState() const { return this->d.loopSupported ? this->d.loopState : 0; }
	void setLoopState(int state);
	[[nodiscard]] bool loopSupported() const { return this->d.loopSupported; }
	[[nodiscard]] qreal rate() const { return this->d.rate; }
	void setRate(qreal rate);
	[[nodiscard]] qreal minRate() const { return this->d.rateSupported ? 0.25 : 1.0; }
	[[nodiscard]] qreal maxRate() const { return this->d.rateSupported ? 4.0 : 1.0; }
	[[nodiscard]] bool shuffle() const { return this->d.shuffleSupported && this->d.shuffle; }
	void setShuffle(bool shuffle);
	[[nodiscard]] bool shuffleSupported() const { return this->d.shuffleSupported; }
	void setFullscreen(bool fullscreen);

	Q_INVOKABLE void raise();
	Q_INVOKABLE void quit();
	Q_INVOKABLE void openUri(const QString& uri);
	Q_INVOKABLE void next();
	Q_INVOKABLE void previous();
	Q_INVOKABLE void seek(qreal offset);
	Q_INVOKABLE void play();
	Q_INVOKABLE void pause();
	Q_INVOKABLE void stop();
	Q_INVOKABLE void togglePlaying();

signals:
	void trackChanged();
	void postTrackChanged();

	void canControlChanged();
	void canPlayChanged();
	void canPauseChanged();
	void canTogglePlayingChanged();
	void canSeekChanged();
	void canGoNextChanged();
	void canGoPreviousChanged();
	void canQuitChanged();
	void canRaiseChanged();
	void canSetFullscreenChanged();
	void identityChanged();
	void desktopEntryChanged();
	void positionChanged();
	void positionSupportedChanged();
	void lengthChanged();
	void lengthSupportedChanged();
	void volumeChanged();
	void volumeSupportedChanged();
	void metadataChanged();
	void uniqueIdChanged();
	void trackTitleChanged();
	void trackArtistChanged();
	void trackArtistsChanged();
	void trackAlbumChanged();
	void trackAlbumArtistChanged();
	void trackArtUrlChanged();
	void playbackStateChanged();
	void isPlayingChanged();
	void loopStateChanged();
	void loopSupportedChanged();
	void rateChanged();
	void minRateChanged();
	void maxRateChanged();
	void shuffleChanged();
	void shuffleSupportedChanged();
	void fullscreenChanged();
	void supportedUriSchemesChanged();
	void supportedMimeTypesChanged();

private:
	void command(const QString& name, double arg = 0);
	QVariantMap buildMetadata() const;

	PlayerSnapshot d;
	bool mFake;
	QVariantMap mMetadata;
	quint32 mUniqueId = 0;
};

class SmtcBackend; // smtc.cpp

// Process-wide service. GUI thread only.
class MprisService: public QObject {
	Q_OBJECT;

public:
	static MprisService* instance();
	[[nodiscard]] ObjectModel<MprisPlayer>* players() { return &this->mPlayers; }

	void postSnapshot(const QList<PlayerSnapshot>& players);
	void command(const QString& key, const QString& name, double arg);
	// Self-test: number of SMTC sessions, read on the worker (-1 if SMTC is unavailable).
	int sessionCountBlocking();

private:
	MprisService();
	void apply(const QList<PlayerSnapshot>& players);

	ObjectModel<MprisPlayer> mPlayers {this};
	SmtcBackend* mBackend = nullptr;
	bool mFake = false;
};

class MprisQml: public QObject {
	Q_OBJECT;
	QML_NAMED_ELEMENT(Mpris);
	QML_SINGLETON;
	Q_PROPERTY(UntypedObjectModel* players READ players CONSTANT);

public:
	explicit MprisQml(QObject* parent = nullptr): QObject(parent) {}
	[[nodiscard]] UntypedObjectModel* players() const { return MprisService::instance()->players(); }
};

} // namespace qmlhost::mpris
