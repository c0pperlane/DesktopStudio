#pragma once

// Joined desktop cards (widget_joins.hpp): geometry, snapping priority, rendered seams, and
// right-aligned outer strokes after a drag snap. Codes 260-269 from --self-test.
namespace JoinChecks
{
inline JoinCard card(const char *id, RECT r, const char *surface = "desktop", size_t screen = 0)
{
    return {id, r, screen, surface};
}
inline CardJoins joinsOf(const char *id, const std::vector<JoinCard> &all, unsigned dpi = 96)
{
    for (auto &c : all)
        if (c.id == id) return cardJoinsFor(c, all, dpi);
    return {};
}

inline bool geometry()
{
    // Stacked, same width: one span each, on the shared side only.
    std::vector<JoinCard> stack{card("a", {0, 0, 200, 100}), card("b", {0, 100, 200, 180})};
    auto a = joinsOf("a", stack), b = joinsOf("b", stack);
    bool ok = a.sides[JoinBottom].size() == 1 && a.sides[JoinBottom][0].id == "b" && a.sides[JoinBottom][0].begin == 0 &&
              a.sides[JoinBottom][0].end == 200 && a.sides[JoinTop].empty() && a.sides[JoinLeft].empty() &&
              a.sides[JoinRight].empty() && b.sides[JoinTop].size() == 1 && b.sides[JoinTop][0].id == "a";
    // Side by side.
    std::vector<JoinCard> row{card("a", {0, 0, 200, 100}), card("b", {200, 10, 320, 110})};
    ok &= joinsOf("a", row).sides[JoinRight].size() == 1 && joinsOf("b", row).sides[JoinLeft].size() == 1;
    // A one-pixel rounding gap joins; a 3 px gap at 100% does not; at 150% two pixels still join.
    ok &= joinsOf("a", {card("a", {0, 0, 200, 100}), card("b", {0, 101, 200, 180})}).any();
    ok &= !joinsOf("a", {card("a", {0, 0, 200, 100}), card("b", {0, 103, 200, 180})}).any();
    ok &= joinsOf("a", {card("a", {0, 0, 200, 100}), card("b", {0, 102, 200, 180})}, 144).any();
    // Corners touching only, or a sliver of shared edge, stay separate; so do other surfaces and displays.
    ok &= !joinsOf("a", {card("a", {0, 0, 200, 100}), card("b", {200, 100, 300, 180})}).any();
    ok &= !joinsOf("a", {card("a", {0, 0, 200, 100}), card("b", {190, 100, 400, 180})}).any();
    ok &= !joinsOf("a", {card("a", {0, 0, 200, 100}), card("b", {0, 100, 200, 180}, "top")}).any();
    ok &= !joinsOf("a", {card("a", {0, 0, 200, 100}), card("b", {0, 100, 200, 180}, "desktop", 1)}).any();
    ok &= !joinsOf("a", {card("a", {0, 0, 200, 100}), card("b", {0, 100, 200, 180}, "pinned")}).any();
    // Groups follow joins transitively.
    std::vector<JoinCard> chain{card("a", {0, 0, 200, 100}), card("b", {0, 100, 200, 180}), card("c", {200, 100, 300, 180}),
                                card("far", {600, 0, 700, 100})};
    std::vector<std::pair<std::string, CardJoins>> joined;
    for (auto &c : chain) joined.push_back({c.id, cardJoinsFor(c, chain, 96)});
    auto group = joinedGroup("a", joined);
    ok &= group.size() == 3 && std::find(group.begin(), group.end(), "far") == group.end();
    return ok;
}

inline bool corners()
{
    const float r = 22, border = 2;
    // Full overlap: the shared corners square off, the outer ones stay round.
    auto a = joinsOf("a", {card("a", {0, 0, 200, 100}), card("b", {0, 100, 200, 180})});
    auto ra = joinedCornerRadii(a, 200, 100, r);
    bool ok = ra[0] == r && ra[1] == r && ra[2] == 0 && ra[3] == 0;
    // No joins: all round, clamped to half the short side.
    auto none = joinedCornerRadii({}, 200, 30, r);
    ok &= none[0] == 15 && none[1] == 15 && none[2] == 15 && none[3] == 15;
    // Partial overlap, narrower card below: the wide card keeps every corner; the narrow one squares its top.
    std::vector<JoinCard> narrow{card("a", {0, 0, 200, 100}), card("b", {50, 100, 150, 180})};
    auto wide = joinedCornerRadii(joinsOf("a", narrow), 200, 100, r);
    auto under = joinedCornerRadii(joinsOf("b", narrow), 100, 80, r);
    ok &= wide[0] == r && wide[1] == r && wide[2] == r && wide[3] == r;
    ok &= under[0] == 0 && under[1] == 0 && under[2] == r && under[3] == r;
    // Offset: only the overlapped end squares on each card.
    std::vector<JoinCard> offset{card("a", {0, 0, 200, 100}), card("b", {100, 100, 300, 180})};
    auto upper = joinedCornerRadii(joinsOf("a", offset), 200, 100, r);
    auto lower = joinedCornerRadii(joinsOf("b", offset), 200, 80, r);
    ok &= upper[2] == 0 && upper[3] == r && lower[0] == 0 && lower[1] == r;
    // A neighbour edge that ends inside the curve still squares that corner (no notch).
    std::vector<JoinCard> inside{card("a", {0, 0, 200, 100}), card("b", {10, 100, 200, 180})};
    ok &= joinedCornerRadii(joinsOf("a", inside), 200, 100, r)[3] == 0;
    // The stroke opens only along the shared span, less one stroke at each end.
    auto openings = joinOpenings(joinsOf("a", narrow), 200, 100, border);
    ok &= openings.size() == 1 && openings[0].side == JoinBottom && openings[0].begin == 52 && openings[0].end == 148;
    ok &= joinStrokeHidden(joinsOf("a", narrow), JoinBottom, 100, 200, 100, border) &&
          !joinStrokeHidden(joinsOf("a", narrow), JoinBottom, 40, 200, 100, border) &&
          !joinStrokeHidden(joinsOf("a", narrow), JoinTop, 100, 200, 100, border) &&
          !joinStrokeHidden(joinsOf("a", narrow), JoinLeft, 50, 200, 100, border) &&
          !joinStrokeHidden(joinsOf("a", narrow), JoinRight, 50, 200, 100, border);
    // DIP units: spans are pixels, the card is measured in DIPs at 150%.
    auto scaledJoins = joinsOf("a", {card("a", {0, 0, 300, 150}), card("b", {0, 150, 300, 270})}, 144);
    auto dip = joinedCornerRadii(scaledJoins, 200, 100, r, 1.5f);
    ok &= dip[0] == r && dip[2] == 0 && dip[3] == 0;
    return ok;
}

inline bool seams()
{
    // A rounding overlap or gap closes on the card being placed; neighbour strokes line up.
    std::vector<JoinCard> overlap{card("a", {0, 0, 200, 101}), card("b", {0, 100, 200, 180})};
    RECT b = closeJoinSeams(overlap[1], overlap, 144), a = closeJoinSeams(overlap[0], overlap, 144);
    bool ok = b.top == 101 && b.bottom == 180 && a.bottom == 100 && a.top == 0;
    std::vector<JoinCard> aligned{card("a", {0, 0, 200, 100}), card("b", {1, 100, 201, 180})};
    RECT moved = closeJoinSeams(aligned[1], aligned, 96);
    ok &= moved.left == 0 && moved.right == 200;
    // Aligned across a padding gap too, but not across the display.
    std::vector<JoinCard> gap{card("a", {0, 0, 200, 100}), card("b", {0, 116, 201, 180}), card("c", {0, 600, 199, 700})};
    ok &= closeJoinSeams(gap[1], gap, 96).right == 200 && closeJoinSeams(gap[2], gap, 96).right == 199;
    // Far apart: untouched.
    std::vector<JoinCard> apart{card("a", {0, 0, 200, 100}), card("b", {0, 110, 200, 180})};
    RECT same = closeJoinSeams(apart[1], apart, 96);
    ok &= EqualRect(&same, &apart[1].rect);
    return ok;
}

// Near-equal widths put a center or a distant card's edge within reach of the edge being
// lined up. Edge alignment with the neighbour wins.
inline bool snapPriority()
{
    Profile profile;
    auto &settings = profile.dragSnap;
    settings.paddings = {16, 24, 32};
    const std::vector<std::pair<int, int>> neighbour{{100, 316}};
    // Center of a 216 card for a 211 card is 103; right alignment is 105.
    bool ok = dragAxis(103.8, 211, 2000, 96, settings, false, neighbour).dip == 105;
    // A distant card whose right edge is 2 DIP further: the neighbour still wins.
    const std::vector<std::pair<int, int>> both{{100, 316}, {500, 318}};
    ok &= dragAxis(106.5, 211, 2000, 96, settings, false, both, {true, false}).dip == 105;
    // With no neighbour in reach, the distant card still snaps.
    ok &= dragAxis(106.5, 211, 2000, 96, settings, false, both, {false, false}).dip == 107;
    // Centers still snap when no edge is in reach.
    ok &= dragAxis(160., 100, 2000, 96, settings, false, {{100, 316}}).dip == 158;
    return ok;
}

inline bool ensureFactories(bool &created)
{
    created = false;
    if (!d2d)
    {
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d))) return false;
        created = true;
    }
    if (!dw && FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown **)&dw)))
        return false;
    return true;
}

