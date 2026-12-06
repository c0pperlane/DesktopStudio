pragma Singleton

// Quickshell.Services.Mpris.MprisLoopState enum holder.
import QtQml

QtObject {
	enum Enum {
		None = 0,
		Track = 1,
		Playlist = 2
	}

	function toString(value: int): string {
		switch (value) {
		case MprisLoopState.Track: return "Track";
		case MprisLoopState.Playlist: return "Playlist";
		case MprisLoopState.None:
		default: return "None";
		}
	}
}
