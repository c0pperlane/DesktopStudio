#include "pipewire.hpp"

#include <algorithm>

#include <qloggingcategory.h>

#include "modules/support/stubhost.hpp"
#include "modules/winsvc/winsvc.hpp"
#include "wasapi.hpp"

Q_LOGGING_CATEGORY(logPw, "qmlhost.pipewire", QtInfoMsg);

namespace qmlhost::pipewire {

namespace {
// PwNodeType flags and PwAudioChannel values (see the QML enum holders).
constexpr int kAudioSink = 17;
constexpr int kAudioSource = 9;
constexpr int kAudioOutStream = 21;
constexpr int kAudioInStream = 13;
constexpr int kFL = 3;
constexpr int kFR = 4;
constexpr int kMono = 2;
constexpr int kLinkActive = 4;
constexpr int kLinkPaused = 3;
} // namespace

// ---- PwNodeAudio ------------------------------------------------------------------------

PwNodeAudio::PwNodeAudio(PwNode* node): QObject(node), mNode(node) {}

void PwNodeAudio::setMuted(bool muted) {
	if (muted == this->mMuted) return;
	this->mMuted = muted;
	emit this->mutedChanged();
	PipewireService::instance()->sendMute(this->mNode, muted);
}

void PwNodeAudio::setVolume(float volume) {
	volume = std::clamp(volume, 0.0f, 1.0f);
	if (volume == this->mVolume) return;
	// Scale every channel proportionately (upstream semantics).
	QList<float> vols = this->mVolumes;
	if (this->mVolume > 0.0001f) {
		for (auto& v: vols) v = std::clamp(v * volume / this->mVolume, 0.0f, 1.0f);
	} else {
		for (auto& v: vols) v = volume;
	}
	this->mVolume = volume;
	this->mVolumes = vols;
	emit this->volumeChanged();
	emit this->volumesChanged();
	PipewireService::instance()->sendVolume(this->mNode, volume, {});
}

void PwNodeAudio::setVolumes(const QList<float>& volumes) {
	if (volumes == this->mVolumes) return;
	if (volumes.size() != this->mChannels.size()) {
		qCWarning(logPw) << "pipewire: volumes length" << volumes.size() << "does not match channels" << this->mChannels.size();
		return;
	}
	QList<float> clamped;
	float sum = 0;
	for (auto v: volumes) {
		clamped.append(std::clamp(v, 0.0f, 1.0f));
		sum += clamped.last();
	}
	this->mVolumes = clamped;
	this->mVolume = clamped.isEmpty() ? 0 : sum / clamped.size();
	emit this->volumeChanged();
	emit this->volumesChanged();
	PipewireService::instance()->sendVolume(this->mNode, this->mVolume, clamped);
}

void PwNodeAudio::apply(bool muted, float volume, const QList<int>& channels, const QList<float>& volumes) {
	if (muted != this->mMuted) {
		this->mMuted = muted;
		emit this->mutedChanged();
	}
	if (channels != this->mChannels) {
		this->mChannels = channels;
		emit this->channelsChanged();
	}
	if (volume != this->mVolume || volumes != this->mVolumes) {
		const bool volChanged = volume != this->mVolume;
		this->mVolume = volume;
		this->mVolumes = volumes;
		if (volChanged) emit this->volumeChanged();
		emit this->volumesChanged();
	}
}

// ---- PwNode -----------------------------------------------------------------------------

PwNode::PwNode(quint32 id, const NodeSnapshot& s, QObject* parent)
    : QObject(parent)
    , mId(id)
    , mKey(s.key)
    , mIsSink(s.isSink)
    , mIsStream(s.isStream)
    , mType(s.type) {
	this->mAudio = new PwNodeAudio(this);
	this->apply(s);
}

void PwNode::apply(const NodeSnapshot& s) {
	if (s.name != this->mName) {
		this->mName = s.name;
		emit this->nameChanged();
	}
	if (s.description != this->mDescription) {
		this->mDescription = s.description;
		emit this->descriptionChanged();
	}
	if (s.nickname != this->mNickname) {
		this->mNickname = s.nickname;
		emit this->nicknameChanged();
	}
	if (s.properties != this->mProperties) {
		this->mProperties = s.properties;
		emit this->propertiesChanged();
	}
	this->mAudio->apply(s.muted, s.volume, s.channels, s.volumes);
}

// ---- PipewireService --------------------------------------------------------------------

PipewireService* PipewireService::instance() {
	static auto* svc = new PipewireService(); // NOLINT: process lifetime, shared by engines
	return svc;
}

PipewireService::PipewireService() {
	this->mFake = stubConfig().fakeData;
	if (this->mFake) {
		this->applyFake();
		return;
	}
	this->mBackend = WasapiBackend::create(this);
	// The first snapshot is taken synchronously on the worker (a few ms) so the first frame
	// already shows the real devices.
	if (this->mBackend) this->apply(this->mBackend->snapshotBlocking());
}

AudioSnapshot PipewireService::snapshotBlocking() {
	if (this->mBackend == nullptr) return {};
	return this->mBackend->snapshotBlocking();
}

void PipewireService::postSnapshot(const AudioSnapshot& s) {
	winsvc::toGui(this, [this, s] { this->apply(s); });
}

void PipewireService::postVolume(const QString& key, bool muted, float volume, const QList<float>& volumes) {
	winsvc::toGui(this, [this, key, muted, volume, volumes] {
		for (auto* n: this->mNodes.valueList()) {
			if (n->key() == key) n->audio()->apply(muted, volume, n->audio()->channels(), volumes);
		}
	});
}

void PipewireService::sendVolume(PwNode* node, float volume, const QList<float>& volumes) {
	if (this->mBackend == nullptr || node == nullptr) return;
	this->mBackend->setVolume(node->key(), volume, volumes);
}

void PipewireService::sendMute(PwNode* node, bool muted) {
	if (this->mBackend == nullptr || node == nullptr) return;
	this->mBackend->setMute(node->key(), muted);
}

void PipewireService::setPreferredDefault(PwNode* node, bool sink) {
	if (node == nullptr || node->isStream() || node->isSink() != sink) return;
	if (this->mFake) {
		auto& slot = sink ? this->mDefaultSink : this->mDefaultSource;
		if (slot == node) return;
		slot = node;
		if (sink) emit this->defaultAudioSinkChanged();
		else emit this->defaultAudioSourceChanged();
		return;
	}
	if (this->mBackend) this->mBackend->setDefault(node->key());
}

void PipewireService::apply(const AudioSnapshot& s) {
	// Nodes, diffed by key so objects keep their identity.
	QHash<QString, PwNode*> old;
	for (auto* n: this->mNodes.valueList()) old.insert(n->key(), n);
	QList<PwNode*> next;
	for (const auto& ns: s.nodes) {
		auto* n = old.value(ns.key);
		if (n != nullptr && (n->isSink() != ns.isSink || n->isStream() != ns.isStream || n->type() != ns.type)) n = nullptr;
		if (n == nullptr) {
			auto id = this->mIds.value(ns.key);
			if (id == 0) {
				id = ns.isStream ? this->mNextStreamId++ : this->mNextDeviceId++;
				this->mIds.insert(ns.key, id);
			}
			n = new PwNode(id, ns, this);
		} else {
			n->apply(ns);
		}
		next.append(n);
	}

	// Defaults first, so bindings never see a dangling node.
	PwNode* sink = nullptr;
	PwNode* source = nullptr;
	for (auto* n: next) {
		if (n->key() == s.defaultSink) sink = n;
		if (n->key() == s.defaultSource) source = n;
	}
	if (sink != this->mDefaultSink) {
		this->mDefaultSink = sink;
		emit this->defaultAudioSinkChanged();
	}
	if (source != this->mDefaultSource) {
		this->mDefaultSource = source;
		emit this->defaultAudioSourceChanged();
	}

	// Link groups: one per stream, stream -> endpoint (playback) or endpoint -> stream.
	QList<PwLinkGroup*> groups;
	QList<PwLink*> links;
	auto oldGroups = this->mLinkGroups.valueList();
	for (const auto& ns: s.nodes) {
		if (!ns.isStream) continue;
		PwNode* stream = nullptr;
		PwNode* endpoint = nullptr;
		for (auto* n: next) {
			if (n->key() == ns.key) stream = n;
			if (n->key() == ns.endpointKey) endpoint = n;
		}
		if (stream == nullptr || endpoint == nullptr) continue;
		auto* src = ns.isSink ? stream : endpoint;
		auto* dst = ns.isSink ? endpoint : stream;
		PwLinkGroup* g = nullptr;
		for (auto* og: oldGroups) {
			if (og->source() == src && og->target() == dst) g = og;
		}
		if (g == nullptr) {
			g = new PwLinkGroup(src, dst, this);
			auto count = std::max<qsizetype>(1, std::min<qsizetype>(2, ns.channels.size()));
			for (qsizetype i = 0; i < count; i++) g->links.append(new PwLink(this->mNextLinkId++, src, dst, g));
		}
		auto state = ns.active ? kLinkActive : kLinkPaused;
		g->setState(state);
		for (auto* l: g->links) l->setState(state);
		groups.append(g);
		links.append(g->links);
	}

	auto oldNodes = this->mNodes.valueList();
	this->mLinks.diffUpdate(links);
	this->mLinkGroups.diffUpdate(groups);
	this->mNodes.diffUpdate(next);
	for (auto* g: oldGroups) {
		if (!groups.contains(g)) g->deleteLater();
	}
	for (auto* n: oldNodes) {
		if (!next.contains(n)) n->deleteLater();
	}
	if (!this->mReady) {
		this->mReady = true;
		emit this->readyChanged();
	}
}

void PipewireService::applyFake() {
	AudioSnapshot s;
	NodeSnapshot sink;
	sink.key = "alsa_output.speakers";
	sink.name = "alsa_output.speakers";
	sink.description = "Speakers";
	sink.nickname = "Speakers";
	sink.isSink = true;
	sink.type = kAudioSink;
	sink.properties = {{"node.name", sink.name}, {"node.description", "Speakers"}, {"media.class", "Audio/Sink"},
	                   {"device.icon-name", "audio-speakers"}};
	sink.volume = 0.62f;
	sink.channels = {kFL, kFR};
	sink.volumes = {0.62f, 0.62f};
	NodeSnapshot source;
	source.key = "alsa_input.microphone";
	source.name = "alsa_input.microphone";
	source.description = "Microphone";
	source.nickname = "Microphone";
	source.type = kAudioSource;
	source.properties = {{"node.name", source.name}, {"node.description", "Microphone"}, {"media.class", "Audio/Source"},
	                     {"device.icon-name", "audio-input-microphone"}};
	source.volume = 0.8f;
	source.channels = {kMono};
	source.volumes = {0.8f};
	NodeSnapshot stream;
	stream.key = "music-player";
	stream.name = "music-player";
	stream.isSink = true;
	stream.isStream = true;
	stream.type = kAudioOutStream;
	stream.properties = {{"node.name", "music-player"}, {"media.class", "Stream/Output/Audio"},
	                     {"application.name", "Music Player"}, {"application.icon-name", "audio-x-generic"},
	                     {"media.name", "Sample Track"}};
	stream.volume = 1;
	stream.channels = {kFL, kFR};
	stream.volumes = {1, 1};
	stream.endpointKey = sink.key;
	stream.active = true;
	(void) kAudioInStream;
	this->mIds = {{sink.key, 50}, {source.key, 51}, {stream.key, 60}};
	this->mNextLinkId = 70;
	s.nodes = {sink, source, stream};
	s.defaultSink = sink.key;
	s.defaultSource = source.key;
	this->apply(s);
}

// ---- Pipewire singleton -----------------------------------------------------------------

PipewireQml::PipewireQml(QObject* parent): QObject(parent) {
	auto* svc = PipewireService::instance();
	QObject::connect(svc, &PipewireService::defaultAudioSinkChanged, this, &PipewireQml::defaultAudioSinkChanged);
	QObject::connect(svc, &PipewireService::defaultAudioSourceChanged, this, &PipewireQml::defaultAudioSourceChanged);
	QObject::connect(svc, &PipewireService::readyChanged, this, &PipewireQml::readyChanged);
}

} // namespace qmlhost::pipewire
