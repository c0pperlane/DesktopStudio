#pragma once

// While Desktop Studio hosts Start, a lone press of the Windows key opens its Start panel, and
// Win+A opens Desktop Studio's control center in place of Windows' quick settings.
// Explorer opens its own Start when the key is released with no other input in between.
// Before that release passes through, an unassigned key (vk 0xE8, the same menu mask
// AutoHotkey uses) is injected so Explorer sees a chord. Shortcuts such as Win+E were
// already chords and pass through untouched. The hook runs on its own thread so rendering
// on the UI thread can never delay keyboard input for the rest of the system.
class StartKey
{
public:
    static constexpr UINT Pressed = WM_APP + 131;
    static constexpr UINT ControlPressed = WM_APP + 134;

private:
    static constexpr ULONG_PTR Marker = 0x44534B31; // "DSK1" marks the mask key we inject.
    static constexpr WORD MaskKey = 0xE8;
    static inline HWND target = nullptr;
    static inline bool held = false, chord = false, swallowed = false, aDown = false;
    static inline std::atomic<bool> startWanted{false}, controlWanted{false};
    HANDLE thread = nullptr, ready = nullptr;
    DWORD threadId = 0;

    static void mask()
    {
        INPUT keys[2]{};
        for (auto &m : keys)
        {
            m.type = INPUT_KEYBOARD;
            m.ki.wVk = MaskKey;
            m.ki.dwExtraInfo = Marker;
        }
        keys[1].ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(2, keys, sizeof(INPUT));
    }
    static LRESULT CALLBACK filter(int code, WPARAM wp, LPARAM lp)
    {
        // A hung UI thread could never open Start or the control center: give the keys back to
        // Windows instead of swallowing them. IsHungAppWindow does not block.
        if (code == HC_ACTION && target && IsHungAppWindow(target))
        {
            held = chord = swallowed = aDown = false;
            return CallNextHookEx(nullptr, code, wp, lp);
        }
        if (code == HC_ACTION)
        {
            const auto *key = reinterpret_cast<const KBDLLHOOKSTRUCT *>(lp);
            if (key->dwExtraInfo != Marker)
            {
                const bool down = wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN;
                const bool win = key->vkCode == VK_LWIN || key->vkCode == VK_RWIN;
                if (key->vkCode == 'A' && !down && aDown) { aDown = false; return 1; }
                if (win && down)
                {
                    if (!held) { held = true; chord = false; swallowed = false; }
                }
                else if (down && held && key->vkCode == 'A' && controlWanted &&
                         !(GetAsyncKeyState(VK_CONTROL) & 0x8000) && !(GetAsyncKeyState(VK_SHIFT) & 0x8000) &&
                         !(GetAsyncKeyState(VK_MENU) & 0x8000))
                {
                    // Win+A: Explorer never sees the A, so its quick settings stay closed.
                    chord = true; swallowed = true; aDown = true;
                    PostMessageW(target, ControlPressed, 0, 0);
                    return 1;
                }
                else if (down && held)
                    chord = true;
                else if (win && !down && held)
                {
                    const WORD other = key->vkCode == VK_LWIN ? VK_RWIN : VK_LWIN;
                    if (!(GetAsyncKeyState(other) & 0x8000))
                    {
                        held = false;
                        if (!chord && startWanted)
                        {
                            mask();
                            PostMessageW(target, Pressed, 0, 0);
                        }
                        // Explorer saw a lone Windows key (we kept the A); keep it from opening Start.
                        else if (swallowed) mask();
                        swallowed = false;
                    }
                }
            }
        }
        return CallNextHookEx(nullptr, code, wp, lp);
    }
    static DWORD WINAPI run(void *signal)
    {
        MSG msg;
        PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE); // Create the queue first.
        HHOOK hook = SetWindowsHookExW(WH_KEYBOARD_LL, filter, GetModuleHandleW(nullptr), 0);
        SetEvent(static_cast<HANDLE>(signal));
        while (hook && GetMessageW(&msg, nullptr, 0, 0) > 0) {}
        if (hook) UnhookWindowsHookEx(hook);
        return hook ? 0 : 1;
    }

public:
    ~StartKey() { stop(); }
    bool active() const { return thread != nullptr; }
    void enable(bool start, bool controlCenter, HWND owner)
    {
        startWanted = start;
        controlWanted = controlCenter;
        if ((!start && !controlCenter) || !owner) { stop(); return; }
        target = owner;
        if (thread && WaitForSingleObject(thread, 0) == WAIT_TIMEOUT) return;
        stop();
        startWanted = start;
        controlWanted = controlCenter;
        held = chord = swallowed = aDown = false;
        ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!ready) return;
        thread = CreateThread(nullptr, 0, run, ready, 0, &threadId);
        if (thread) WaitForSingleObject(ready, 2000);
        else { CloseHandle(ready); ready = nullptr; }
    }
    void stop()
    {
        if (thread)
        {
            PostThreadMessageW(threadId, WM_QUIT, 0, 0);
            WaitForSingleObject(thread, 2000);
            CloseHandle(thread);
            thread = nullptr;
            threadId = 0;
        }
        if (ready) { CloseHandle(ready); ready = nullptr; }
        held = chord = swallowed = aDown = false;
    }
};
