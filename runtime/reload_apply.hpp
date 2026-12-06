#pragma once
// Applies a new profile (or a fresh layout pass) to the tiles already on screen instead of
// destroying and recreating every window. Included by main.cpp just before reload(); it uses the
// tile, layout and edge helpers defined above it. The pure classification is reload_diff.hpp.
//
//   kept / moved / changed  the HWND, its swap chain and its last frame stay; settings are copied
//                           over, the window shape is re-applied, and a changed tile is re-rendered
//                           into the same surface (a flip-model Present replaces the frame
//                           atomically, so there is no blank frame). Bounds glide (190 ms ease-out,
//                           the hover-expansion animator) when animations are on.
//   added                   the window is created hidden, rendered once, then shown with its
//                           opacity easing 0 -> 1 over 160 ms (composition tiles).
//   rebuilt                 the replacement is created and rendered hidden, shown directly beneath
//                           the old window, and the old one fades 1 -> 0 over 140 ms on top of it.
//   removed                 fades 1 -> 0 over 140 ms, then the window is destroyed.
// With the profile's Animate switch off, Windows' "Show animations in Windows" off, high contrast,
// or in the test harness, every step is immediate. Bar backgrounds (shared dock backings) are kept
// and re-rendered in place; the app-bar reservations are kept unless the set of reserved edges
// itself changes, so maximized windows do not jump on every save.
#include "reload_diff.hpp"

constexpr float TileFadeInSeconds = .16f, TileFadeOutSeconds = .14f;
constexpr UINT_PTR RetireTimer = 0x5D21; // beside lifecycle's 0x5D01/0x5D02; not a Timer* slot

// layoutAnimationsAllowed() and glideTile() live in bar_reorder.hpp.

struct ReloadStats
{
    uint64_t passes = 0, fullRebuilds = 0, kept = 0, moved = 0, changed = 0, rebuilt = 0, added = 0, removed = 0;
    uint64_t edgeResets = 0;
} reloadStats;

// Tiles on their way out: kept alive (and drawn by DWM) until their fade has finished.
struct RetiringTile
{
    std::unique_ptr<Tile> tile;
    double until = 0;
};
std::vector<RetiringTile> retiringTiles;
void finishRetiring(bool all)
{
    const double now = preciseMs();
    retiringTiles.erase(std::remove_if(retiringTiles.begin(), retiringTiles.end(),
                                       [&](const RetiringTile &r) { return all || r.until <= now; }),
                        retiringTiles.end());
    if (!control) return;
    if (retiringTiles.empty()) KillTimer(control, RetireTimer);
    else
    {
        double next = retiringTiles.front().until;
        for (const auto &r : retiringTiles) next = std::min(next, r.until);
        SetTimer(control, RetireTimer, UINT(std::max(10.0, next - now)), nullptr);
    }
}
void retireTile(std::unique_ptr<Tile> t, bool animate)
{
    if (!t) return;
    if (pointerOwner == t.get()) cancelPointer(*t);
    hoverRects.erase(std::remove_if(hoverRects.begin(), hoverRects.end(), [&](const HoverRect &g) { return g.tile == t.get(); }),
                     hoverRects.end());
    if (animate && t->hwnd && t->visible && IsWindowVisible(t->hwnd) && t->layer.base &&
        t->layer.opacity(compositor, 1.f, 0.f, TileFadeOutSeconds))
    {
        t->hover = false;
        retiringTiles.push_back({std::move(t), preciseMs() + TileFadeOutSeconds * 1000 + 30});
        finishRetiring(false);
        return;
    }
    // No composition surface to fade (layered or redirected windows) or no animation: gone at once.
}

// The app-bar reservations the profile asks for. reflowInPlace() keeps the existing ones (only
// adjusting their depth) while this stays the same.
std::string edgeSignatureFor(const Profile &p)
{
    if (preview || !p.reserve) return "off";
    std::string s = "on;";
    for (int mi = 0; mi < int(monitors.size()); mi++)
        for (auto surface : {"top", "dock"})
            if (edgeBandSize(p, mi, monitors[mi], surface))
                s += std::to_string(mi) + ':' + surface + ':' + std::to_string(surfaceSide(p, surface)) + ':' +
                     utf8(monitors[mi].name) + ';';
    return s;
}
std::string appliedEdges; // edgeSignatureFor() of the profile the current reservations were made for
void noteEdges() { appliedEdges = edgeSignatureFor(current); }

