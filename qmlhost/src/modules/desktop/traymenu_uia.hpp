#pragma once
// UI Automation side of the tray menu engine (traymenu.cpp): reads and runs custom-drawn tray
// menus (Chromium/Electron views, WinForms ToolStrip, WPF ContextMenu, Qt QMenu) that the engine
// has already made invisible. Runs on its own MTA worker thread so the engine thread keeps
// pumping its WinEvent hooks (and hiding new submenu popups) while UIA calls block.

#include <atomic>
#include <memory>

#include <qlist.h>
#include <qstring.h>
#include <qstringlist.h>

#include <windows.h>

#include "traymenu.hpp"

namespace qmlhost::desktop::uia {

struct Op {
	enum Kind : quint8 { Parse, Activate };
	Kind kind = Parse;
	QList<int> path;   // Activate: item index per level (hint)
	QStringList texts; // Activate: item name per level
	qint64 deadline = 0; // steady-clock ms
	std::atomic<bool> done {false};
	std::atomic<bool> cancel {false};
	std::atomic<bool> invoking {false}; // set right before the final item runs
	// Results, valid once `done`.
	bool ok = false;
	bool refused = false; // the target is disabled
	QList<TrayMenuNode> items;
	QString detail;
};

// The popups of the running session, in the order they appeared (engine thread adds).
void clearPopups();
void addPopup(HWND popup);

// Queues `op` on the UIA worker; `op->done` turns true when it finished.
void start(std::shared_ptr<Op> op);

// Steady-clock milliseconds (same clock as Op::deadline).
qint64 nowMs();

} // namespace qmlhost::desktop::uia
