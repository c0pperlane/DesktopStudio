#pragma once
// Acceptance checks for the runtime UI fixes: frame pump restarts, icon notifications, battery
// wording, Transparency effects, GPU device loss, adapter LUID changes, Desktop Studio's own
// windows as the active window, widget menus, drag lift, stale hover, UI Automation and keyboard.

template<class Report> void checkRuntimeUi(const std::wstring &dir, Report add)
{
    (void)dir;
    const auto entryProfile = current;
    current = profileFrom(R"({"version":1,"widgets":[{"id":"clock","type":"clock","surface":"top","group":"center","width":120,"height":32},{"id":"cpu","type":"cpu","surface":"desktop","width":200,"height":100}]})");
    reflow(false);
    for (auto &t : tiles) paintHiddenTile(*t);
    {
        // Repeated start/stop never leaves a second loop running and always reports the real state.
        FramePump pump;
        bool cycles = true;
        for (int i = 0; i < 12; ++i)
        {
            cycles &= pump.run(true, control, TimerHoverExpansion) && pump.running();
            pump.run(false, control, TimerHoverExpansion);
            cycles &= !pump.running();
        }
        MSG stale{};
        while (PeekMessageW(&stale, control, WM_TIMER, WM_TIMER, PM_REMOVE)) {}
        add("framePumpRestartsWithFreshState", cycles);
    }
    {
        // TaskIconsReady used to equal Studio's PreviewTaskGroups (WM_APP+8) and was swallowed, so icons
        // read at startup were only painted after the next window-list change.
        const UINT messages[] = {ShellEvent, Remap, Changed, Inspect, Refresh, AppbarEvent, UseRedirected,
                                 PreviewTaskGroups, NativeTrayChanged, TrayIconsRefresh, GraphicsReset,
                                 TrayActionDone, BarAccess::InvokeItem, BarAccess::MenuItem, msgVolume, msgDevice,
                                 StartKey::Pressed, StartKey::ControlPressed, OsdGuard::VolumeKey};
        bool distinct = true;
        for (UINT m : messages) distinct &= m != TaskIconsReady;
        add("taskIconsReadyHasItsOwnMessage", distinct);
    }
    add("batteryWordingFollowsChargingFlag",
        std::wstring(batteryPowerState(true, true, 96)) == L"Charging" &&
        std::wstring(batteryPowerState(true, false, 96)) == L"Plugged in, not charging" &&
        std::wstring(batteryPowerState(true, false, 100)) == L"Fully charged" &&
        std::wstring(batteryPowerState(false, false, 40)) == L"On battery");
    {
        const auto saved = current;
        const bool savedEffects = transparencyEffects, savedContrast = contrast;
        current = profileFrom(R"({"version":1,"theme":{"backgroundOpacity":45,"backdropBlur":true},"widgets":[{"id":"glass","type":"cpu","surface":"desktop"}]})");
        contrast = false;
        Tile glass;
        glass.w = current.widgets[0];
        transparencyEffects = true;
        const auto translucent = tileFaceMaterial(glass);
        transparencyEffects = false;
        const auto solid = tileFaceMaterial(glass);
        const bool noBlur = !wantsBackdropBlur(glass);
        transparencyEffects = savedEffects;
        contrast = savedContrast;
        current = saved;
        add("transparencyEffectsOffDrawsSolidSurfaces",
            translucent.opacity < 100 && solid.opacity == 100 && !solid.blur && noBlur);
    }
    {
        // A removed device rebuilds every tile on a new device instead of falling back for good.
        const bool classified = graphicsDeviceLost(DXGI_ERROR_DEVICE_REMOVED) && graphicsDeviceLost(DXGI_ERROR_DEVICE_RESET) &&
                                !graphicsDeviceLost(E_INVALIDARG);
        const auto before = graphicsResets;
        const size_t count = tiles.size();
        const bool composed = !tiles.empty() && tiles[0]->layer.chain;
        for (auto &t : tiles) t->layer.failed = true; // what a lost device used to leave behind
        requestGraphicsReset();
        MSG queued{};
        const bool posted = PeekMessageW(&queued, control, GraphicsReset, GraphicsReset, PM_REMOVE) != FALSE;
        controlProc(control, GraphicsReset, 0, 0);
        bool fresh = tiles.size() == count && !graphicsResetPending && graphicsResets == before + 1;
        for (auto &t : tiles)
        {
            fresh &= !t->layer.failed;
            paintHiddenTile(*t);
        }
        if (composed) fresh &= !tiles.empty() && tiles[0]->layer.chain && !tiles[0]->layer.failed;
        add("gpuDeviceLossRebuildsTilesOnNewDevice", classified && posted && fresh);
    }
    {
        // An adapter whose LUID no longer matches any counter stops showing its last load.
        Sensors probe;
        probe.configure({"gpu"});
        Sleep(250);
        probe.sample();
        const bool counters = !probe.query.array(Sensors::gpuPath()).empty();
        Gpu gone;
        gone.name = L"Removed adapter";
        gone.luid = L"luid_0x7fffffff_0x7ffffffe";
        gone.load = 63;
        probe.gpu.push_back(gone);
        for (int i = 0; i < 3; ++i)
        {
            Sleep(120);
            probe.sample();
        }
        bool cleared = true;
        for (auto &g : probe.gpu)
            if (g.luid == gone.luid) cleared &= g.load == 0 && probe.adaptersStale;
        probe.invalidateAdapters();
        probe.sample();
        const bool rescanned = std::none_of(probe.gpu.begin(), probe.gpu.end(), [&](const Gpu &g) { return g.luid == gone.luid; });
        probe.configure({});
        add("gpuReadoutsReenumerateAfterLuidChange", !counters || (cleared && rescanned));
    }
    {
        // Start, Search and other panels never replace the app shown by the Active window widget.
        DWORD shellPid = 0;
        HWND shell = GetShellWindow();
        if (shell) GetWindowThreadProcessId(shell, &shellPid);
        add("activeWindowIgnoresDesktopStudioSurfaces",
            desktopStudioSurface(control, GetCurrentProcessId()) && (!shell || !desktopStudioSurface(shell, shellPid)));
    }
    {
        const auto saved = current;
        current = profileFrom(R"({"version":1,"widgets":[{"id":"menu","type":"clock","surface":"desktop","allowDrag":false}]})");
        Tile widget;
        widget.w = current.widgets[0];
        HMENU menu = CreatePopupMenu();
        appendWidgetCommands(menu, widget);
        auto has = [&](UINT id) { return GetMenuState(menu, id, MF_BYCOMMAND) != UINT(-1); };
        const bool locked = (GetMenuState(menu, MenuLock, MF_BYCOMMAND) & MF_CHECKED) != 0;
        const bool items = has(MenuEdit) && has(MenuLock) && has(MenuHide) && has(MenuCloseAll) && locked;
        DestroyMenu(menu);
        current = saved;
        add("widgetMenuOffersEditLockHide", items);
        add("menusFollowSurfaceTheme", MenuTheme::available() && MenuTheme::darkSurface(0x202020) &&
                                           !MenuTheme::darkSurface(0xf3f3f3) &&
                                           MenuTheme::modeFor(true, true) == MenuTheme::Default);
    }
    {
        // Dragging lifts the tile; releasing sets it down again.
        bool lifted = false, landed = false;
        if (!tiles.empty())
        {
            Tile &t = *tiles.back();
            const auto before = dragLifts;
            pointerOwner = &t;
            t.pressed = true;
            t.dragged = true;
            t.resizeAxes = 0;
            t.trayPressCell = 0;
            lifted = tileLifted(t);
            liftTile(t, true);
            lifted &= dragLifts == before + 1 && (!t.layer.chain || t.layer.liftEffect);
            releasePointer(t);
            landed = !tileLifted(t) && pointerOwner == nullptr;
        }
        add("dragLiftsTileAndSetsItDown", lifted && landed);
    }
    {
        // A hover left behind (pointer elsewhere, Start opened over the item) is cleared.
        bool cleared = false;
        if (!tiles.empty())
        {
            Tile &t = *tiles.front();
            t.hover = true;
            t.glow = t.targetGlow = 1;
            const auto before = staleHoversCleared;
            clearStaleHover(true);
            cleared = !t.hover && t.glow == 0 && t.targetGlow == 0 && staleHoversCleared == before + 1;
        }
        add("staleHoverGlowIsCleared", cleared);
    }
    {
        // UI Automation tree and keyboard path on a dock with running apps.
        const auto saved = current;
        const auto savedTasks = tasks;
        const auto savedApp = lastApp;
        current = BarSizeChecks::profile("fixed", "content", "bottom");
        tasks = BarSizeChecks::apps(3, monitors[0].handle);
        lastApp = tasks.empty() ? nullptr : tasks.front().handle;
        reflow(false);
        Tile *strip = nullptr;
        for (auto &t : tiles)
            if (t->w.type == "tasks") strip = t.get();
        bool tree = false, keys = false;
        if (strip)
        {
            paintHiddenTile(*strip);
            const LRESULT answered = SendMessageW(strip->hwnd, WM_GETOBJECT, 0, LPARAM(UiaRootObjectId));
            auto parts = BarAccess::items(*strip);
            auto *root = new BarAccess::Provider(strip->hwnd, -1);
            VARIANT name{}, type{};
            root->GetPropertyValue(UIA_NamePropertyId, &name);
            root->GetPropertyValue(UIA_ControlTypePropertyId, &type);
            IRawElementProviderFragment *first = nullptr;
            root->Navigate(NavigateDirection_FirstChild, &first);
            VARIANT childName{}, childType{};
            IUnknown *invoke = nullptr;
            if (first)
            {
                IRawElementProviderSimple *simple = nullptr;
                if (SUCCEEDED(first->QueryInterface(IID_PPV_ARGS(&simple))))
                {
                    simple->GetPropertyValue(UIA_NamePropertyId, &childName);
                    simple->GetPropertyValue(UIA_ControlTypePropertyId, &childType);
                    simple->GetPatternProvider(UIA_InvokePatternId, &invoke);
                    simple->Release();
                }
                first->Release();
            }
            tree = answered != 0 && parts.size() == 3 && name.vt == VT_BSTR && std::wstring(name.bstrVal) == L"Running apps" &&
                   type.vt == VT_I4 && type.lVal == UIA_ToolBarControlTypeId && childName.vt == VT_BSTR &&
                   SysStringLen(childName.bstrVal) > 0 && childType.vt == VT_I4 && childType.lVal == UIA_ButtonControlTypeId &&
                   invoke != nullptr;
            if (invoke) invoke->Release();
            VariantClear(&name);
            VariantClear(&type);
            VariantClear(&childName);
            VariantClear(&childType);
            root->Release();
            // Keyboard: enter without taking the real foreground, move, and see the focus ring.
            if (barKeys.begin(false))
            {
                RECT ring{};
                const bool onActive = barKeys.focused(strip->hwnd, 0) && barKeys.focusRect(*strip, ring) && !IsRectEmpty(&ring);
                barKeys.step(1);
                const bool moved = !barKeys.focused(strip->hwnd, 0);
                barKeys.step(-1);
                const bool back = barKeys.focused(strip->hwnd, 0);
                barKeys.end(false);
                keys = onActive && moved && back && !barKeys.active;
            }
            MSG drop{};
            while (PeekMessageW(&drop, strip->hwnd, BarAccess::InvokeItem, BarAccess::MenuItem, PM_REMOVE)) {}
        }
        add("barsExposeUiAutomationTree", tree);
        add("dockKeyboardPathMovesFocus", keys);
        current = saved;
        tasks = savedTasks;
        lastApp = savedApp;
    }
    current = entryProfile;
    reflow(false);
}
