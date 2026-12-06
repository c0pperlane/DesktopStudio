#include "dsaudiofeed.hpp"

#include <qcoreapplication.h>
#include <qdeadlinetimer.h>
#include <qdir.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qmutex.h>
#include <qsavefile.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

#include <windows.h>
// windows.h first
#include <tlhelp32.h>

#include "modules/support/stubhost.hpp"

namespace caelestia::shell::services::dsaudio {

namespace {

DWORD findMediaPid() {
	HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snap == INVALID_HANDLE_VALUE) return 0;
	PROCESSENTRY32W pe {};
	pe.dwSize = sizeof(pe);
	DWORD pid = 0;
	for (auto ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
		if (_wcsicmp(pe.szExeFile, L"Media.exe") == 0) {
			pid = pe.th32ProcessID;
			break;
		}
	}
	CloseHandle(snap);
	return pid;
}

struct MediaPidScanner {
	std::atomic<DWORD> pid {0};
	std::mutex mutex;
	std::condition_variable cv;
	bool started = false;
	bool requested = false;
	bool stopping = false;
	std::thread worker;

	~MediaPidScanner() { stop(); }

	void trigger() {
		{
			std::lock_guard lock(mutex);
			if (stopping) return;
			if (!started) {
				started = true;
				if (auto* app = QCoreApplication::instance()) {
					QObject::connect(app, &QCoreApplication::aboutToQuit, app, [this] { stop(); });
				}
				worker = std::thread([this] { run(); });
			}
			requested = true;
		}
		cv.notify_one();
	}

	void stop() {
		{
			std::lock_guard lock(mutex);
			if (!started || stopping) return;
			stopping = true;
		}
		cv.notify_all();
		if (worker.joinable()) worker.join();
	}

private:
	void run() {
		for (;;) {
			{
				std::unique_lock lock(mutex);
				cv.wait(lock, [this] { return requested || stopping; });
				if (stopping) break;
				requested = false;
			}
			pid.store(findMediaPid(), std::memory_order_release);
		}
	}
};

MediaPidScanner& mediaPidScanner() {
	static MediaPidScanner s;
	return s;
}

struct Mapping {
	QMutex mutex;
	HANDLE handle = nullptr;
	HANDLE process = nullptr; // the Media.exe that owns the mapping (SYNCHRONIZE)
	const volatile BYTE* view = nullptr;
	QDeadlineTimer retry;

	void close() {
		if (view) UnmapViewOfFile(const_cast<BYTE*>(view));
		if (handle) CloseHandle(handle);
		if (process) CloseHandle(process);
		view = nullptr;
		handle = nullptr;
		process = nullptr;
	}

	bool open() {
		// Media.exe exits when nothing needs it; a new one publishes under a new name.
		if (view && process && WaitForSingleObject(process, 0) != WAIT_TIMEOUT) {
			close();
			mediaPidScanner().pid.store(0, std::memory_order_release);
		}
		if (view) return true;
		DWORD pid = mediaPidScanner().pid.load(std::memory_order_acquire);
		if (pid == 0) {
			if (retry.hasExpired()) {
				retry.setRemainingTime(2000);
				mediaPidScanner().trigger();
			}
			return false;
		}
		auto name = L"Local\\DesktopStudio.Audio." + std::to_wstring(pid);
		handle = OpenFileMappingW(FILE_MAP_READ, FALSE, name.c_str());
		if (!handle) {
			mediaPidScanner().pid.store(0, std::memory_order_release);
			if (retry.hasExpired()) {
				retry.setRemainingTime(2000);
				mediaPidScanner().trigger();
			}
			return false;
		}
		view = static_cast<const volatile BYTE*>(MapViewOfFile(handle, FILE_MAP_READ, 0, 0, 256));
		if (!view) {
			close();
			return false;
		}
		process = OpenProcess(SYNCHRONIZE, FALSE, pid);
		return true;
	}
};

Mapping& mapping() {
	static Mapping m;
	return m;
}

// Media.exe runs only while something asks for it. In QML exclusive mode no Desktop Studio
// widget does, so the first read registers this process as a consumer (consumerFile(), read by
// Runtime.exe's readMediaConsumers) and removes the file at exit; a crashed host's file is
// cleaned up by the runtime. Nothing is written without Desktop Studio's media-session folder,
// under --render, in the self-test (QMLHOST_SHIM_DRYRUN=1) or with QMLHOST_NO_MEDIA_CONSUMER=1.
std::atomic<bool> gRegistered {false}; // NOLINT

void registerConsumer() {
	if (gRegistered.exchange(true)) return;
	if (qmlhost::stubConfig().renderMode || qEnvironmentVariableIntValue("QMLHOST_SHIM_DRYRUN") == 1
	    || qEnvironmentVariableIntValue("QMLHOST_NO_MEDIA_CONSUMER") == 1)
		return;
	auto file = consumerFile();
	if (file.isEmpty() || !QFileInfo(QFileInfo(file).absolutePath()).isDir()) return;
	QSaveFile out(file);
	if (!out.open(QIODevice::WriteOnly)) return;
	out.write(QByteArray(R"({"pid":)") + QByteArray::number(static_cast<qulonglong>(GetCurrentProcessId()))
	          + QByteArray(R"(,"visualizer":true,"media":false,"client":"QmlHost"})"));
	if (!out.commit()) return;
	if (auto* app = QCoreApplication::instance()) {
		QObject::connect(app, &QCoreApplication::aboutToQuit, app, [file] { QFile::remove(file); });
	}
}

} // namespace

