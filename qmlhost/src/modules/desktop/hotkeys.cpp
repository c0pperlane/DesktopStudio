#include "hotkeys.hpp"

#include <qcoreapplication.h>
#include <qdatetime.h>
#include <qstringlist.h>

#include <windows.h>

#include "common.hpp"
#include "host/perf.hpp"
#include "shortcutdefaults.hpp"
#include "startguard.hpp"
#include "winkeys.hpp"

namespace qmlhost::perf {
void noteUserInput();
} // namespace qmlhost::perf

namespace qmlhost {
bool sessionLockEngaged(); // modules/support/sessionlock.hpp (thread-safe)
} // namespace qmlhost

namespace qmlhost::desktop {

namespace {

HotkeyManager* gHotkeys = nullptr; // NOLINT

LRESULT CALLBACK hotkeyProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
	if (m == WM_HOTKEY && gHotkeys) {
		gHotkeys->onHotkey(static_cast<int>(wp));
		return 0;
	}
	if (m == InputHook::KeyMessage && gHotkeys) {
		gHotkeys->onHookKey(static_cast<unsigned>(wp), static_cast<int>(lp));
		return 0;
	}
	if (m == InputHook::MouseMessage && gHotkeys) {
		gHotkeys->onHookMouse(QPoint(static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))), static_cast<int>(wp));
		return 0;
	}
	return DefWindowProcW(w, m, wp, lp);
}

unsigned int keyCode(const QString& keyIn) {
	auto key = keyIn.trimmed();
	auto lower = key.toLower();
	if (key.size() == 1) {
		auto c = key.at(0).toUpper();
		if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return c.unicode();
	}
	if (lower.size() >= 2 && lower[0] == 'f') {
		bool ok = false;
		auto n = lower.mid(1).toInt(&ok);
		if (ok && n >= 1 && n <= 24) return VK_F1 + n - 1;
	}
	if (lower.startsWith("numpad") || lower.startsWith("kp_")) {
		bool ok = false;
		auto n = lower.mid(lower.startsWith("kp_") ? 3 : 6).toInt(&ok);
		if (ok && n >= 0 && n <= 9) return VK_NUMPAD0 + n;
	}
	static const QHash<QString, unsigned int> named = {
	    {"space", VK_SPACE}, {"enter", VK_RETURN}, {"return", VK_RETURN}, {"tab", VK_TAB},
	    {"escape", VK_ESCAPE}, {"esc", VK_ESCAPE}, {"backspace", VK_BACK}, {"delete", VK_DELETE},
	    {"del", VK_DELETE}, {"insert", VK_INSERT}, {"home", VK_HOME}, {"end", VK_END},
	    {"pageup", VK_PRIOR}, {"prior", VK_PRIOR}, {"pagedown", VK_NEXT}, {"next", VK_NEXT},
	    {"up", VK_UP}, {"down", VK_DOWN}, {"left", VK_LEFT}, {"right", VK_RIGHT},
	    {"print", VK_SNAPSHOT}, {"printscreen", VK_SNAPSHOT}, {"pause", VK_PAUSE},
	    {"comma", VK_OEM_COMMA}, {",", VK_OEM_COMMA}, {"period", VK_OEM_PERIOD}, {".", VK_OEM_PERIOD},
	    {"slash", VK_OEM_2}, {"/", VK_OEM_2}, {"semicolon", VK_OEM_1}, {";", VK_OEM_1},
	    {"minus", VK_OEM_MINUS}, {"-", VK_OEM_MINUS}, {"equal", VK_OEM_PLUS}, {"plus", VK_OEM_PLUS},
	    {"=", VK_OEM_PLUS}, {"grave", VK_OEM_3}, {"backtick", VK_OEM_3}, {"`", VK_OEM_3},
	    {"bracketleft", VK_OEM_4}, {"[", VK_OEM_4}, {"bracketright", VK_OEM_6}, {"]", VK_OEM_6},
	    {"backslash", VK_OEM_5}, {"\\", VK_OEM_5}, {"apostrophe", VK_OEM_7}, {"quote", VK_OEM_7},
	    {"'", VK_OEM_7}, {"volumeup", VK_VOLUME_UP}, {"xf86audioraisevolume", VK_VOLUME_UP},
	    {"volumedown", VK_VOLUME_DOWN}, {"xf86audiolowervolume", VK_VOLUME_DOWN},
	    {"volumemute", VK_VOLUME_MUTE}, {"xf86audiomute", VK_VOLUME_MUTE},
	    {"mediaplaypause", VK_MEDIA_PLAY_PAUSE}, {"xf86audioplay", VK_MEDIA_PLAY_PAUSE},
	    {"medianext", VK_MEDIA_NEXT_TRACK}, {"xf86audionext", VK_MEDIA_NEXT_TRACK},
	    {"mediaprev", VK_MEDIA_PREV_TRACK}, {"xf86audioprev", VK_MEDIA_PREV_TRACK},
	};
	return named.value(lower, 0);
}

} // namespace

