pragma Singleton

// Quickshell.Services.Pipewire.PwLinkState enum holder (values of pw_link_state).
import QtQml

QtObject {
	enum Enum {
		Error = -2,
		Unlinked = -1,
		Init = 0,
		Negotiating = 1,
		Allocating = 2,
		Paused = 3,
		Active = 4
	}

	function toString(value: int): string {
		switch (value) {
		case PwLinkState.Error: return "Error";
		case PwLinkState.Unlinked: return "Unlinked";
		case PwLinkState.Init: return "Init";
		case PwLinkState.Negotiating: return "Negotiating";
		case PwLinkState.Allocating: return "Allocating";
		case PwLinkState.Paused: return "Paused";
		case PwLinkState.Active: return "Active";
		default: return "Unknown";
		}
	}
}