// Raster two joined spacer cards and check the seam pixel by pixel.
inline bool renderedSeam(IWICImagingFactory *factory, unsigned dpi)
{
    const int width = scaled(200, dpi), top = scaled(100, dpi), bottom = scaled(80, dpi);
    auto make = [&](Tile &t) {
        t.w.type = "spacer";
        t.w.surface = "desktop";
        t.w.finish = "outline";
        t.w.hasTheme = true;
        t.w.theme.radius = 22;
        t.w.theme.panel = t.w.theme.bg = 0x202020;
        t.w.theme.border = 0xc0c0c0;
        t.w.theme.accent = t.w.theme.accent2 = 0x4080ff;
    };
    Tile plain, upper, lower, wideUpper;
    make(plain);
    make(upper);
    make(lower);
    make(wideUpper);
    std::vector<JoinCard> stack{card("u", {0, 0, width, top}), card("l", {0, top, width, top + bottom})};
    upper.joins = joinsOf("u", stack, dpi);
    lower.joins = joinsOf("l", stack, dpi);
    std::vector<JoinCard> narrow{card("u", {0, 0, width, top}), card("l", {width / 4, top, width * 3 / 4, top + bottom})};
    wideUpper.joins = joinsOf("u", narrow, dpi);
    std::vector<DWORD> p, u, l, wu;
    if (!EdgeChecks::raster(factory, plain, dpi, width, top, p) || !EdgeChecks::raster(factory, upper, dpi, width, top, u) ||
        !EdgeChecks::raster(factory, lower, dpi, width, bottom, l) ||
        !EdgeChecks::raster(factory, wideUpper, dpi, width, top, wu))
        return false;
    auto at = [&](const std::vector<DWORD> &px, int x, int y) { return px[size_t(y) * width + x]; };
    auto alpha = [](DWORD c) { return c >> 24; };
    const int mid = width / 2, last = top - 1;
    const DWORD faceU = at(u, mid, top / 2), faceL = at(l, mid, bottom / 2);
    bool ok = true;
    // Unjoined: the bottom row carries the stroke and the corner is cut.
    ok &= at(p, mid, last) != at(p, mid, top / 2) && alpha(at(p, 0, last)) < 255;
    // Joined: no stroke across the seam on either card (the upper card draws the faint divider on its last row).
    ok &= at(u, mid, last) != at(p, mid, last) && at(l, mid, 0) == faceL;
    const int clear = std::max(2, scaled(4, dpi)); // inside the opening, before the divider starts
    ok &= at(u, clear, last) == faceU && at(u, width - 1 - clear, last) == faceU;
    // Square, opaque shared corners whose outer strokes run straight to the seam; outer corners still round.
    ok &= alpha(at(u, 0, last)) == 255 && alpha(at(u, width - 1, last)) == 255 && at(u, 0, last) == at(u, 0, top / 2);
    ok &= alpha(at(l, 0, 0)) == 255 && at(l, 0, 0) == at(l, 0, bottom / 2);
    ok &= alpha(at(u, 0, 0)) < 255 && alpha(at(l, 0, bottom - 1)) < 255;
    // Stroke kept on the outer sides and the far edge.
    ok &= at(u, 0, top / 2) != faceU && at(u, mid, 0) != faceU && at(l, mid, bottom - 1) != faceL;
    // Narrower card below: the wide card's own corners stay round and its stroke continues outside the span.
    ok &= alpha(at(wu, 0, last)) < 255 && at(wu, width / 8 + scaled(12, dpi), last) == at(p, width / 8 + scaled(12, dpi), last);
    ok &= at(wu, mid, last) != at(p, mid, last);
    return ok;
}