HotkeyManager* HotkeyManager::instance() {
	if (!gHotkeys) gHotkeys = new HotkeyManager(QCoreApplication::instance());
	return gHotkeys;
}

HotkeyManager::HotkeyManager(QObject* parent): QObject(parent) {
	WNDCLASSW wc {};
	wc.lpfnWndProc = hotkeyProc;
	wc.hInstance = GetModuleHandleW(nullptr);
	wc.lpszClassName = L"DesktopStudio.QmlHost.Hotkeys";
	RegisterClassW(&wc);
	this->hwnd = reinterpret_cast<quintptr>(
	    CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr)
	);
	this->releasePoll.setInterval(25);
	QObject::connect(&this->releasePoll, &QTimer::timeout, this, [this] {
		bool anyDown = false;
		for (auto it = this->entries.begin(); it != this->entries.end(); ++it) {
			if (!it->down || it->kind != Kind::Registered) continue;
			if (GetAsyncKeyState(static_cast<int>(it->chord.vk)) & 0x8000) {
				anyDown = true;
				continue;
			}
			it->down = false;
			emit this->released(it.key());
		}
		if (!anyDown) this->releasePoll.stop();
	});
	if (QCoreApplication::instance()) {
		onShutdown(this, [this] {
			for (auto it = this->entries.begin(); it != this->entries.end(); ++it)
				if (it->kind == Kind::Registered) UnregisterHotKey(reinterpret_cast<HWND>(this->hwnd), it.key());
			this->entries.clear();
			InputHook::instance().shutdown();
		});
	}
}

Chord HotkeyManager::parseChord(const QString& textIn, QString* error) {
	Chord c;
	auto text = textIn.trimmed();
	auto lowerText = text.toLower().remove(' ');
	for (const auto* w: {"win", "super", "meta", "windows"}) {
		auto base = QString::fromLatin1(w);
		if (lowerText == base || lowerText == base + ":tap") {
			c.mods = MOD_WIN;
			c.special = Chord::WinTap;
			return c;
		}
		if (lowerText == base + ":hold") {
			c.mods = MOD_WIN;
			c.special = Chord::WinHold;
			return c;
		}
	}
	auto parts = text.split('+', Qt::KeepEmptyParts);
	QString key;
	for (qsizetype i = 0; i < parts.size(); i++) {
		auto p = parts[i].trimmed();
		auto l = p.toLower();
		bool last = i == parts.size() - 1;
		if (l == "win" || l == "super" || l == "meta" || l == "mod4" || l == "windows") c.mods |= MOD_WIN;
		else if (l == "ctrl" || l == "control") c.mods |= MOD_CONTROL;
		else if (l == "alt" || l == "mod1") c.mods |= MOD_ALT;
		else if (l == "shift") c.mods |= MOD_SHIFT;
		else if (last) key = p;
		else {
			if (error) *error = "unknown modifier '" + p + "'";
			return {};
		}
	}
	c.vk = keyCode(key);
	if (!c.vk && error) *error = key.isEmpty() ? QString("no key in '%1'").arg(text) : "unknown key '" + key + "'";
	if (!c.vk) c.mods = 0;
	return c;
}

QString HotkeyManager::chordText(const Chord& chord) {
	if (chord.special == Chord::WinTap) return "Win";
	if (chord.special == Chord::WinHold) return "Win:hold";
	QStringList parts;
	if (chord.mods & MOD_CONTROL) parts << "Ctrl";
	if (chord.mods & MOD_ALT) parts << "Alt";
	if (chord.mods & MOD_SHIFT) parts << "Shift";
	if (chord.mods & MOD_WIN) parts << "Win";
	wchar_t name[64] {};
	auto scan = MapVirtualKeyW(chord.vk, MAPVK_VK_TO_VSC);
	if (chord.vk >= VK_F1 && chord.vk <= VK_F24) parts << QString("F%1").arg(chord.vk - VK_F1 + 1);
	else if (scan && GetKeyNameTextW(static_cast<LONG>(scan << 16), name, 64) > 0) parts << QString::fromWCharArray(name);
	else parts << QString("VK%1").arg(chord.vk);
	return parts.join('+');
}

