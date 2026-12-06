#pragma once
// Quickshell.Services.Pipewire on Windows (WASAPI / Core Audio).
//
//   Pipewire           singleton: nodes, links, linkGroups, defaultAudioSink/Source,
//                      preferredDefaultAudioSink/Source (writes switch the Windows default
//                      device through the undocumented IPolicyConfig, guarded), ready.
//   PwNode             one per active render/capture endpoint (isStream false) and one per
//                      audio session of an application (isStream true, AudioOutStream /
//                      AudioInStream). Ids are stable per endpoint id / session instance.
//   PwNodeAudio        muted / volume / volumes / channels. Endpoints: IAudioEndpointVolume;
//                      sessions: ISimpleAudioVolume. Writes are applied locally at once and
//                      sent to the audio worker.
//   PwLink/PwLinkGroup one group per session: stream -> endpoint (playback) or
//                      endpoint -> stream (capture), one PwLink per channel.
//   PwObjectTracker    accepted and ignored: every node is always bound (ready).
// The backend runs on an MTA worker thread (IAudioSessionNotification requires MTA); COM
// callbacks post plain snapshots to the GUI thread.
// --fake-data: Speakers 62 %, Microphone 80 %, one "Music Player" stream (stub samples).
//
// Enum holders (PwNodeType, PwAudioChannel, PwLinkState) stay QML singletons, as do
// PwNodeLinkTracker (filters Pipewire.linkGroups) and PwNodePeakMonitor (inert).

#include <qhash.h>
#include <qlist.h>
#include <qobject.h>
#include <qpointer.h>
#include <qqmlintegration.h>
#include <qstring.h>
#include <qvariant.h>

#include "core/model.hpp"

namespace qmlhost::pipewire {

struct NodeSnapshot {
	QString key; // endpoint id, or "session:" + session instance id
	QString name;
	QString description;
	QString nickname;
	bool isSink = false;
	bool isStream = false;
	int type = 0; // PwNodeType flags
	QVariantMap properties;
	bool muted = false;
	float volume = 0;
	QList<int> channels;
	QList<float> volumes;
	QString endpointKey; // streams: the endpoint the session plays to / records from
	bool active = false; // streams: session state is active
};

struct AudioSnapshot {
	QList<NodeSnapshot> nodes;
	QString defaultSink;
	QString defaultSource;
};

class PwNode;

class PwNodeAudio: public QObject {
	Q_OBJECT;
	QML_NAMED_ELEMENT(PwNodeAudio);
	QML_UNCREATABLE("PwNodeAudio comes from PwNode.audio");
	Q_PROPERTY(bool muted READ isMuted WRITE setMuted NOTIFY mutedChanged);
	Q_PROPERTY(float volume READ volume WRITE setVolume NOTIFY volumeChanged);
	Q_PROPERTY(QList<int> channels READ channels NOTIFY channelsChanged);
	Q_PROPERTY(QList<float> volumes READ volumes WRITE setVolumes NOTIFY volumesChanged);

public:
	explicit PwNodeAudio(PwNode* node);

	[[nodiscard]] bool isMuted() const { return this->mMuted; }
	void setMuted(bool muted);
	[[nodiscard]] float volume() const { return this->mVolume; }
	void setVolume(float volume);
	[[nodiscard]] QList<int> channels() const { return this->mChannels; }
	[[nodiscard]] QList<float> volumes() const { return this->mVolumes; }
	void setVolumes(const QList<float>& volumes);

	void apply(bool muted, float volume, const QList<int>& channels, const QList<float>& volumes);

signals:
	void mutedChanged();
	void volumeChanged();
	void volumesChanged();
	void channelsChanged();

private:
	PwNode* mNode;
	bool mMuted = false;
	float mVolume = 0;
	QList<int> mChannels;
	QList<float> mVolumes;
};

class PwNode: public QObject {
	Q_OBJECT;
	QML_NAMED_ELEMENT(PwNode);
	QML_UNCREATABLE("PwNode instances come from Pipewire");
	Q_PROPERTY(quint32 id READ id CONSTANT);
	Q_PROPERTY(QString name READ name NOTIFY nameChanged);
	Q_PROPERTY(QString description READ description NOTIFY descriptionChanged);
	Q_PROPERTY(QString nickname READ nickname NOTIFY nicknameChanged);
	Q_PROPERTY(bool isSink READ isSink CONSTANT);
	Q_PROPERTY(bool isStream READ isStream CONSTANT);
	Q_PROPERTY(int type READ type CONSTANT);
	Q_PROPERTY(QVariantMap properties READ properties NOTIFY propertiesChanged);
	Q_PROPERTY(qmlhost::pipewire::PwNodeAudio* audio READ audio NOTIFY audioChanged);
	Q_PROPERTY(bool ready READ isReady NOTIFY readyChanged);

public:
	PwNode(quint32 id, const NodeSnapshot& s, QObject* parent);

