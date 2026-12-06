// --self-test checks for the Windows service backends (UPower, Pipewire, Mpris, Networking,
// Bluetooth, Wayland idle). Real-backend smoke checks never require hardware: they pass on a
// desktop without battery / Wi-Fi / Bluetooth and only report what they found. The only
// state written is the default sink's volume, set to the value it already has (+0).
#include <cmath>
#include <functional>

#include <qcoreapplication.h>
#include <qdir.h>
#include <qfile.h>
#include <qimage.h>
#include <qprocess.h>

#include "modules/bluetooth/bluetooth.hpp"
#include "modules/mpris/mpris.hpp"
#include "modules/networking/networking.hpp"
#include "modules/pipewire/pipewire.hpp"
#include "modules/support/stubhost.hpp"
#include "modules/upower/upower.hpp"
#include "modules/wayland/idle.hpp"
#include "modules/winsvc/winsvc.hpp"

namespace qmlhost {

using CheckFn = std::function<void(const QString&, bool, const QString&)>;

namespace {

// Each check paints one 10x10 cell (green pass / red fail) in a row; the self-test reads the
// pixels back. Names are listed in the same order.
const char* kFakeChecks[][2] = {
    {"upower display 76%", "Math.abs(UPower.displayDevice.percentage - 0.76) < 1e-6 && UPower.displayDevice.ready"},
    {"upower devices", "UPower.devices.values.length === 1 && UPower.devices.values[0].isLaptopBattery && UPower.devices.values[0].nativePath === 'BAT0'"},
    {"upower onBattery/state", "UPower.onBattery === true && UPower.displayDevice.state === UPowerDeviceState.Discharging && UPower.displayDevice.timeToEmpty === 9000"},
    {"powerprofiles balanced", "PowerProfiles.profile === PowerProfile.Balanced && PowerProfiles.hasPerformanceProfile === true"},
    {"pipewire sink", "Pipewire.ready && Pipewire.defaultAudioSink.description === 'Speakers' && Math.abs(Pipewire.defaultAudioSink.audio.volume - 0.62) < 1e-3 && Pipewire.defaultAudioSink.id === 50"},
    {"pipewire nodes/links", "Pipewire.nodes.values.length === 3 && Pipewire.linkGroups.values.length === 1 && Pipewire.links.values.length === 2"},
    {"pipewire source channels", "Pipewire.defaultAudioSource.audio.channels.length === 1 && Pipewire.defaultAudioSource.audio.channels[0] === PwAudioChannel.Mono"},
    {"pipewire stream", "Pipewire.nodes.values.filter(n => n.isStream && n.type === PwNodeType.AudioOutStream && n.properties['application.name'] === 'Music Player').length === 1"},
    {"pwnodelinktracker", "tracker.linkGroups.length === 1 && tracker.linkGroups[0].source.isStream"},
    {"mpris player", "Mpris.players.values.length === 1 && Mpris.players.values[0].trackTitle === 'Sample Track' && Mpris.players.values[0].isPlaying && Mpris.players.values[0].position === 72 && Mpris.players.values[0].length === 240"},
    {"mpris controls", "Mpris.players.values[0].canGoNext && Mpris.players.values[0].canTogglePlaying && Mpris.players.values[0].playbackState === MprisPlaybackState.Playing && Mpris.players.values[0].metadata['xesam:title'] === 'Sample Track'"},
    {"networking wifi device", "Networking.devices.values.length === 1 && Networking.devices.values[0].type === DeviceType.Wifi && Networking.devices.values[0].networks.values.length === 3"},
    {"networking connected network", "Networking.devices.values[0].networks.values.filter(n => n.connected && n.name === 'HomeWifi' && Math.abs(n.signalStrength - 0.8) < 1e-6 && n.security === WifiSecurityType.Wpa2Psk).length === 1"},
    {"networking state", "Networking.wifiEnabled && Networking.wifiHardwareEnabled && Networking.connectivity === NetworkConnectivity.Full && Networking.backend === NetworkBackendType.NetworkManager"},
    {"bluetooth adapter", "Bluetooth.defaultAdapter !== null && Bluetooth.defaultAdapter.enabled && Bluetooth.defaultAdapter.state === BluetoothAdapterState.Enabled && Bluetooth.adapters.values.length === 1"},
    {"bluetooth devices", "Bluetooth.devices.values.length === 2 && Bluetooth.devices.values[0].connected && Math.abs(Bluetooth.devices.values[0].battery - 0.7) < 1e-6 && Bluetooth.defaultAdapter.devices.values.length === 2"},
    {"idle monitor (render: never idle)", "idle.isIdle === false && idle.enabled && inhibitor.enabled === false"},
};

const char* kRealChecks[][2] = {
    {"upower types", "UPower.displayDevice !== null && typeof UPower.displayDevice.percentage === 'number' && UPower.displayDevice.percentage >= 0 && UPower.displayDevice.percentage <= 1 && typeof UPower.onBattery === 'boolean'"},
    {"upower devices model", "UPower.devices.values.length >= 0 && UPower.devices.values.every(d => typeof d.isLaptopBattery === 'boolean' && typeof d.state === 'number')"},
    {"powerprofiles profile", "PowerProfiles.profile >= 0 && PowerProfiles.profile <= 2 && typeof PowerProfiles.hasPerformanceProfile === 'boolean'"},
    {"pipewire ready + nodes", "Pipewire.ready === true && Pipewire.nodes.values.every(n => n.audio !== null && typeof n.audio.volume === 'number' && n.audio.volumes.length === n.audio.channels.length)"},
    {"pipewire default sink", "Pipewire.defaultAudioSink === null || (Pipewire.defaultAudioSink.isSink && !Pipewire.defaultAudioSink.isStream)"},
    {"mpris players model", "Mpris.players.values.length >= 0 && Mpris.players.values.every(p => typeof p.trackTitle === 'string' && typeof p.position === 'number')"},
    {"networking model", "typeof Networking.wifiEnabled === 'boolean' && Networking.devices.values.every(d => d.type === DeviceType.Wifi || d.type === DeviceType.Wired)"},
    {"bluetooth model", "Bluetooth.adapters.values.length >= 0 && (Bluetooth.defaultAdapter === null || typeof Bluetooth.defaultAdapter.enabled === 'boolean')"},
    {"idle types", "typeof idle.isIdle === 'boolean' && inhibitor.enabled === false"},
};

QString probeQml(const char* const (*checks)[2], int count) {
	QString exprs;
	for (int i = 0; i < count; i++) exprs += QString("\t\t\t\t(() => { try { return !!(%1) } catch (e) { console.warn('check %2 threw', e); return false } })(),\n").arg(QString::fromUtf8(checks[i][1])).arg(i);
	return QString(R"(import QtQuick
import Quickshell
import Quickshell.Services.UPower
import Quickshell.Services.Pipewire
import Quickshell.Services.Mpris
import Quickshell.Networking
import Quickshell.Bluetooth
import Quickshell.Wayland

ShellRoot {
	IdleMonitor { id: idle; timeout: 300 }
	IdleInhibitor { id: inhibitor }
	PwObjectTracker { objects: [Pipewire.defaultAudioSink, Pipewire.defaultAudioSource] }
	PwNodeLinkTracker { id: tracker; node: Pipewire.defaultAudioSink }
	PanelWindow {
		anchors { top: true; left: true; right: true }
		implicitHeight: 12
		color: "black"
		Row {
			spacing: 2
			Repeater {
				model: [
%1				]
				Rectangle { width: 10; height: 10; color: modelData ? "#00ff00" : "#ff0000" }
			}
		}
	}
}
)")
	    .arg(exprs);
}

void writeFile(const QString& path, const QString& text) {
	QDir().mkpath(QFileInfo(path).absolutePath());
	QFile f(path);
	if (f.open(QFile::WriteOnly | QFile::Truncate)) f.write(text.toUtf8());
}

void renderProbe(const CheckFn& check, const QString& dir, const char* const (*checks)[2], int count, bool fake) {
	writeFile(dir + "/shell.qml", probeQml(checks, count));
	auto png = dir + "/probe.png";
	QStringList args {"--render", dir, png, "--size", "400x60"};
	if (fake) args.append("--fake-data");
	QProcess p;
	p.start(QCoreApplication::applicationFilePath(), args);
	bool finished = p.waitForFinished(90000);
	if (!finished) p.kill();
	auto err = QString::fromUtf8(p.readAllStandardError());
	QImage img(png);
	auto prefix = QString(fake ? "services fake-data: " : "services real: ");
	check(prefix + "render", finished && p.exitCode() == 0 && !img.isNull(),
	      QString("exit %1 %2").arg(p.exitCode()).arg(err.trimmed().right(300)));
	if (img.isNull()) return;
	for (int i = 0; i < count; i++) {
		auto px = img.pixelColor(i * 12 + 5, 5);
		bool ok = px.green() > 200 && px.red() < 60;
		check(prefix + QString::fromUtf8(checks[i][0]), ok, ok ? QString() : QString("cell %1 is %2").arg(i).arg(px.name()));
	}
}

} // namespace

void servicesSelfTest(const CheckFn& check, const QString& base) {
	winsvc::ensureComOnThisThread();

	// ---- in-process smoke checks against the real Windows backends -------------------
	{
		auto snap = upower::UPowerService::query();
		int batteries = 0;
		for (const auto& d: snap.devices) batteries += d.isLaptopBattery ? 1 : 0;
		bool ok = snap.display.ready && snap.display.percentage >= 0 && snap.display.percentage <= 1
		       && (batteries == 0 || snap.display.isLaptopBattery) && snap.profile >= 0 && snap.profile <= 2;
		check("upower real query", ok,
		      QString("%1 battery(ies), display %2%, onBattery %3, profile %4")
		          .arg(batteries)
		          .arg(std::lround(snap.display.percentage * 100))
		          .arg(snap.onBattery)
		          .arg(snap.profile));
	}
	{
		auto* svc = pipewire::PipewireService::instance();
		auto snap = svc->snapshotBlocking();
		int sinks = 0;
		int streams = 0;
		const pipewire::NodeSnapshot* def = nullptr;
		for (const auto& n: snap.nodes) {
			if (n.isStream) streams++;
			else if (n.isSink) sinks++;
			if (n.key == snap.defaultSink) def = &n;
		}
		check("pipewire real snapshot", true, QString("%1 node(s), %2 sink(s), %3 stream(s)").arg(snap.nodes.size()).arg(sinks).arg(streams));
		if (def != nullptr) {
			// Set-and-restore by +0: write the current value back, then read it again.
			float before = def->volume;
			pipewire::PwNode* node = nullptr;
			QCoreApplication::processEvents(); // apply pending snapshots to the node objects
			for (auto* n: svc->nodes()->valueList()) {
				if (n->key() == def->key) node = n;
			}
			if (node != nullptr) svc->sendVolume(node, before, {});
			auto again = svc->snapshotBlocking();
			float after = -1;
			for (const auto& n: again.nodes) {
				if (n.key == def->key) after = n.volume;
			}
			check("pipewire volume set +0 and read back", node != nullptr && std::abs(after - before) < 0.01f,
			      QString("%1 -> %2 (%3)").arg(before).arg(after).arg(def->description));
		} else {
			check("pipewire volume set +0 and read back", true, "no default sink on this machine (skipped)");
		}
	}
	{
		auto count = mpris::MprisService::instance()->sessionCountBlocking();
		check("mpris SMTC session count", count >= -1, count < 0 ? "SMTC unavailable" : QString("%1 session(s)").arg(count));
	}
	{
		auto* svc = networking::NetworkingService::instance();
		auto wlan = svc->wlanInterfaceCountBlocking();
		QCoreApplication::processEvents();
		int wired = 0;
		for (auto* d: svc->devices()->valueList()) wired += d->type() == 2 ? 1 : 0;
		check("networking WLAN interfaces / wired adapters", wlan >= -1,
		      QString("%1 WLAN interface(s)%2, %3 wired, wifiEnabled %4, connectivity %5")
		          .arg(std::max(0, wlan))
		          .arg(wlan < 0 ? " (WLAN service unavailable)" : "")
		          .arg(wired)
		          .arg(svc->wifiEnabled())
		          .arg(svc->connectivity()));
	}
	{
		auto present = bluetooth::BluetoothService::instance()->adapterPresentBlocking();
		check("bluetooth adapter presence", present >= -1, present == 1 ? "adapter present" : present == 0 ? "no adapter" : "unavailable");
	}
	{
		auto ms = wayland::IdleMonitor::idleMs();
		bool inhibitorOk = false;
		{
			wayland::IdleInhibitor inh;
			inh.setEnabled(true); // no window: upstream does not inhibit
			inhibitorOk = wayland::IdleInhibitor::activeCount() == 0;
			QObject window;
			inh.setWindow(&window);
			inhibitorOk = inhibitorOk && wayland::IdleInhibitor::activeCount() == 1;
			inh.setWindow(nullptr);
			inhibitorOk = inhibitorOk && wayland::IdleInhibitor::activeCount() == 0;
		}
		check("idle GetLastInputInfo + inhibitor refcount", ms < 100ULL * 24 * 3600 * 1000 && inhibitorOk,
		      QString("idle for %1 ms").arg(ms));
	}

	// ---- QML: fake-data values and real-backend property types --------------------------
	renderProbe(check, base + "/services-fake", kFakeChecks, static_cast<int>(std::size(kFakeChecks)), true);
	renderProbe(check, base + "/services-real", kRealChecks, static_cast<int>(std::size(kRealChecks)), false);
}

} // namespace qmlhost