QString HotkeyManager::reservedReason(const Chord& chord) {
	if (chord.special != Chord::Normal) return {};
	if (chord.mods == MOD_WIN && chord.vk == 'L')
		return "Win+L is the lock (Windows', or the shell's while shell.json \"lockTakeover\" is on); it cannot be bound to anything else";
	if (chord.mods == (MOD_CONTROL | MOD_ALT) && chord.vk == VK_DELETE)
		return "Ctrl+Alt+Delete is the secure attention sequence and cannot be bound";
	return {};
}

int HotkeyManager::acquire(const QString& text, QString* error, QString* how) {
	auto chord = parseChord(text, error);
	if (!chord.valid()) return 0;
	if (auto why = reservedReason(chord); !why.isEmpty()) {
		if (error) *error = why;
		return 0;
	}
	for (auto it = this->entries.begin(); it != this->entries.end(); ++it) {
		if (it->chord == chord) {
			it->refs++;
			if (how) *how = it->kind == Kind::Registered ? QString("RegisterHotKey") : it->kind == Kind::Hooked ? QString("keyboard hook") : chordText(chord);
			return it.key();
		}
	}
	auto id = this->nextId++;
	if (chord.special != Chord::Normal) {
		if (chord.special == Chord::WinTap && !winKeyOpensShell()) {
			if (error) *error = "the Win key alone is disabled (shell.json \"winKeyOpensShell\": false)";
			return 0;
		}
		if (!InputHook::allowed()) {
			if (error) *error = "keyboard hook not available (render, self-test or QMLHOST_NO_INPUT_HOOK)";
			return 0;
		}
		this->entries.insert(id, Entry {chord, chord.special == Chord::WinTap ? Kind::Tap : Kind::Hold, 1, false});
		if (how) *how = chord.special == Chord::WinTap ? "Win tap (keyboard hook)" : "Win hold (keyboard hook)";
		this->pushHookConfig();
		return id;
	}
	if (this->mGamePaused) {
		// Registered when game mode ends (setGamePaused); the chord is checked then.
		this->entries.insert(id, Entry {chord, Kind::Registered, 1, false});
		if (how) *how = "RegisterHotKey (after game mode)";
		return id;
	}
	if (!RegisterHotKey(reinterpret_cast<HWND>(this->hwnd), id, chord.mods | MOD_NOREPEAT, chord.vk)) {
		auto code = GetLastError();
		// Explorer registers most Win+ chords; take those through the keyboard hook instead.
		if ((chord.mods & MOD_WIN) && InputHook::allowed()) {
			this->entries.insert(id, Entry {chord, Kind::Hooked, 1, false});
			if (how) *how = QString("keyboard hook (RegisterHotKey error %1: owned by Windows/Explorer)").arg(code);
			this->pushHookConfig();
			return id;
		}
		if (error) *error = QString("RegisterHotKey failed (error %1; the chord is probably taken)").arg(code);
		return 0;
	}
	this->entries.insert(id, Entry {chord, Kind::Registered, 1, false});
	if (how) *how = "RegisterHotKey";
	return id;
}

void HotkeyManager::release(int id) {
	auto it = this->entries.find(id);
	if (it == this->entries.end()) return;
	if (--it->refs > 0) return;
	auto kind = it->kind;
	if (kind == Kind::Registered) UnregisterHotKey(reinterpret_cast<HWND>(this->hwnd), id);
	this->entries.erase(it);
	if (kind != Kind::Registered) this->pushHookConfig();
}

void HotkeyManager::pushHookConfig() {
	bool tap = false;
	bool hold = false;
	QList<HookChord> chords;
	for (auto it = this->entries.cbegin(); it != this->entries.cend(); ++it) {
		if (it->kind == Kind::Tap) tap = true;
		else if (it->kind == Kind::Hold) hold = true;
		else if (it->kind == Kind::Hooked) chords << HookChord {it->chord.mods, it->chord.vk, it.key()};
	}
	InputHook::instance().setKeyboard(this->hwnd, tap, hold, chords, static_cast<bool>(this->lockHandler));
	// Second line behind the Win-tap mask: closes Start if it opens anyway (startguard.hpp).
	auto* guard = StartGuard::instance();
	guard->setTapHandler([this] { this->fireTap(); });
	guard->setActive(tap && !this->mGamePaused);
}

void HotkeyManager::setLockChord(std::function<void()> handler) {
	auto was = static_cast<bool>(this->lockHandler);
	this->lockHandler = std::move(handler);
	if (was != static_cast<bool>(this->lockHandler)) this->pushHookConfig();
}

void HotkeyManager::fireTap() {
	if (HotkeyManager::suppressedByLock(InputHook::KindTap)) return;
	QList<int> ids;
	for (auto it = this->entries.cbegin(); it != this->entries.cend(); ++it)
		if (it->kind == Kind::Tap) ids << it.key();
	for (auto i: ids) {
		this->markFired();
		emit this->pressed(i);
		emit this->released(i);
	}
}

