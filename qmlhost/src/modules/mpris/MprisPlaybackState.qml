pragma Singleton

// Quickshell.Services.Mpris.MprisPlaybackState enum holder.
import QtQml

QtObject {
	enum Enum {
		Stopped = 0,
		Playing = 1,
		Paused = 2
	}

	function toString(value: int): string {
		switch (value) {
		case MprisPlaybackState.Playing: return "Playing";
		case MprisPlaybackState.Paused: return "Paused";
		case MprisPlaybackState.Stopped:
		default: return "Stopped";
		}
	}
}
