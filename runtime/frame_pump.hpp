#pragma once
#include <atomic>
#include <memory>

// Delivers one tick per composed frame while an animation runs. DwmFlush returns when DWM has
// composed the next frame, so ticks follow the display's own refresh rate (60, 120, 144 or 240 Hz)
// and land early in each frame. A tick is only posted after the previous one was handled, so a
// busy UI thread never builds up a queue. Without composition it falls back to ~240 Hz sleeps.
//
// Every run owns its own State. stop() clears that state's active flag and waits briefly; if a
// DwmFlush call is stuck (display off, TDR) the old thread keeps its own state alive and exits on
// its own later, so it can never tick alongside the next run's thread or touch a stale flag.
class FramePump
{
    struct State
    {
        std::atomic<bool> active{true}, pending{false};
        HWND target = nullptr;
        UINT id = 0;
    };
    struct Start
    {
        std::shared_ptr<State> state;
    };
    HANDLE thread = nullptr;
    std::shared_ptr<State> state;

    static DWORD WINAPI loop(void *raw)
    {
        std::unique_ptr<Start> start(static_cast<Start *>(raw));
        std::shared_ptr<State> s = start->state;
        // Ask for 1 ms scheduling so the fallback path and the wake-up after DwmFlush are prompt.
        timeBeginPeriodSafe(true);
        while (s->active)
        {
            if (FAILED(DwmFlush())) Sleep(4);
            if (!s->active) break;
            if (!s->pending.exchange(true)) PostMessageW(s->target, WM_TIMER, s->id, 0);
        }
        timeBeginPeriodSafe(false);
        return 0;
    }
    static void timeBeginPeriodSafe(bool begin)
    {
        using Period = UINT(WINAPI *)(UINT);
        static HMODULE winmm = LoadLibraryW(L"winmm.dll");
        if (!winmm) return;
        auto call = reinterpret_cast<Period>(GetProcAddress(winmm, begin ? "timeBeginPeriod" : "timeEndPeriod"));
        if (call) call(1);
    }

public:
    ~FramePump() { stop(); }
    // Starts or stops ticking. Returns false when no thread could be started (use a timer instead).
    bool run(bool want, HWND window, UINT tick)
    {
        if (!want) { stop(); return true; }
        if (thread && state && state->active) return true;
        stop();
        state = std::make_shared<State>();
        state->target = window; state->id = tick;
        auto *start = new Start{state};
        thread = CreateThread(nullptr, 0, loop, start, 0, nullptr);
        if (!thread) { delete start; state->active = false; state.reset(); return false; }
        SetThreadPriority(thread, THREAD_PRIORITY_ABOVE_NORMAL);
        return true;
    }
    void handled() { if (state) state->pending = false; }
    bool running() const { return thread != nullptr && state && state->active; }
    void stop()
    {
        if (state) state->active = false;
        if (thread)
        {
            // The loop exits after at most one frame. If it does not, it owns its state and will
            // exit by itself; a new run() gets a fresh state, so the two never share a flag.
            WaitForSingleObject(thread, 250);
            CloseHandle(thread);
            thread = nullptr;
        }
        state.reset();
    }
};
