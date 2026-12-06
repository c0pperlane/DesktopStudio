#pragma once
// --self-test checks for the Windows desktop backends (read-only smoke tests: nothing is switched,
// moved or closed; the only hotkey registered is Ctrl+Alt+Shift+F24, released immediately).

#include <functional>

#include <qstring.h>

namespace qmlhost::desktop {

using SelfTestCheck = std::function<void(const QString& name, bool ok, const QString& detail)>;

// `tempDir` is a scratch folder owned by the caller.
void runDesktopSelfTests(const QString& tempDir, const SelfTestCheck& check);

} // namespace qmlhost::desktop
