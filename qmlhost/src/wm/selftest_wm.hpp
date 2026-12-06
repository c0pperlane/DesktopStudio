#pragma once
// --self-test checks for the tiling manager: the pure layout engine (dwindle / master tree ops,
// gaps, DPI, floating, fullscreen, neighbours), window rules, colours, the Hyprland config
// parsers (synthetic + the caelestia-dots / dots-hyprland fixtures when present) and the
// dispatcher wiring. No real window is ever moved.
//
// With `rendersDir` set (the folder of --report), writes tiling-dwindle.png, tiling-master.png
// and tiling-layouts.txt: deterministic diagrams of a sample 5-window workspace.

#include <functional>

#include <qstring.h>

namespace qmlhost::wm {

void wmSelfTest(const std::function<void(const QString&, bool, const QString&)>& check, const QString& base,
                const QString& rendersDir);

} // namespace qmlhost::wm