// What decides how a tile is drawn, apart from its bounds: its own record, the rest of the profile
// and the system look (high contrast, transparency, blur source, DPI).
std::string systemLookSignature(size_t screen)
{
    const auto &t = current.theme;
    char text[200];
    snprintf(text, sizeof text, "%d%d%d%d|%x.%x.%x.%x.%x.%x.%x|%d|%u", contrast ? 1 : 0, transparencyEffects ? 1 : 0,
             liveBlurActive() ? 1 : 0, materialBlurAllowed() ? 1 : 0, t.bg, t.panel, t.text, t.muted, t.border, t.accent,
             t.accent2, t.radius, screen < monitors.size() ? monitors[screen].dpi : 0u);
    return text;
}
struct ProfileRecords
{
    std::string global;
    std::map<std::string, std::vector<std::string>> widgets; // id -> each record with that id, dumped
    explicit ProfileRecords(const Value &doc)
    {
        Value rest = doc;
        if (rest.kind == Value::Object) rest.object.erase("widgets");
        global = json::dump(rest);
        // Where a widget sits (its group, its desktop position) moves the window but does not change
        // what is drawn, so a reorder or a move counts as "moved", not "changed".
        for (const auto &v : doc.get("widgets").array)
        {
            Value drawn = v;
            if (drawn.kind == Value::Object)
                for (const char *key : {"group", "x", "y"}) drawn.object.erase(key);
            widgets[v.get("id").str()].push_back(json::dump(drawn));
        }
    }
    std::string content(const std::string &id, size_t nth, size_t screen) const
    {
        auto it = widgets.find(id);
        const std::string record = it != widgets.end() && nth < it->second.size() ? it->second[nth] : std::string();
        return record + '\x1f' + global + '\x1f' + systemLookSignature(screen);
    }
};
void noteTilesApplied()
{
    ProfileRecords records(current.doc);
    std::map<std::string, size_t> seen;
    for (auto &t : tiles) t->appliedContent = records.content(t->w.id, seen[t->w.id]++, t->screen);
}

// The window a tile has, or the one tileWindow() would create for it now. Fields an existing tile
// cannot report yet (no render target or swap chain so far) take the expected value.
struct TileWindowSpec
{
    bool child = false, top = false, layered = false, transparent = false, noRedirection = false;
    HWND parent = nullptr;
    size_t screen = 0;
    UINT dpi = 0;     // 0: not known yet
    int overlay = -1; // composition hover overlay: -1 not known yet
    std::string type;
    std::string text() const
    {
        char buf[160];
        snprintf(buf, sizeof buf, "%d%d%d%d%d|%p|%zu|%u|%d|", child, top, layered, transparent, noRedirection,
                 static_cast<void *>(parent), screen, dpi, overlay);
        return buf + type;
    }
};
TileWindowSpec expectedWindow(const Tile &t)
{
    TileWindowSpec s;
    const bool desktop = t.w.surface == "desktop" && !preview && !harness;
    HWND parent = desktop ? desktopParent() : nullptr;
    s.child = parent != nullptr;
    auto backing = dockBackings.find({t.screen, t.w.surface});
    if (!t.dockBacking && continuousItem(current, t.w) && backing != dockBackings.end()) parent = backing->second->hwnd;
    s.parent = parent;
    s.top = edgeWidget(t.w) || t.w.surface == "pinned";
    const bool softwareLayer = usesLayeredTile(t);
    s.layered = softwareLayer || t.w.through;
    s.transparent = t.w.through;
    s.noRedirection = !softwareLayer && !t.w.through && !t.layer.failed;
    s.screen = t.screen;
    s.dpi = t.screen < monitors.size() ? monitors[t.screen].dpi : 0;
    s.overlay = compositor.highlight && !continuousItem(current, t.w) && itemFace(current, t.w) == EdgeFace::floating &&
                materialFaceOpacity(t) == 100;
    s.type = t.w.type;
    return s;
}
TileWindowSpec actualWindow(const Tile &t, const TileWindowSpec &expected)
{
    TileWindowSpec s = expected;
    if (!t.hwnd)
    {
        s.type = "<no window>";
        return s;
    }
    const auto style = GetWindowLongPtrW(t.hwnd, GWL_STYLE), ex = GetWindowLongPtrW(t.hwnd, GWL_EXSTYLE);
    s.child = (style & WS_CHILD) != 0;
    s.parent = s.child ? GetParent(t.hwnd) : GetWindow(t.hwnd, GW_OWNER);
    s.top = edgeWidget(t.w) || t.w.surface == "pinned";
    s.layered = (ex & WS_EX_LAYERED) != 0;
    s.transparent = (ex & WS_EX_TRANSPARENT) != 0;
    s.noRedirection = (ex & WS_EX_NOREDIRECTIONBITMAP) != 0;
    s.screen = t.screen;
    if (t.target)
    {
        float x = 0, y = 0;
        t.target->GetDpi(&x, &y);
        s.dpi = UINT(std::lround(x));
    }
    if (t.layer.chain) s.overlay = t.layer.overlay ? 1 : 0;
    s.type = t.w.type;
    return s;
}