void HotkeyManager::watchMouse(const void* owner, bool on) {
	auto before = !this->mouseWatchers.isEmpty();
	if (on) this->mouseWatchers.insert(owner);
	else this->mouseWatchers.remove(owner);
	auto after = !this->mouseWatchers.isEmpty();
	if (before != after) InputHook::instance().setMouse(this->hwnd, after);
}

void HotkeyManager::markFired() {
	this->mLastFired = QDateTime::currentMSecsSinceEpoch();
	if (auto* app = QCoreApplication::instance()) app->setProperty("_dsInputIntent", this->mLastFired);
}

void HotkeyManager::onHotkey(int id) {
	auto it = this->entries.find(id);
	if (it == this->entries.end()) return;
	// No GlobalShortcut fires while the shell's lock screen is up (RegisterHotKey chords such as
	// Ctrl+Alt+C still reach us then; the lock's hook only swallows Win/Alt+Tab-style keys).
	if (HotkeyManager::suppressedByLock(InputHook::KindChordDown)) return;
	it->down = true;
	this->markFired();
	emit this->pressed(id);
	if (!this->releasePoll.isActive()) this->releasePoll.start();
}

bool HotkeyManager::suppressedByLock(unsigned kind, bool locked) {
	// Presses are dropped while locked; releases still go out so nothing stays held.
	if (!locked) return false;
	return kind == InputHook::KindTap || kind == InputHook::KindHoldDown || kind == InputHook::KindChordDown;
}

bool HotkeyManager::suppressedByLock(unsigned kind) {
	return suppressedByLock(kind, qmlhost::sessionLockEngaged() || (gHotkeys != nullptr && gHotkeys->mGamePaused));
}

void HotkeyManager::setGamePaused(bool paused) {
	if (paused == this->mGamePaused) return;
	this->mGamePaused = paused;
	InputHook::setGamePaused(paused);
	auto* w = reinterpret_cast<HWND>(this->hwnd);
	int registered = 0;
	QStringList failed;
	for (auto it = this->entries.begin(); it != this->entries.end(); ++it) {
		if (it->kind != Kind::Registered) continue;
		if (paused) {
			UnregisterHotKey(w, it.key());
			if (it->down) {
				it->down = false;
				emit this->released(it.key());
			}
		} else if (RegisterHotKey(w, it.key(), it->chord.mods | MOD_NOREPEAT, it->chord.vk)) {
			registered++;
		} else {
			failed << chordText(it->chord);
		}
	}
	bool tap = false;
	for (const auto& e: std::as_const(this->entries))
		if (e.kind == Kind::Tap) tap = true;
	StartGuard::instance()->setActive(tap && !paused);
	if (paused) qCInfo(logDesktop) << "shortcuts paused (game mode)";
	else
		qCInfo(logDesktop).noquote() << QString("shortcuts resumed (game mode ended; %1 RegisterHotKey chord(s) back").arg(registered)
		                             << (failed.isEmpty() ? QString(")") : "; taken meanwhile by another program: " + failed.join(", ") + ")");
}

void HotkeyManager::onHookKey(unsigned kind, int id) {
	if (HotkeyManager::suppressedByLock(kind)) return;
	auto fire = [this](Kind wanted, bool down, bool up) {
		QList<int> ids;
		for (auto it = this->entries.cbegin(); it != this->entries.cend(); ++it)
			if (it->kind == wanted) ids << it.key();
		for (auto i: ids) {
			this->markFired();
			if (down) emit this->pressed(i);
			if (up) emit this->released(i);
		}
	};
	switch (kind) {
	case InputHook::KindTap:
		StartGuard::instance()->noteTap();
		fire(Kind::Tap, true, true);
		break;
	case InputHook::KindLock:
		if (this->lockHandler) this->lockHandler();
		break;
	case InputHook::KindHoldDown:
		qmlhost::perf::noteUserInput();
		fire(Kind::Hold, true, false);
		break;
	case InputHook::KindHoldUp: fire(Kind::Hold, false, true); break;
	case InputHook::KindChordDown:
		if (this->entries.contains(id)) {
			qmlhost::perf::noteUserInput();
			this->markFired();
			emit this->pressed(id);
		}
		break;
	case InputHook::KindChordUp:
		if (this->entries.contains(id)) emit this->released(id);
		break;
	default: break;
	}
}

void HotkeyManager::onHookMouse(QPoint pos, int button) {
	if (!this->mouseWatchers.isEmpty()) emit this->mousePressed(pos, button);
}

} // namespace qmlhost::desktop
