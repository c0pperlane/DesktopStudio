#pragma once
// Idle / visibility state shared by the host's idle governor (src/host/perf.cpp) and modules
// that produce frames on their own (ScreencopyView live capture, ...).
//
// A window is "suppressed" when nobody can see it: the screen is off, Windows' session is
// locked, an exclusive full-screen app owns the display, the window is cloaked or minimised, or
// the shell's own lock (WlSessionLock) covers it. The host installs the provider; without one
// (render mode, self-test) nothing is suppressed.

#include <functional>

class QQuickItem;
class QWindow;

namespace qmlhost::idle {

void setSuppressionProvider(std::function<bool(const QWindow*)> provider);
bool windowSuppressed(const QWindow* window);

// The item can be seen: it and its ancestors are visible with a non-zero opacity, its window is
// shown (or wants to be, under --render) and not suppressed. Cheap (walks the parent chain).
bool itemShown(const QQuickItem* item);

} // namespace qmlhost::idle