	[[nodiscard]] quint32 id() const { return this->mId; }
	[[nodiscard]] QString key() const { return this->mKey; }
	[[nodiscard]] QString name() const { return this->mName; }
	[[nodiscard]] QString description() const { return this->mDescription; }
	[[nodiscard]] QString nickname() const { return this->mNickname; }
	[[nodiscard]] bool isSink() const { return this->mIsSink; }
	[[nodiscard]] bool isStream() const { return this->mIsStream; }
	[[nodiscard]] int type() const { return this->mType; }
	[[nodiscard]] QVariantMap properties() const { return this->mProperties; }
	[[nodiscard]] PwNodeAudio* audio() const { return this->mAudio; }
	[[nodiscard]] bool isReady() const { return true; }

	void apply(const NodeSnapshot& s);

signals:
	void nameChanged();
	void descriptionChanged();
	void nicknameChanged();
	void propertiesChanged();
	void audioChanged();
	void readyChanged();

private:
	quint32 mId;
	QString mKey;
	QString mName;
	QString mDescription;
	QString mNickname;
	bool mIsSink;
	bool mIsStream;
	int mType;
	QVariantMap mProperties;
	PwNodeAudio* mAudio;
};

class PwLink: public QObject {
	Q_OBJECT;
	QML_NAMED_ELEMENT(PwLink);
	QML_UNCREATABLE("PwLink instances come from Pipewire");
	Q_PROPERTY(quint32 id READ id CONSTANT);
	Q_PROPERTY(qmlhost::pipewire::PwNode* target READ target CONSTANT);
	Q_PROPERTY(qmlhost::pipewire::PwNode* source READ source CONSTANT);
	Q_PROPERTY(int state READ state NOTIFY stateChanged);

public:
	PwLink(quint32 id, PwNode* source, PwNode* target, QObject* parent)
	    : QObject(parent), mId(id), mSource(source), mTarget(target) {}
	[[nodiscard]] quint32 id() const { return this->mId; }
	[[nodiscard]] PwNode* target() const { return this->mTarget; }
	[[nodiscard]] PwNode* source() const { return this->mSource; }
	[[nodiscard]] int state() const { return this->mState; }
	void setState(int state) {
		if (state == this->mState) return;
		this->mState = state;
		emit this->stateChanged();
	}

signals:
	void stateChanged();

private:
	quint32 mId;
	QPointer<PwNode> mSource;
	QPointer<PwNode> mTarget;
	int mState = 4; // Active
};

class PwLinkGroup: public QObject {
	Q_OBJECT;
	QML_NAMED_ELEMENT(PwLinkGroup);
	QML_UNCREATABLE("PwLinkGroup instances come from Pipewire");
	Q_PROPERTY(qmlhost::pipewire::PwNode* target READ target CONSTANT);
	Q_PROPERTY(qmlhost::pipewire::PwNode* source READ source CONSTANT);
	Q_PROPERTY(int state READ state NOTIFY stateChanged);

public:
	PwLinkGroup(PwNode* source, PwNode* target, QObject* parent): QObject(parent), mSource(source), mTarget(target) {}
	[[nodiscard]] PwNode* target() const { return this->mTarget; }
	[[nodiscard]] PwNode* source() const { return this->mSource; }
	[[nodiscard]] int state() const { return this->mState; }
	void setState(int state) {
		if (state == this->mState) return;
		this->mState = state;
		emit this->stateChanged();
	}

	QList<PwLink*> links;

signals:
	void stateChanged();

private:
	QPointer<PwNode> mSource;
	QPointer<PwNode> mTarget;
	int mState = 4;
};

class PwObjectTracker: public QObject {
	Q_OBJECT;
	QML_ELEMENT;
	Q_PROPERTY(QList<QObject*> objects READ objects WRITE setObjects NOTIFY objectsChanged);

public:
	explicit PwObjectTracker(QObject* parent = nullptr): QObject(parent) {}
	[[nodiscard]] QList<QObject*> objects() const { return this->mObjects; }
	void setObjects(const QList<QObject*>& objects) {
		if (objects == this->mObjects) return;
		this->mObjects = objects;
		emit this->objectsChanged();
	}

signals:
	void objectsChanged();

private:
	QList<QObject*> mObjects;
};

class WasapiBackend; // pipewire_wasapi.cpp, lives on the audio worker

// Process-wide service. GUI thread only.
class PipewireService: public QObject {
	Q_OBJECT;

public:
	static PipewireService* instance();

