#pragma once
// WASAPI / Core Audio backend for Quickshell.Services.Pipewire (implementation in wasapi.cpp).
// All COM objects live on one MTA worker thread; the public methods may be called from the
// GUI thread and only post work there.

#include <qlist.h>
#include <qstring.h>

#include "pipewire.hpp"

namespace qmlhost::pipewire {

class WasapiBackend {
public:
	// nullptr if Core Audio is unavailable (logged).
	static WasapiBackend* create(PipewireService* service);
	virtual ~WasapiBackend() = default;

	virtual AudioSnapshot snapshotBlocking() = 0;
	virtual void setVolume(const QString& key, float volume, const QList<float>& volumes) = 0;
	virtual void setMute(const QString& key, bool muted) = 0;
	// Makes the endpoint the default for every role (IPolicyConfig, guarded).
	virtual void setDefault(const QString& key) = 0;
};

} // namespace qmlhost::pipewire
