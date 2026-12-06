#pragma once
// Acceptance: profiles are applied in place (reload_apply.hpp) and bar widgets reorder live while
// dragged (bar_reorder.hpp). Runs in the hidden test harness, where every step is immediate.
template <class Add> void checkInPlaceReload(const std::wstring &dir, Add add)
{
    const auto originalFile = layoutFile;
    const auto originalBytes = lastProfile;
    const auto originalTheme = configuredTheme;
    layoutFile = join(dir, L"in-place-reload.json");
    auto find = [](const std::string &id) -> Tile * {
        for (auto &t : tiles)
            if (t->w.id == id) return t.get();
        return nullptr;
    };
    auto drain = [] {
        MSG m{};
        int n = 0;
        while (PeekMessageW(&m, control, Changed, Changed, PM_REMOVE)) ++n;
        return n;
    };
    auto apply = [&](const std::string &bytes) { return writeAtomic(layoutFile, bytes) && reload(); };
    bool reused = false, classified = false, removedDestroyed = false, addedFresh = false, noEdgeReset = false;
    bool gapOpens = false, escapeCloses = false, dropSaves = false, dropKeepsWindows = false, keyboardMoves = false;
    try
    {
        const std::string first = R"({"version":1,"widgets":[
            {"id":"a","type":"clock","surface":"top","group":"left","width":80},
            {"id":"b","type":"cpu","surface":"top","group":"center","width":90},
            {"id":"c","type":"memory","surface":"top","group":"right","width":100},
            {"id":"n","type":"note","surface":"desktop","x":40,"y":200,"width":200,"height":120,"noteText":"one"},
            {"id":"gone","type":"cpu","surface":"desktop","x":300,"y":200,"width":200,"height":100}]})";
        // b joins the left group after a, the note's look changes, gone is removed, fresh is new.
        const std::string second = R"({"version":1,"widgets":[
            {"id":"a","type":"clock","surface":"top","group":"left","width":80},
            {"id":"b","type":"cpu","surface":"top","group":"left","width":90},
            {"id":"c","type":"memory","surface":"top","group":"right","width":100},
            {"id":"n","type":"note","surface":"desktop","x":40,"y":200,"width":200,"height":120,"noteText":"two","theme":{"radius":6}},
            {"id":"fresh","type":"memory","surface":"desktop","x":600,"y":200,"width":200,"height":100}]})";
        if (apply(first) && tiles.size() == 5)
        {
            std::map<std::string, HWND> before;
            for (auto &t : tiles) before[t->w.id] = t->hwnd;
            const RECT bBefore = find("b")->rect;
            const auto stats = reloadStats;
            if (apply(second) && tiles.size() == 5)
            {
                reused = true;
                for (const char *id : {"a", "b", "c", "n"})
                    reused &= find(id) && find(id)->hwnd == before[id] && IsWindow(before[id]);
                removedDestroyed = !find("gone") && !IsWindow(before["gone"]) && retiringTiles.empty();
                addedFresh = find("fresh") && find("fresh")->hwnd && find("fresh")->hwnd != before["gone"];
                const Tile *b = find("b");
                classified = reloadStats.passes == stats.passes + 1 && reloadStats.fullRebuilds == stats.fullRebuilds &&
                             reloadStats.kept >= stats.kept + 2 && reloadStats.moved == stats.moved + 1 &&
                             reloadStats.changed == stats.changed + 1 && reloadStats.added == stats.added + 1 &&
                             reloadStats.removed == stats.removed + 1 && reloadStats.rebuilt == stats.rebuilt && b &&
                             b->rect.left < bBefore.left && find("n")->w.noteText == L"two";
                noEdgeReset = reloadStats.edgeResets == stats.edgeResets;
            }
        }
        add("inPlaceReloadReusesWindows", reused);
        add("inPlaceReloadClassifiesKeptMovedChangedAddedRemoved", classified);
        add("inPlaceReloadDestroysRemovedOnly", removedDestroyed);
        add("inPlaceReloadCreatesAdded", addedFresh);
        add("inPlaceReloadKeepsReservations", noEdgeReset);

        // Live bar reorder: x y z in the left group of the top bar.
        const std::string bar = R"({"version":1,"widgets":[
            {"id":"x","type":"cpu","surface":"top","group":"left","width":70},
            {"id":"y","type":"memory","surface":"top","group":"left","width":70},
            {"id":"z","type":"disk","surface":"top","group":"left","width":70}]})";
        if (apply(bar) && tiles.size() == 3)
        {
            drain();
            Tile *x = find("x"), *y = find("y"), *z = find("z");
            const RECT rx = x->rect, ry = y->rect, rz = z->rect;
            const HWND hx = x->hwnd, hy = y->hwnd, hz = z->hwnd;
            auto send = [&](UINT msg, POINT at, WPARAM wp = MK_LBUTTON) {
                ScreenToClient(hx, &at);
                SendMessageW(hx, msg, msg == WM_LBUTTONUP ? 0 : wp, MAKELPARAM(at.x, at.y));
            };
            SetWindowPos(hx, nullptr, rx.left, rx.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            const POINT grab{rx.left + 10, rx.top + heightOf(rx) / 2};
            const POINT past{ry.left + widthOf(ry) * 3 / 4, grab.y}; // beyond y's middle
            send(WM_LBUTTONDOWN, grab);
            send(WM_MOUSEMOVE, past);
            // y slid into x's place; z stayed; x follows the pointer along the row.
            RECT shown{};
            GetWindowRect(hx, &shown);
            gapOpens = y->rect.left == rx.left && EqualRect(&z->rect, &rz) && shown.top == rx.top &&
                       shown.left == rx.left + (past.x - grab.x) && barReorder.slot == bardrag::Slot{"left", 1} &&
                       !IsRectEmpty(&barReorder.landing) && barReorder.landing.left == ry.right - widthOf(rx);
            SendMessageW(hx, WM_KEYDOWN, VK_ESCAPE, 0);
            send(WM_LBUTTONUP, past);
            escapeCloses = EqualRect(&y->rect, &ry) && EqualRect(&x->rect, &rx) && drain() == 0 && barReorder.origin.empty();

            SetWindowPos(hx, nullptr, rx.left, rx.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            send(WM_LBUTTONDOWN, grab);
            send(WM_MOUSEMOVE, past);
            send(WM_LBUTTONUP, past);
            const auto saved = profileFrom([&] { std::string b; readBytes(layoutFile, b); return b; }());
            dropSaves = drain() == 1 && saved.widgets.size() == 3 && saved.widgets[0].id == "y" && saved.widgets[1].id == "x" &&
                        saved.widgets[2].id == "z" && saved.widgets[1].group == "left";
            const RECT landed = x->rect;
            dropKeepsWindows = reload() && tiles.size() == 3 && find("x") && find("x")->hwnd == hx && find("y")->hwnd == hy &&
                               find("z")->hwnd == hz && EqualRect(&find("x")->rect, &landed) && find("y")->rect.left == rx.left;
            // Keyboard move: x one place to the right (after z).
            keyboardMoves = moveBarWidgetByKey("x", 1) && drain() == 1 && reload() && tiles.size() == 3 &&
                            current.widgets[2].id == "x" && find("x")->hwnd == hx;
        }
        add("barDragOpensLiveGap", gapOpens);
        add("barDragEscapeRestores", escapeCloses);
        add("barDragDropSavesPreviewedSlot", dropSaves);
        add("barDragDropKeepsWindows", dropKeepsWindows);
        add("barKeyboardMoveReorders", keyboardMoves);
    }
    catch (...)
    {
        add("inPlaceReloadFixture", false);
    }
    drain();
    DeleteFileW(layoutFile.c_str());
    layoutFile = originalFile;
    lastProfile = originalBytes;
    configuredTheme = originalTheme;
}