QString consumerFile() {
	auto layout = qEnvironmentVariable("DESKTOPSTUDIO_LAYOUT");
	QString home;
	if (!layout.isEmpty()) home = QFileInfo(QDir::fromNativeSeparators(layout)).absolutePath();
	else if (auto local = qEnvironmentVariable("LOCALAPPDATA"); !local.isEmpty()) home = QDir::fromNativeSeparators(local) + QStringLiteral("/DesktopStudio");
	if (home.isEmpty()) return {};
	return home + QStringLiteral("/media-session/consumer-%1.json").arg(GetCurrentProcessId());
}

namespace {

Frame fakeFrame() {
	Frame f;
	for (int i = 0; i < 32; i++) {
		auto x = static_cast<double>(i) / 31.0;
		auto v = 0.85 * std::exp(-3.0 * x) + 0.25 * (0.5 + 0.5 * std::sin(x * 17.0));
		f.bands[static_cast<size_t>(i)] = static_cast<std::uint8_t>(std::clamp(v, 0.0, 1.0) * 255.0);
	}
	for (int i = 0; i < 128; i++)
		f.wave[static_cast<size_t>(i)] = static_cast<std::uint8_t>(128 + 60 * std::sin(i * 0.3) * std::sin(i * 0.05));
	return f;
}

} // namespace

Frame readFrame() {
	if (qmlhost::stubConfig().fakeData) return fakeFrame();
	registerConsumer();
	Frame f;
	f.wave.fill(128);
	auto& m = mapping();
	QMutexLocker lock(&m.mutex);
	if (!m.open()) return f;
	for (int attempt = 0; attempt < 3; attempt++) {
		const DWORD before = *reinterpret_cast<const volatile DWORD*>(m.view);
		MemoryBarrier();
		for (size_t i = 0; i < 32; i++) f.bands[i] = m.view[4 + i];
		for (size_t i = 0; i < 128; i++) f.wave[i] = m.view[36 + i];
		MemoryBarrier();
		if (before == *reinterpret_cast<const volatile DWORD*>(m.view)) {
			f.live = true;
			return f;
		}
	}
	return f;
}

QList<double> bandsToBars(const Frame& frame, int bars) {
	QList<double> out(std::max(bars, 0), 0.0);
	if (bars <= 0) return out;
	for (int i = 0; i < bars; i++) {
		// Linear interpolation across the 32 bands.
		auto pos = bars == 1 ? 0.0 : static_cast<double>(i) * 31.0 / static_cast<double>(bars - 1);
		auto lo = static_cast<int>(std::floor(pos));
		auto hi = std::min(lo + 1, 31);
		auto t = pos - lo;
		auto v = (frame.bands[static_cast<size_t>(lo)] * (1.0 - t) + frame.bands[static_cast<size_t>(hi)] * t) / 255.0;
		out[i] = std::clamp(v, 0.0, 1.0);
	}
	return out;
}

} // namespace caelestia::shell::services::dsaudio
