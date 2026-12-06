#pragma once

// An application may momentarily open demand.json without delete-sharing just as
// the desktop becomes visible. A stationary player will not generate another request.
bool checkMediaDemandAfterLock(const std::wstring &dir)
{
    Helpers local;
    local.mediaDir = join(dir, L"media-demand-lock");
    CreateDirectoryW(local.mediaDir.c_str(), nullptr);
    const auto file = join(local.mediaDir, L"demand.json");
    if (!writeAtomic(file, R"({"media":false,"lyrics":false})")) return false;
    local.media.hProcess = CreateEventW(nullptr, TRUE, FALSE, nullptr); // Stand-in for a live worker.
    HANDLE lock = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (!local.media.hProcess || lock == INVALID_HANDLE_VALUE)
    {
        if (lock != INVALID_HANDLE_VALUE) CloseHandle(lock);
        Helpers::stopProc(local.media);
        return false;
    }
    Value config;
    local.demand(true, false, false, 30, {}, config, false);
    local.demand(true, true, false, 30, {}, config, false);
    bool pending = local.retryNeeded();
    CloseHandle(lock);
    local.retry();
    auto read = [&]() {
        std::string bytes;
        return readBytes(file, bytes) ? json::parse(bytes) : Value();
    };
    const auto active = read();
    bool recovered = pending && !local.retryNeeded() && active.get("media").flag() && active.get("lyrics").flag();
    // If all widgets get covered during another sharing violation, the last request wins.
    lock = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (lock != INVALID_HANDLE_VALUE)
    {
        local.demand(true, false, false, 30, {}, config, false);
        local.demand(false, false, false, 30, {}, config, false);
        pending = local.retryNeeded();
        CloseHandle(lock);
        local.retry();
        const auto off = read();
        recovered &= pending && !local.retryNeeded() && off.kind == Value::Object &&
                     !off.get("media").flag(true) && !off.get("lyrics").flag(true);
    }
    else recovered = false;
    Helpers::stopProc(local.media);
    return recovered;
}