	[[nodiscard]] ObjectModel<PwNode>* nodes() { return &this->mNodes; }
	[[nodiscard]] ObjectModel<PwLink>* links() { return &this->mLinks; }
	[[nodiscard]] ObjectModel<PwLinkGroup>* linkGroups() { return &this->mLinkGroups; }
	[[nodiscard]] PwNode* defaultSink() const { return this->mDefaultSink; }
	[[nodiscard]] PwNode* defaultSource() const { return this->mDefaultSource; }
	[[nodiscard]] bool ready() const { return this->mReady; }
	void setPreferredDefault(PwNode* node, bool sink);

	// Called by PwNodeAudio setters (GUI thread).
	void sendVolume(PwNode* node, float volume, const QList<float>& volumes);
	void sendMute(PwNode* node, bool muted);

	// From the worker (any thread): full snapshot / light volume update.
	void postSnapshot(const AudioSnapshot& s);
	void postVolume(const QString& key, bool muted, float volume, const QList<float>& volumes);

	// Self-test: synchronous snapshot taken on the worker (empty in fake mode).
	AudioSnapshot snapshotBlocking();

signals:
	void defaultAudioSinkChanged();
	void defaultAudioSourceChanged();
	void readyChanged();

private:
	PipewireService();
	void apply(const AudioSnapshot& s);
	void applyFake();

	ObjectModel<PwNode> mNodes {this};
	ObjectModel<PwLink> mLinks {this};
	ObjectModel<PwLinkGroup> mLinkGroups {this};
	QHash<QString, quint32> mIds;
	quint32 mNextDeviceId = 40;
	quint32 mNextStreamId = 100;
	quint32 mNextLinkId = 500;
	QPointer<PwNode> mDefaultSink;
	QPointer<PwNode> mDefaultSource;
	bool mReady = false;
	bool mFake = false;
	WasapiBackend* mBackend = nullptr;
};

class PipewireQml: public QObject {
	Q_OBJECT;
	QML_NAMED_ELEMENT(Pipewire);
	QML_SINGLETON;
	Q_PROPERTY(UntypedObjectModel* nodes READ nodes CONSTANT);
	Q_PROPERTY(UntypedObjectModel* links READ links CONSTANT);
	Q_PROPERTY(UntypedObjectModel* linkGroups READ linkGroups CONSTANT);
	Q_PROPERTY(qmlhost::pipewire::PwNode* defaultAudioSink READ defaultAudioSink NOTIFY defaultAudioSinkChanged);
	Q_PROPERTY(qmlhost::pipewire::PwNode* defaultAudioSource READ defaultAudioSource NOTIFY defaultAudioSourceChanged);
	Q_PROPERTY(qmlhost::pipewire::PwNode* preferredDefaultAudioSink READ defaultAudioSink WRITE setPreferredSink NOTIFY preferredDefaultAudioSinkChanged);
	Q_PROPERTY(qmlhost::pipewire::PwNode* preferredDefaultAudioSource READ defaultAudioSource WRITE setPreferredSource NOTIFY preferredDefaultAudioSourceChanged);
	Q_PROPERTY(bool ready READ ready NOTIFY readyChanged);

public:
	explicit PipewireQml(QObject* parent = nullptr);
	[[nodiscard]] UntypedObjectModel* nodes() const { return PipewireService::instance()->nodes(); }
	[[nodiscard]] UntypedObjectModel* links() const { return PipewireService::instance()->links(); }
	[[nodiscard]] UntypedObjectModel* linkGroups() const { return PipewireService::instance()->linkGroups(); }
	[[nodiscard]] PwNode* defaultAudioSink() const { return PipewireService::instance()->defaultSink(); }
	[[nodiscard]] PwNode* defaultAudioSource() const { return PipewireService::instance()->defaultSource(); }
	void setPreferredSink(PwNode* node) { PipewireService::instance()->setPreferredDefault(node, true); }
	void setPreferredSource(PwNode* node) { PipewireService::instance()->setPreferredDefault(node, false); }
	[[nodiscard]] bool ready() const { return PipewireService::instance()->ready(); }

signals:
	void defaultAudioSinkChanged();
	void defaultAudioSourceChanged();
	void preferredDefaultAudioSinkChanged();
	void preferredDefaultAudioSourceChanged();
	void readyChanged();
};

} // namespace qmlhost::pipewire