// A cores card dragged under a CPU card and snapped right-aligned (touching, then 16 DIP below):
// the outer right strokes land in the same pixel column. Two different widths and types.
inline bool rightAlignedStrokes(IWICImagingFactory *factory, unsigned dpi)
{
    const auto savedMonitors = monitors;
    const auto savedSnap = current.dragSnap;
    std::vector<std::unique_ptr<Tile>> savedTiles;
    savedTiles.swap(tiles);
    bool ok = true;
    Display d{reinterpret_cast<HMONITOR>(intptr_t(0x5151)), {0, 0, MulDiv(2560, int(dpi), 96), MulDiv(1440, int(dpi), 96)},
              {0, 0, MulDiv(2560, int(dpi), 96), MulDiv(1400, int(dpi), 96)}, dpi, L"J", true};
    monitors = {d};
    current.dragSnap.enabled = current.dragSnap.edges = current.dragSnap.centers = true;
    current.dragSnap.paddings = {16, 24, 32};
    current.dragSnap.reference = "work";
    auto cpu = std::make_unique<Tile>();
    cpu->w.id = "cpu";
    cpu->w.type = "cpu";
    cpu->w.surface = "desktop";
    cpu->w.x = 1001;
    cpu->w.y = 65;
    cpu->w.w = 217;
    cpu->w.h = 96;
    const LONG cl = freeWidgetOffset(cpu->w.x, cpu->w.w, widthOf(d.work), dpi), ct = scaled(cpu->w.y, dpi);
    cpu->rect = {cl, ct, cl + scaled(cpu->w.w, dpi), ct + scaled(cpu->w.h, dpi)};
    Tile *cpuTile = cpu.get();
    tiles.push_back(std::move(cpu));
    for (int gap : {0, 16})
        for (double nudge : {-2.5, -1., 0., 1.5, 2.5})
        {
            Tile cores;
            cores.w.id = "cores";
            cores.w.type = "cores";
            cores.w.surface = "desktop";
            cores.w.w = 211;
            cores.w.h = 143;
            cores.screen = 0;
            cores.dragDesktopSize = {211, 143};
            cores.dragOrigin = {scaled(200, dpi), scaled(700, dpi), scaled(411, dpi), scaled(843, dpi)};
            cores.dragStart = {cores.dragOrigin.left + scaled(20, dpi), cores.dragOrigin.top + scaled(20, dpi)};
            // Hold it so its right edge sits `nudge` DIP from the CPU card's and its top `gap` (+0.6) below.
            const double rightDip = cpuTile->rect.right * 96. / dpi + nudge;
            POINT pointer{LONG(std::lround((rightDip - 211) * dpi / 96.)) + scaled(20, dpi),
                          cpuTile->rect.bottom + scaled(gap, dpi) + LONG(std::lround(.6 * dpi / 96)) + scaled(20, dpi)};
            const auto drop = freeDrop(cores, pointer, d, 0);
            RECT placed = closeJoinSeams(card("cores", drop.rect), {card("cpu", cpuTile->rect), card("cores", drop.rect)}, dpi);
            ok &= placed.right == cpuTile->rect.right && (gap > 0 || placed.top == cpuTile->rect.bottom);
            // Rendered: the last painted column of each card at mid height, in screen pixels.
            Tile drawnCpu, drawnCores;
            drawnCpu.w = cpuTile->w;
            drawnCores.w = cores.w;
            drawnCpu.screen = drawnCores.screen = 0;
            std::vector<JoinCard> pair{card("cpu", cpuTile->rect), card("cores", placed)};
            drawnCpu.joins = joinsOf("cpu", pair, dpi);
            drawnCores.joins = joinsOf("cores", pair, dpi);
            std::vector<DWORD> a, b;
            const int aw = widthOf(cpuTile->rect), ah = heightOf(cpuTile->rect), bw = widthOf(placed), bh = heightOf(placed);
            if (!EdgeChecks::raster(factory, drawnCpu, dpi, aw, ah, a) || !EdgeChecks::raster(factory, drawnCores, dpi, bw, bh, b))
            {
                ok = false;
                continue;
            }
            auto lastColumn = [](const std::vector<DWORD> &px, int w, int y) {
                for (int x = w - 1; x >= 0; --x)
                    if ((px[size_t(y) * w + x] >> 24) > 0) return x;
                return -1;
            };
            ok &= cpuTile->rect.left + lastColumn(a, aw, ah / 2) == placed.left + lastColumn(b, bw, bh / 2);
            // The stroke colour of that column matches too (both opaque outer strokes).
            ok &= (a[size_t(ah / 2) * aw + aw - 1] >> 24) == 255 && (b[size_t(bh / 2) * bw + bw - 1] >> 24) == 255;
        }
    tiles.clear();
    tiles.swap(savedTiles);
    monitors = savedMonitors;
    current.dragSnap = savedSnap;
    return ok;
}
} // namespace JoinChecks

