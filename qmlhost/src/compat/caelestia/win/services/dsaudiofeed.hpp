#pragma once
// Desktop Studio visualiser feed: replaces caelestia's PipeWire AudioCollector + libcava.
//
// Media.exe (media\Audio.cs) publishes a 256-byte mapping "Local\DesktopStudio.Audio.<pid>":
//   [0..4)   DWORD sequence (odd while writing, seqlock style; read is retried on change)
//   [4..36)  32 spectrum bands, 0..255
//   [36..164) 128 waveform samples, 128 = silence
// When no Media.exe runs the feed reports silence (zeros). Under --render --fake-data it
// returns a fixed synthetic spectrum so screenshots are deterministic.

#include <qlist.h>
#include <qstring.h>

#include <array>
#include <cstdint>

namespace caelestia::shell::services::dsaudio {

struct Frame {
	std::array<std::uint8_t, 32> bands {};
	std::array<std::uint8_t, 128> wave {};
	bool live = false; // true when read from a running Media.exe
};

// Latest frame (cheap; reopens the mapping at most every 2 s while Media.exe is absent). The
// first call registers this process as a Media.exe consumer (dsaudiofeed.cpp), so the runtime
// starts Media.exe for the feed even when no Desktop Studio widget needs it (exclusive mode).
Frame readFrame();

// <Desktop Studio home>/media-session/consumer-<pid>.json ("" without a home).
QString consumerFile();

// Resamples the 32 bands to `bars` values in [0, 1].
QList<double> bandsToBars(const Frame& frame, int bars);

} // namespace caelestia::shell::services::dsaudio