// Shows a tile that was created and rendered hidden. `beneath` places it directly under another
// window of the same kind (the one it replaces), so the old one can fade out on top of it.
void revealTile(Tile &t, HWND beneath)
{
    if (harness || !t.hwnd) return;
    const bool child = (GetWindowLongPtrW(t.hwnd, GWL_STYLE) & WS_CHILD) != 0;
    const bool top = edgeWidget(t.w) || t.w.surface == "pinned";
    const bool desktop = t.w.surface == "desktop" && !preview;
    HWND after = beneath ? beneath : child ? HWND_TOP : top ? HWND_TOPMOST : desktop ? HWND_BOTTOM : HWND_TOP;
    SetWindowPos(t.hwnd, after, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

// Re-applies a kept tile's window shape for its (possibly new) look: radius, edge style, blur mask.
void reshapeTile(Tile &t)
{
    if (!t.hwnd) return;
    updateCornerEnds(t, t.rect);
    const int width = widthOf(t.rect), height = heightOf(t.rect);
    applyTileShape(t, t.hwnd, t.rect, tileRadius(t, width, height),
                   (GetWindowLongPtrW(t.hwnd, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP) != 0);
    if (t.layer.overlay && t.screen < monitors.size())
    {
        const auto bounds = tileWindowBounds(t);
        if (SUCCEEDED(t.layer.shapeOverlay(compositor, unsigned(widthOf(bounds)), unsigned(heightOf(bounds)),
                                           monitors[t.screen].dpi, tileTheme(t.w).radius)))
            compositor.comp->Commit();
    }
}

// The in-place counterpart of reflow(true). Returns false when it cannot be used (no tiles yet, a
// display came or went, a device reset is pending); the caller then rebuilds everything.
bool reflowInPlace()
{
    if (building || ending || graphicsResetPending || (tiles.empty() && dockBackings.empty())) return false;
    {
        const auto next = displays();
        bool sameSet = next.size() == monitors.size();
        for (size_t i = 0; sameSet && i < next.size(); ++i)
            sameSet = next[i].handle == monitors[i].handle && next[i].name == monitors[i].name &&
                      EqualRect(&next[i].monitor, &monitors[i].monitor) && next[i].dpi == monitors[i].dpi;
        // A display came or went, or changed resolution or scale: work areas, DPI-bound render
        // targets and reservations all start over.
        if (!sameSet) return false;
    }
    building = true;
    struct BuildGuard
    {
        ~BuildGuard() { building = false; }
    } buildGuard;
    reloadStats.passes++;
    const bool animate = layoutAnimationsAllowed();
    if (pointerOwner) cancelPointer(*pointerOwner);
    // A hover-expanded card returns to its normal bounds as part of the same glide.
    expandedWidget.clear();
    dirtySizes.clear();

    // App-bar reservations: keep them unless the set of reserved edges changes.
    refreshMonitors(!edges.empty());
    if (!harness && !preview && nativeTaskbar.sync(current, monitors)) refreshMonitors(!edges.empty());
    measureBarPreferences(current, monitors, reserved);
    if (edgeSignatureFor(current) != appliedEdges)
    {
        reloadStats.edgeResets++;
        dropEdges();
        refreshMonitors(false);
        measureBarPreferences(current, monitors, reserved);
        createEdges();
        noteEdges();
    }
    else
        repositionEdges();
    if (!edges.empty()) refreshMonitors(true);
    auto placement = arrange(current, monitors, reserved);
    if (!materialBlurAllowed() || std::none_of(current.widgets.begin(), current.widgets.end(), [](const Widget &w) {
            const auto &theme = tileTheme(w);
            return w.surface == "desktop" && theme.backdropBlur && theme.backgroundOpacity < 100;
        }))
        wallpaperCache.clear();

    const double now = preciseMs();
    std::vector<HoverRect> glides;
    auto glideTo = [&](Tile &t, const RECT &to) {
        auto running = std::find_if(hoverRects.begin(), hoverRects.end(), [&](const HoverRect &g) { return g.tile == &t; });
        if (animate && running != hoverRects.end() && EqualRect(&running->to, &to))
        {
            // Already gliding there (a bar drop settling, say): keep its pace.
            glides.push_back(*running);
            if (!glides.back().start) glides.back().start = expansionStart;
            return;
        }
        if (EqualRect(&t.rect, &to)) return;
        if (animate && t.w.animate && t.visible && t.hwnd && !IsRectEmpty(&t.rect))
            glides.push_back({&t, t.rect, to, now});
        else
            positionTileWindow(t, to, harness, true);
    };

    // Shared bar backgrounds: kept, moved, re-rendered.
    std::map<std::pair<size_t, std::string>, RECT> previousBands;
    for (auto &[key, back] : dockBackings)
        if (back->hwnd) previousBands[key] = back->rect;
    syncDockBackings(placement);
    for (auto &[key, back] : dockBackings)
    {
        auto before = previousBands.find(key);
        if (before != previousBands.end() && !EqualRect(&before->second, &back->rect))
        {
            const RECT target = back->rect;
            if (animate && back->visible)
            {
                positionTileWindow(*back, before->second, harness, true);
                glideTo(*back, target);
            }
        }
        reshapeTile(*back);
        invalidate(*back, "profile applied in place");
    }

    // Classify every tile against the new layout.
    ProfileRecords records(current.doc);
    std::vector<reloaddiff::Item> before, after;
    std::vector<TileWindowSpec> expected;
    std::map<std::string, size_t> seen;
    for (const auto &p : placement)
    {
        Tile probe;
        probe.w = *p.w;
        probe.screen = p.monitor;
        expected.push_back(expectedWindow(probe));
        after.push_back({p.w->id, expected.back().text(), records.content(p.w->id, seen[p.w->id]++, p.monitor), p.rect.left,
                         p.rect.top, p.rect.right, p.rect.bottom});
    }
    // An existing tile reports the window it has; what it cannot report yet (no frame drawn so far)
    // is taken as expected.
    for (auto &t : tiles)
        before.push_back({t->w.id, actualWindow(*t, expectedWindow(*t)).text(), t->appliedContent, t->rect.left, t->rect.top,
                          t->rect.right, t->rect.bottom});
    // The pure diff compares the old window with the new expectation; patch the comparison so that
    // a tile whose fallback state differs from a fresh probe (a redirected window after a failed
    // swap chain) is compared with its own expectation under the new settings.
    {
        std::map<std::string, std::vector<long>> byId;
        for (long i = 0; i < long(before.size()); ++i) byId[before[size_t(i)].id].push_back(i);
        std::map<std::string, size_t> taken;
        for (size_t j = 0; j < after.size(); ++j)
        {
            auto &list = byId[after[j].id];
            auto &n = taken[after[j].id];
            if (n >= list.size()) continue;
            Tile &old = *tiles[size_t(list[n++])];
            if (!old.layer.failed) continue;
            Tile probe;
            probe.w = *placement[j].w;
            probe.screen = placement[j].monitor;
            probe.layer.failed = true;
            after[j].window = expectedWindow(probe).text();
            before[size_t(list[n - 1])].window = actualWindow(old, expectedWindow(probe)).text();
        }
    }
    const auto changes = reloaddiff::diff(before, after);

    // Phase 1, with `tiles` intact (helpers such as positionTileWindow look at every tile): update
    // the windows that stay. Phase 2 hands ownership over; the new list never holds empty slots.
    std::vector<long> keep(placement.size(), -1), oldOf(placement.size(), -1);
    std::vector<long> gone;
    std::vector<size_t> fresh;
    for (const auto &c : changes)
    {
        using reloaddiff::Change;
        switch (c.change)
        {
        case Change::kept: reloadStats.kept++; break;
        case Change::moved: reloadStats.moved++; break;
        case Change::changed: reloadStats.changed++; break;
        case Change::rebuilt: reloadStats.rebuilt++; break;
        case Change::added: reloadStats.added++; break;
        case Change::removed: reloadStats.removed++; break;
        }
        if (c.change == Change::removed)
        {
            gone.push_back(c.before);
            continue;
        }
        const auto &p = placement[size_t(c.after)];
        if (c.change == Change::added || c.change == Change::rebuilt)
        {
            if (c.change == Change::rebuilt) oldOf[size_t(c.after)] = c.before;
            fresh.push_back(size_t(c.after));
            continue;
        }
        Tile *t = tiles[size_t(c.before)].get();
        const bool redraw = c.change == Change::changed;
        t->w = *p.w;
        if (t->expandedDetail)
        {
            t->expandedDetail = false;
            invalidate(*t, "collapsed hover card");
        }
        if (t->hwnd && !(GetWindowLongPtrW(t->hwnd, GWL_STYLE) & WS_CHILD))
        {
            if (t->w.surface == "top" || t->w.surface == "dock")
                SetPropW(t->hwnd, L"DesktopStudio.Surface", reinterpret_cast<HANDLE>(INT_PTR(t->w.surface == "top" ? 1 : 2)));
            else
                RemovePropW(t->hwnd, L"DesktopStudio.Surface");
        }
        glideTo(*t, p.rect);
        if (redraw)
        {
            reshapeTile(*t);
            invalidate(*t, "profile applied in place");
        }
        keep[size_t(c.after)] = c.before;
    }
    // Phase 2: take ownership apart. `tiles` holds only the kept windows while new ones are made.
    std::vector<std::unique_ptr<Tile>> next(placement.size()), replaced(placement.size()), leaving;
    for (size_t j = 0; j < placement.size(); ++j)
    {
        if (keep[j] >= 0) next[j] = std::move(tiles[size_t(keep[j])]);
        if (oldOf[j] >= 0) replaced[j] = std::move(tiles[size_t(oldOf[j])]);
    }
    for (long i : gone) leaving.push_back(std::move(tiles[size_t(i)]));
    tiles.clear();
    std::vector<size_t> keptAt; // placement index of each tile in `tiles` while new ones are made
    for (size_t j = 0; j < next.size(); ++j)
        if (next[j])
        {
            tiles.push_back(std::move(next[j]));
            keptAt.push_back(j);
        }
    {
        // New and replacement windows: created hidden, rendered, then shown.
        for (size_t index : fresh)
        {
            const auto &p = placement[index];
            auto t = std::make_unique<Tile>();
            t->w = *p.w;
            t->screen = p.monitor;
            t->rect = p.rect;
            auto &old = replaced[index];
            if (old)
            {
                t->redraws = old->redraws;
                t->hover = false;
            }
            tileWindow(*t, false);
            if (!harness && t->hwnd)
            {
                t->visible = true;
                paint(*t);
                const bool crossfade = old && old->hwnd && old->visible && IsWindowVisible(old->hwnd) &&
                                       (GetWindowLongPtrW(old->hwnd, GWL_STYLE) & WS_CHILD) ==
                                           (GetWindowLongPtrW(t->hwnd, GWL_STYLE) & WS_CHILD) &&
                                       GetParent(old->hwnd) == GetParent(t->hwnd) &&
                                       ((GetWindowLongPtrW(old->hwnd, GWL_EXSTYLE) ^ GetWindowLongPtrW(t->hwnd, GWL_EXSTYLE)) &
                                        WS_EX_TOPMOST) == 0;
                if (!old && animate && t->w.animate && t->layer.base) t->layer.opacity(compositor, 0.f, 1.f, TileFadeInSeconds);
                revealTile(*t, crossfade ? old->hwnd : nullptr);
            }
            else if (harness)
                t->visible = true;
            next[index] = std::move(t);
        }
    }
    for (size_t k = 0; k < keptAt.size(); ++k) next[keptAt[k]] = std::move(tiles[k]);
    tiles.clear();
    for (auto &t : next)
        if (t) tiles.push_back(std::move(t));
    for (auto &old : replaced)
        if (old) retireTile(std::move(old), animate);
    for (auto &old : leaving) retireTile(std::move(old), animate);
    if (tiles.empty() && dockBackings.empty())
    {
        finishRetiring(true);
        compositor.close();
    }
    // Glides that were running for tiles still placed but not re-targeted above are dropped with
    // the old list; the new list holds every glide that should run now.
    hoverRects = std::move(glides);
    if (!hoverRects.empty()) setTick(TimerHoverExpansion, true, 16);
    else setTick(TimerHoverExpansion, false, 0);
    if (!harness && !preview)
    {
        if (!current.hideWindowsTaskbar) hiddenTaskbarSpace.restore();
        else if (hiddenTaskbarSpace.reclaim(current, monitors)) refreshMonitors(true);
    }
    building = false;
    settleJoins(); // joined desktop cards (widget_joins_live.hpp)
    if (harness)
    {
        for (auto &t : tiles) t->visible = true;
        adjustDemand();
    }
    else
    {
        visibility();
        adjustDemand();
    }
    noteTilesApplied();
    islandProcess.sync();
    wallpaperProcess.sync();
    lidFoldProcess.sync();
    return true;
}
// Every layout pass that used to rebuild: in place when possible.
void applyLayout()
{
    try
    {
        if (reflowInPlace()) return;
    }
    catch (const std::exception &e)
    {
        lifecycle::log(L"layout: in-place update failed (" + wide(e.what()) + L"); rebuilding");
    }
    reloadStats.fullRebuilds++;
    reflow(true);
}