int cardJoinSelfTest()
{
    if (!JoinChecks::geometry()) return 260;
    if (!JoinChecks::corners()) return 261;
    if (!JoinChecks::seams()) return 262;
    if (!JoinChecks::snapPriority()) return 263;
    bool created = false;
    if (!JoinChecks::ensureFactories(created)) return 264;
    IWICImagingFactory *factory = nullptr;
    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IWICImagingFactory),
                     reinterpret_cast<void **>(&factory));
    const bool previousContrast = contrast;
    contrast = false;
    const auto previousCores = sensors.cores;
    if (sensors.cores.empty()) sensors.cores.assign(16, 40.);
    int failed = factory ? 0 : 265;
    for (unsigned dpi : {96u, 120u, 144u})
    {
        if (!failed && !JoinChecks::renderedSeam(factory, dpi)) failed = 266;
        if (!failed && !JoinChecks::rightAlignedStrokes(factory, dpi)) failed = 267;
    }
    sensors.cores = previousCores;
    contrast = previousContrast;
    release(factory);
    if (created)
    {
        freeFonts();
        release(dw);
        release(d2d);
    }
    if (com) CoUninitialize();
    return failed;
}

// --render-joins <dir>: joined cards at 100% and 150% (joins-100.png, joins-150.png).
inline bool writePng(IWICImagingFactory *factory, const std::wstring &path, const std::vector<DWORD> &pixels, int width, int height)
{
    IWICBitmap *bitmap = nullptr;
    IWICStream *stream = nullptr;
    IWICBitmapEncoder *encoder = nullptr;
    IWICBitmapFrameEncode *frame = nullptr;
    HRESULT hr = factory->CreateBitmapFromMemory(width, height, GUID_WICPixelFormat32bppBGRA, width * 4,
                                                 UINT(pixels.size() * 4), (BYTE *)pixels.data(), &bitmap);
    if (SUCCEEDED(hr)) hr = factory->CreateStream(&stream);
    if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
    if (SUCCEEDED(hr)) hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
    if (SUCCEEDED(hr)) hr = encoder->Initialize(stream, WICBitmapEncoderNoCache);
    if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&frame, nullptr);
    if (SUCCEEDED(hr)) hr = frame->Initialize(nullptr);
    if (SUCCEEDED(hr)) hr = frame->SetSize(width, height);
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&format);
    if (SUCCEEDED(hr)) hr = frame->WriteSource(bitmap, nullptr);
    if (SUCCEEDED(hr)) hr = frame->Commit();
    if (SUCCEEDED(hr)) hr = encoder->Commit();
    release(frame);
    release(encoder);
    release(stream);
    release(bitmap);
    return SUCCEEDED(hr);
}
int renderJoinedCards(const std::wstring &dir)
{
    galleryMode = true;
    IWICImagingFactory *factory = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IWICImagingFactory),
                                reinterpret_cast<void **>(&factory))))
        return 4;
    current.theme = stockTheme("Midnight");
    sensors.cpu = 32;
    sensors.mem = 9.7 * 1073741824;
    sensors.memTotal = 32. * 1073741824;
    sensors.cores = {12, 23, 52, 69, 24, 45, 20, 11, 78, 33, 47, 38, 27, 14, 41, 55};
    for (int i = 0; i < 60; ++i) sensors.history.push_back(30 + 25 * std::sin(i * .3));
    struct Item { const char *type; int x, y, w, h; int opacity; const char *preset; };
    // Columns: joined stack; translucent stack over a busy backdrop; narrower card below; side by side; unjoined reference.
    const std::vector<Item> items{
        {"cpu", 16, 16, 216, 96, 100, "Midnight"},     {"cores", 16, 112, 216, 150, 100, "Midnight"},
        {"cpu", 248, 16, 216, 96, 55, "Midnight"},     {"cores", 248, 112, 216, 150, 55, "Midnight"},
        {"cpu", 480, 16, 260, 96, 100, "Smoke"},       {"memory", 520, 112, 180, 110, 100, "Smoke"},
        {"memory", 480, 290, 170, 110, 100, "Midnight"}, {"cpu", 650, 290, 200, 110, 100, "Midnight"},
        {"cpu", 16, 290, 216, 96, 100, "Midnight"},    {"cores", 16, 398, 216, 150, 100, "Midnight"},
        {"cpu", 248, 290, 216, 96, 100, "Inkline"},    {"cores", 248, 386, 216, 150, 100, "Inkline"},
    };
    int rc = 0;
    for (unsigned dpi : {96u, 144u})
    {
        const int width = scaled(866, dpi), height = scaled(566, dpi);
        std::vector<DWORD> canvas(size_t(width) * height);
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x)
            {
                // A banded backdrop so a doubled or missing row of a translucent face would show.
                const float u = float(x) / width, v = float(y) / height;
                unsigned c = blend(0x2b4a6f, 0x7a3b5e, std::clamp(u * .8f + v * .4f, 0.f, 1.f));
                if (((x / scaled(9, dpi)) + (y / scaled(9, dpi))) % 2 && u > .27f && u < .55f && v < .5f) c = blend(c, 0xffffff, .25f);
                canvas[size_t(y) * width + x] = 0xff000000 | c;
            }
        std::vector<JoinCard> cards;
        for (size_t i = 0; i < items.size(); ++i)
        {
            const auto &it = items[i];
            const LONG l = scaled(it.x, dpi), t = scaled(it.y, dpi);
            cards.push_back(JoinChecks::card(std::to_string(i).c_str(), {l, t, l + scaled(it.w, dpi), t + scaled(it.h, dpi)}));
        }
        for (auto &c : cards) c.rect = closeJoinSeams(c, cards, dpi);
        for (size_t i = 0; i < items.size(); ++i)
        {
            Tile tile;
            tile.w.type = items[i].type;
            tile.w.surface = "desktop";
            tile.w.hasTheme = true;
            tile.w.theme = stockTheme(items[i].preset);
            tile.w.theme.backgroundOpacity = items[i].opacity;
            tile.joins = cardJoinsFor(cards[i], cards, dpi);
            const RECT &r = cards[i].rect;
            std::vector<DWORD> px;
            if (!EdgeChecks::raster(factory, tile, dpi, widthOf(r), heightOf(r), px)) { rc = 5; continue; }
            for (int y = 0; y < heightOf(r); ++y)
                for (int x = 0; x < widthOf(r); ++x)
                {
                    const DWORD s = px[size_t(y) * widthOf(r) + x];
                    DWORD &d = canvas[size_t(r.top + y) * width + r.left + x];
                    const unsigned a = unsigned(s >> 24);
                    auto ch = [&](int shift) {
                        return std::min(255u, unsigned((s >> shift) & 255) + (unsigned((d >> shift) & 255) * (255 - a) + 127) / 255);
                    };
                    d = 0xff000000 | (ch(16) << 16) | (ch(8) << 8) | ch(0);
                }
        }
        const std::wstring path = dir + (dpi == 96 ? L"\\joins-100.png" : L"\\joins-150.png");
        if (!writePng(factory, path, canvas, width, height)) rc = 6;
    }
    release(factory);
    return rc;
}
