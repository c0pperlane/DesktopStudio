#pragma once

// The speaker icon's reading in galleryMode (offscreen samples and checks): -1 draws the unknown level.
struct SampleVolume { int level = -1; bool mute = false; } sampleVolume;

// One fan blade for the Fans widget, in a unit circle pointing up: a swept blade from the hub to the
// rim. Kept per factory (the factory is held so a recreated one never matches a stale pointer).
inline ID2D1PathGeometry *fanBladeGeometry()
{
    static ID2D1PathGeometry *blade = nullptr;
    static ID2D1Factory *owner = nullptr;
    if (owner != d2d)
    {
        release(blade);
        release(owner);
        owner = d2d;
        if (owner) owner->AddRef();
        ID2D1GeometrySink *sink = nullptr;
        if (owner && SUCCEEDED(owner->CreatePathGeometry(&blade)) && SUCCEEDED(blade->Open(&sink)))
        {
            sink->BeginFigure(D2D1::Point2F(.12f, -.2f), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(.5f, -.36f), D2D1::Point2F(.62f, -.8f), D2D1::Point2F(.22f, -1.f)));
            sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(-.06f, -1.03f), D2D1::Point2F(-.24f, -.66f), D2D1::Point2F(-.13f, -.2f)));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (FAILED(sink->Close())) release(blade);
            sink->Release();
        }
        else release(blade);
    }
    return blade;
}

// Shared renderer for resident HWNDs and the offscreen style proof.
class Card
{
    Tile &tile;
    ID2D1RenderTarget *r;
    ID2D1SolidColorBrush *brush;
    const Theme &theme;
    float w, h, pad;
    float pixelsPerDip;
    ULONGLONG frameTime;
    float taskOuterRadius=0;
    D2D1_POINT_2F origin;
    D2D1_POINT_2F logicalOrigin{}; // origin at the card's own corner (tile.rect), before tab shoulders
    unsigned base, accent, secondary, track;
    static constexpr float tau = 6.28318530718f;
    static D2D1_POINT_2F point(float x, float y)
    {
        return D2D1::Point2F(x, y);
    }
    static D2D1_POINT_2F radial(float x, float y, float radius, float turns)
    {
        float angle = tau * turns;
        return point(x + std::sin(angle) * radius, y - std::cos(angle) * radius);
    }
    void ink(unsigned color)
    {
        brush->SetColor(rgb(color));
    }
    float pixelWeight(float dips) const
    {
        return std::max(1.f, std::round(dips * pixelsPerDip)) / pixelsPerDip;
    }
    // For a centered pen, snap its leading edge. Odd-pixel pens then sit on half pixels.
    float snap(float value, float offset, float pen = 0) const
    {
        return std::floor((value + offset - pen / 2) * pixelsPerDip + .5f) / pixelsPerDip - offset + pen / 2;
    }
    void stroke(D2D1_POINT_2F a, D2D1_POINT_2F b, unsigned color, float weight = 1)
    {
        weight = pixelWeight(weight);
        if (a.y == b.y)
        {
            a.y = b.y = snap(a.y, origin.y, weight);
            a.x = snap(a.x, origin.x);
            b.x = snap(b.x, origin.x);
        }
        else if (a.x == b.x)
        {
            a.x = b.x = snap(a.x, origin.x, weight);
            a.y = snap(a.y, origin.y);
            b.y = snap(b.y, origin.y);
        }
        ink(color);
        r->DrawLine(a, b, brush, weight);
    }
    void line(float x, float y, float ex, float ey, unsigned color, float weight = 1)
    {
        stroke(point(x, y), point(ex, ey), color, weight);
    }
    void dot(float x, float y, float radius, unsigned color)
    {
        if (radius <= 0)
            return;
        ink(color);
        r->FillEllipse(D2D1::Ellipse(point(x, y), radius, radius), brush);
    }
    void ring(float x, float y, float radius, unsigned color, float weight = 1)
    {
        if (radius <= 0)
            return;
        ink(color);
        weight = pixelWeight(weight);
        float left = snap(x - radius, origin.x, weight), right = snap(x + radius, origin.x, weight);
        float top = snap(y - radius, origin.y, weight), bottom = snap(y + radius, origin.y, weight);
        if (right > left && bottom > top)
            r->DrawEllipse(D2D1::Ellipse(point((left + right) / 2, (top + bottom) / 2),
                                        (right - left) / 2, (bottom - top) / 2), brush, weight);
    }
    // A fan: its housing ring, five blades turned by phase (in turns) and the hub. Above ~3500 RPM
    // (blur > 0) the blades leave fading copies and a faint swept disc instead of turning faster.
    void fanShape(float x, float y, float size, unsigned color, double phase, double blur, float pen)
    {
        if (size < 4)
            return;
        const float radius = size / 2, cx = x + radius, cy = y + radius;
        ring(cx, cy, radius - pen / 2, color, pen);
        const float reach = radius - pen * 1.6f;
        if (reach <= 1)
            return;
        auto *blade = fanBladeGeometry();
        D2D1_MATRIX_3X2_F saved;
        r->GetTransform(&saved);
        auto blades = [&](double turns, float opacity) {
            ink(color);
            brush->SetOpacity(opacity);
            for (int i = 0; i < 5; i++)
            {
                const float angle = float(std::fmod(turns + i / 5.0, 1.0) * 360.0);
                if (blade)
                {
                    r->SetTransform(D2D1::Matrix3x2F::Scale(reach, reach) * D2D1::Matrix3x2F::Rotation(angle) *
                                    D2D1::Matrix3x2F::Translation(cx, cy) * saved);
                    r->FillGeometry(blade, brush);
                }
                else
                {
                    const float a = angle * tau / 360;
                    r->DrawLine(point(cx + std::sin(a) * reach * .25f, cy - std::cos(a) * reach * .25f),
                                point(cx + std::sin(a) * reach, cy - std::cos(a) * reach), brush, std::max(pen, reach * .3f));
                }
            }
            r->SetTransform(saved);
        };
        if (blur > 0)
        {
            ink(color);
            brush->SetOpacity(float(.12 * blur));
            r->FillEllipse(D2D1::Ellipse(point(cx, cy), reach, reach), brush);
            for (int k = 3; k >= 1; k--)
                blades(phase - k * .03 * blur, float(.2 * blur));
        }
        blades(phase, blur > 0 ? float(1 - .4 * blur) : 1.f);
        brush->SetOpacity(1.f);
        dot(cx, cy, reach * .26f, color);
        dot(cx, cy, reach * .1f, base);
    }
    void block(float x, float y, float ex, float ey, float radius, unsigned color)
    {
        if (ex <= x || ey <= y)
            return;
        radius = std::min(radius, std::min((ex - x) / 2, (ey - y) / 2));
        ink(color);
        r->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, ex, ey), radius, radius), brush);
    }
    void text(const std::wstring &s, float x, float y, float ex, float ey, float size, unsigned color,
              bool bold = false)
    {
        textLine(tile, s, x, y, ex, ey, size, color, bold);
    }
    void fitted(const std::wstring &s, float x, float y, float ex, float ey, float size, unsigned color,
                bool bold, DWRITE_TEXT_ALIGNMENT alignment = DWRITE_TEXT_ALIGNMENT_LEADING)
    {
        if (s.empty() || ex <= x || ey <= y)
            return;
        IDWriteTextLayout *layout = nullptr;
        auto format = font(theme.font, size, bold);
        if (format && SUCCEEDED(dw->CreateTextLayout(s.c_str(), UINT32(s.size()), format, 8192, 256, &layout)))
        {
            DWRITE_TEXT_METRICS metrics{};
            if (SUCCEEDED(layout->GetMetrics(&metrics)) && metrics.widthIncludingTrailingWhitespace > ex - x)
                size = std::max(8.f, std::floor(size * (ex - x) / metrics.widthIncludingTrailingWhitespace));
            layout->Release();
        }
        textLine(tile, s, x, y, ex, ey, size, color, bold, alignment);
    }
    std::wstring longDate(const SYSTEMTIME &now)
    {
        wchar_t buff[192]{};
        if (GetDateFormatEx(widgetLocale(), DATE_LONGDATE, &now, nullptr, buff, 192, nullptr))
            return buff;
        return clockText(true);
    }
    // "Saturday, 21 November" in the user's month/day order. The clock face does not repeat the year.
    std::wstring weekdayDate(const SYSTEMTIME &now)
    {
        constexpr LCTYPE monthDayPattern = 0x00000078; // LOCALE_SMONTHDAY, for example "d MMMM" or "MMMM d".
        wchar_t day[96]{}, pattern[80]{}, date[128]{};
        if (!GetDateFormatEx(widgetLocale(), 0, &now, L"dddd", day, 96, nullptr) ||
            !GetLocaleInfoEx(widgetLocale(), monthDayPattern, pattern, 80) ||
            !GetDateFormatEx(widgetLocale(), 0, &now, pattern, date, 128, nullptr))
            return longDate(now);
        return std::wstring(day) + L", " + date;
    }
    // Large numerals use the display optical size when the theme uses another cut of Segoe UI Variable.
    std::wstring displayFamily() const
    {
        if (theme.font == L"Segoe UI Variable Text" || theme.font == L"Segoe UI Variable Small")
            return L"Segoe UI Variable Display";
        return theme.font;
    }
    void displayNumerals(const std::wstring &s, float x, float y, float ex, float ey, float size, unsigned color)
    {
        if (s.empty() || ex <= x || ey <= y)
            return;
        const auto family = displayFamily();
        IDWriteTextLayout *layout = nullptr;
        auto format = font(family, size, true);
        if (format && SUCCEEDED(dw->CreateTextLayout(s.c_str(), UINT32(s.size()), format, 8192, 256, &layout)))
        {
            DWRITE_TEXT_METRICS metrics{};
            if (SUCCEEDED(layout->GetMetrics(&metrics)) && metrics.widthIncludingTrailingWhitespace > ex - x)
                size = std::max(8.f, std::floor(size * (ex - x) / metrics.widthIncludingTrailingWhitespace));
            layout->Release();
        }
        format = font(family, size, true);
        if (!format)
            return;
        ink(color);
        r->DrawText(s.c_str(), UINT32(s.size()), format, D2D1::RectF(x, y, ex, ey), brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
    D2D1_ROUNDED_RECT backdrop()
    {
        const std::string &override = tile.w.finish;
        const auto &finish =
            (override == "tonal" || override == "glass" || override == "outline" || override == "soft")
                ? override
                : theme.finish;
        float border = std::min({pixelWeight((finish == "outline" || contrast) ? 2.f : 1.5f), w, h});
        float half = border / 2;
        float rad = std::max(0.f, std::min(float(theme.radius), std::min(w, h) / 2) - half);
        auto bounds = D2D1::RoundedRect(D2D1::RectF(snap(0, origin.x) + half, snap(0, origin.y) + half,
                                                     snap(w, origin.x) - half, snap(h, origin.y) - half), rad, rad);
        const float opacity=materialFaceOpacity(tile);
        if(opacity<100 && wantsBackdropBlur(tile)){
            // Blur is a blurred copy of the wallpaper behind the face, as with Windows' Mica. Windows'
            // own host-backdrop blur draws black on current Windows 11 builds, so it is not used.
            const auto outer=D2D1::RectF(bounds.rect.left-half,bounds.rect.top-half,bounds.rect.right+half,bounds.rect.bottom+half);
            const bool child=tile.hwnd && (GetWindowLongPtrW(tile.hwnd,GWL_STYLE)&WS_CHILD);
            const float radius=std::min(float(theme.radius),std::min(w,h)/2);
            paintWallpaperBackdrop(tile,[&](ID2D1Brush *wallpaper){
                // A child window has no per-pixel alpha: fill the whole window so antialiased corner
                // pixels blend with wallpaper rather than black. Others follow the face's outline.
                if(child){r->FillRectangle(outer,wallpaper);return;}
                const auto face=attachedFace(current,tile.w);
                if(face!=EdgeFace::floating){
                    EdgeShape shape(face,w,h,float(theme.radius),surfaceEdgeStyle(current,tile.w.surface)=="melt",1,
                                    tile.dockBacking,tile.cornerEnds,tile.returnPixels/pixelsPerDip);
                    if(tile.edgePaths.prepare(d2d,shape,border)){r->FillGeometry(tile.edgePaths.outer,wallpaper);return;}
                }
                if(tile.joins.any() && fillJoinedSilhouette(d2d,r,wallpaper,outer,radius,tile.joins,pixelsPerDip))return;
                r->FillRoundedRectangle(D2D1::RoundedRect(outer,radius,radius),wallpaper);
            });
        }
        if(opacity>=100)drawBackdrop(bounds,border,finish);
        else if(opacity>0){
            // Group the fill and border before fading. Their antialiased coverage
            // overlaps, especially on the two nested paths of an attached tile.
            if(!tile.contentLayer)r->CreateLayer(nullptr,&tile.contentLayer);
            if(tile.contentLayer){
                auto layer=D2D1::LayerParameters();
                layer.opacity=opacity/100.f;
                r->PushLayer(layer,tile.contentLayer);
                drawBackdrop(bounds,border,finish);
                r->PopLayer();
            }
        }
        auto inner=bounds.rect;
        inner.left+=half;inner.top+=half;inner.right-=half;inner.bottom-=half;
        const float innerRadius=std::max(0.f,rad-half);
        return D2D1::RoundedRect(inner,innerRadius,innerRadius);
    }
    void drawBackdrop(const D2D1_ROUNDED_RECT &bounds,float border,const std::string &finish)
    {
        unsigned color = base, edge = theme.border;
        if (!contrast)
        {
            if (finish == "tonal")
            {
                color = blend(color, accent, .16f);
                edge = blend(color, accent, .20f);
            }
            else if (finish == "outline")
            {
                color = theme.bg;
                edge = blend(edge, accent, .48f);
            }
            else if (finish == "glass")
            {
                color = blend(color, secondary, .06f);
                edge = blend(edge, theme.text, .18f);
            }
            else
                edge = blend(color, edge, .75f);
            if(!edgeWidget(tile.w) && !tile.layer.effect)color=blend(color,theme.text,std::min(1.f,tile.glow*.085f*highlightStrength()));
        }
        ID2D1Brush *fill = nullptr;
        if (!contrast && (finish == "glass" || (tile.w.type == "clock" && finish != "outline" && h > 48)))
        {
            unsigned top =
                blend(color, finish == "glass" ? theme.text : accent, finish == "glass" ? .105f : .08f);
            unsigned bottom = blend(color, theme.bg, .28f);
            if (!tile.material || tile.materialTop != top || tile.materialMid != color ||
                tile.materialBottom != bottom)
            {
                release(tile.material);
                D2D1_GRADIENT_STOP stopsData[] = {{0, rgb(top)}, {.54f, rgb(color)}, {1, rgb(bottom)}};
                ID2D1GradientStopCollection *stops = nullptr;
                if (SUCCEEDED(r->CreateGradientStopCollection(stopsData, 3, &stops)))
                    r->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(point(0, 0), point(w, h)),
                                                 stops, &tile.material);
                release(stops);
                tile.materialTop = top;
                tile.materialMid = color;
                tile.materialBottom = bottom;
            }
            fill = tile.material;
        }
        auto face = attachedFace(current, tile.w);
        if (face != EdgeFace::floating)
        {
            EdgeShape shape(face, w, h, float(theme.radius),
                            surfaceEdgeStyle(current,tile.w.surface)=="melt",1,tile.dockBacking,tile.cornerEnds,
                            tile.returnPixels/pixelsPerDip);
            if (tile.edgePaths.prepare(d2d, shape, border))
            {
                ink(edge);
                r->FillGeometry(tile.edgePaths.outer, brush);
                ink(color);
                r->FillGeometry(tile.edgePaths.inner, fill ? fill : brush);
                return;
            }
        }
        if (tile.joins.any())
        {
            // Joined to a neighbouring card: square shared corners, no stroke on the seam (widget_joins_draw.hpp).
            const float half = border / 2;
            const auto outer = D2D1::RectF(bounds.rect.left - half, bounds.rect.top - half,
                                           bounds.rect.right + half, bounds.rect.bottom + half);
            if (paintJoinedFace(d2d, r, brush, fill, outer, bounds.radiusX > 0 ? bounds.radiusX + half : 0.f, border, tile.joins, pixelsPerDip,
                                edge, color, blend(color, edge, .55f)))
                return;
        }
        ink(color);
        r->FillRoundedRectangle(bounds, fill ? fill : brush);
        ink(edge);
        r->DrawRoundedRectangle(bounds, brush, border);
    }
    void glyph(const std::string &requested, float x, float y, float size, unsigned color)
    {
        // A Combined widget draws the icon of the part chosen for it.
        const std::string &kind=requested=="combo" && !tile.w.parts.empty()?
            tile.w.parts[size_t(std::clamp(tile.w.iconPart,0,int(tile.w.parts.size())-1))]:requested;
        if (!contrast && tile.w.type!="tasks" && theme.iconColor<=0xffffff)
            color=theme.iconColor;
        const float pen = pixelWeight(std::max(1.5f, size * .1f));
        auto p = [&](float a, float b) { return point(x + a * size, y + b * size); };
        auto seg = [&](float a, float b, float c, float d) {
            stroke(p(a, b), p(c, d), color, pen);
        };
        auto circle = [&](float a, float b, float radius) {
            ring(x + a * size, y + b * size, radius * size, color, pen);
        };
        auto rect = [&](float a, float b, float c, float d) {
            ink(color);
            r->DrawRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(snap(x + a * size, origin.x, pen), snap(y + b * size, origin.y, pen),
                                             snap(x + c * size, origin.x, pen), snap(y + d * size, origin.y, pen)), 1, 1),
                brush, pen);
        };
        if(kind=="note"){rect(.14f,.1f,.86f,.87f);seg(.28f,.35f,.71f,.35f);seg(.28f,.55f,.6f,.55f);}
        else if(kind=="tray"){seg(.12f,.67f,.5f,.28f);seg(.5f,.28f,.88f,.67f);}
        else if(kind=="notifications")
        {
            seg(.17f,.73f,.27f,.58f);seg(.27f,.58f,.27f,.39f);seg(.27f,.39f,.35f,.24f);
            seg(.35f,.24f,.5f,.18f);seg(.5f,.18f,.65f,.24f);seg(.65f,.24f,.73f,.39f);
            seg(.73f,.39f,.73f,.58f);seg(.73f,.58f,.83f,.73f);seg(.17f,.73f,.83f,.73f);seg(.42f,.86f,.58f,.86f);
        }
        else if(kind=="brightness")
        {
            // The sun's rays lengthen with the display's brightness level (full length when unknown).
            const int level=brightness.value;
            const float ray=level<0?.45f:.39f+.08f*std::clamp(level,0,100)/100.f;
            circle(.5f,.5f,.21f);
            for(int i=0;i<8;i++){float a=i*.785398f,dx=std::cos(a),dy=std::sin(a);seg(.5f+dx*.33f,.5f+dy*.33f,.5f+dx*ray,.5f+dy*ray);}
        }
        else if(kind=="bluetooth")
        {
            seg(.3f,.3f,.7f,.68f);seg(.7f,.68f,.5f,.88f);seg(.5f,.88f,.5f,.12f);
            seg(.5f,.12f,.7f,.32f);seg(.7f,.32f,.3f,.7f);
        }
        else if(kind=="wifi" || kind=="microphone")
        {
            // Arcs drawn as short chords: Wi-Fi waves rise from a dot; the microphone has a cradle.
            auto arc=[&](float cx,float cy,float radius,float from,float to){
                const int steps=8;
                for(int i=0;i<steps;i++){
                    float a=from+(to-from)*i/steps,b=from+(to-from)*(i+1)/steps;
                    seg(cx+radius*std::cos(a),cy+radius*std::sin(a),cx+radius*std::cos(b),cy+radius*std::sin(b));
                }
            };
            if(kind=="wifi"){
                for(float radius:{.2f,.38f,.56f})arc(.5f,.84f,radius,3.93f,5.50f);
                dot(x+.5f*size,y+.82f*size,std::max(.8f,size*.06f),color);
            }else{
                rect(.37f,.08f,.63f,.56f);
                arc(.5f,.44f,.25f,0.f,3.1416f);
                seg(.5f,.69f,.5f,.88f);seg(.36f,.88f,.64f,.88f);
            }
        }
        else if(kind=="vpn")
        {
            // A shield; a check mark inside while connected.
            seg(.5f,.08f,.86f,.22f);seg(.86f,.22f,.82f,.56f);seg(.82f,.56f,.5f,.9f);
            seg(.5f,.9f,.18f,.56f);seg(.18f,.56f,.14f,.22f);seg(.14f,.22f,.5f,.08f);
            if(galleryMode || vpnWatch.status.state==VpnState::connected){seg(.34f,.5f,.46f,.62f);seg(.46f,.62f,.68f,.38f);}
        }
        else if(kind=="privacy")
        {
            // The device in use: a microphone while only the microphone records, else a camera body
            // and lens, filled like Windows' privacy indicator while recording; a small corner dot
            // on the camera when the microphone records too. The gallery sample is the microphone.
            const bool camera=!galleryMode && !privacyWatch.status.camera.empty();
            const bool mic=galleryMode || !privacyWatch.status.microphone.empty();
            const unsigned live=contrast?color:0xf7630c;
            if(mic && !camera){
                for(int i=0;i<8;i++){
                    float a=3.1416f*i/8,b=3.1416f*(i+1)/8;
                    seg(.5f+.25f*std::cos(a),.44f+.25f*std::sin(a),.5f+.25f*std::cos(b),.44f+.25f*std::sin(b));
                }
                rect(.37f,.08f,.63f,.56f);
                seg(.5f,.69f,.5f,.88f);seg(.36f,.88f,.64f,.88f);
                dot(x+.84f*size,y+.16f*size,std::max(1.2f,size*.1f),live);
            }else{
                rect(.06f,.3f,.68f,.76f);
                seg(.68f,.44f,.92f,.32f);seg(.92f,.32f,.92f,.74f);seg(.92f,.74f,.68f,.62f);
                if(camera)dot(x+.37f*size,y+.53f*size,std::max(1.5f,size*.13f),live);
                else circle(.37f,.53f,.1f);
                if(camera && mic)dot(x+.86f*size,y+.14f*size,std::max(1.2f,size*.1f),live);
            }
        }
        else if(kind=="lockKeys")
        {
            rect(.04f,.26f,.96f,.78f);
            for(int i=0;i<4;i++)seg(.2f+i*.2f,.42f,.2f+i*.2f+.04f,.42f);
            seg(.28f,.62f,.72f,.62f);
        }
        else if(kind=="storage")
        {
            rect(.08f,.2f,.92f,.8f);
            seg(.08f,.56f,.92f,.56f);
            dot(x+.76f*size,y+.68f*size,std::max(.8f,size*.05f),color);
        }
        else if(kind=="fans"){
            // The first fan shown sets the icon's turn; it stands upright while animation is off.
            const auto shown=fansFor(tile.w);
            fanShape(x,y,size,color,shown.empty()?0:fanPhaseFor(tile,shown[0]),shown.empty()?0:fanBlurFor(tile,shown[0]),pen);
        }
        else if(kind=="systemArea"){seg(.08f,.62f,.3f,.38f);seg(.3f,.38f,.52f,.62f);rect(.62f,.3f,.94f,.7f);}
        else if(kind=="startMenu"){rect(.08f,.1f,.44f,.44f);rect(.56f,.1f,.92f,.44f);rect(.08f,.56f,.44f,.90f);rect(.56f,.56f,.92f,.90f);}
        else if (kind == "clock" || kind=="uptime")
        {
            circle(.5f, .5f, .42f);
            seg(.5f, .20f, .5f, .52f);
            seg(.5f, .52f, .72f, .62f);
        }
        else if (kind == "date")
        {
            rect(.1f, .20f, .90f, .9f);
            seg(.1f, .42f, .9f, .42f);
            seg(.3f, .1f, .3f, .32f);
            seg(.7f, .1f, .7f, .32f);
        }
        else if (kind == "memory")
        {
            rect(.06f, .24f, .94f, .7f);
            for (int i = 1; i <= 4; i++)
                seg(i * .19f, .72f, i * .19f, .88f);
        }
        else if (kind == "battery" || kind == "batteryRate")
        {
            rect(.04f, .27f, .84f, .74f);
            seg(.97f, .4f, .97f, .6f);
            seg(.19f, .5f, .58f, .5f);
        }
        else if (kind == "volume")
        {
            seg(.08f, .45f, .28f, .45f);
            seg(.28f, .45f, .53f, .25f);
            seg(.53f, .25f, .53f, .75f);
            seg(.53f, .75f, .28f, .57f);
            seg(.28f, .57f, .08f, .57f);
            // Like the Windows speaker icons: a cross when muted, else one to three waves by level
            // (none at zero, one when the device cannot be read).
            int level = -1;
            bool mute = false;
            if (galleryMode) level = sampleVolume.level, mute = sampleVolume.mute;
            else volume.level(level, mute);
            if (mute)
            {
                seg(.68f, .38f, .92f, .62f);
                seg(.68f, .62f, .92f, .38f);
            }
            else
            {
                const int waves = level < 0 ? 1 : level == 0 ? 0 : level < 34 ? 1 : level < 67 ? 2 : 3;
                for (int k = 0; k < waves; k++)
                {
                    const float radius = .2f + .12f * k;
                    constexpr int steps = 6;
                    for (int i = 0; i < steps; i++)
                    {
                        const float a = -.75f + 1.5f * i / steps, b = -.75f + 1.5f * (i + 1) / steps;
                        seg(.5f + radius * std::cos(a), .5f + radius * std::sin(a), .5f + radius * std::cos(b), .5f + radius * std::sin(b));
                    }
                }
            }
        }
        else if (kind == "lyrics" || kind == "nowPlaying" || kind == "visualizer")
        {
            seg(.31f, .73f, .31f, .27f);
            seg(.31f, .27f, .78f, .16f);
            seg(.78f, .16f, .78f, .64f);
            dot(x + size * .21f, y + size * .76f, size * .13f, color);
            dot(x + size * .68f, y + size * .67f, size * .13f, color);
        }
        else if (kind == "network")
        {
            seg(.29f, .10f, .29f, .77f);
            seg(.29f, .77f, .10f, .56f);
            seg(.29f, .77f, .47f, .56f);
            seg(.73f, .89f, .73f, .22f);
            seg(.73f, .22f, .55f, .43f);
            seg(.73f, .22f, .91f, .43f);
        }
        else if (kind == "activeWindow")
        {
            rect(.05f, .13f, .95f, .86f);
            seg(.07f, .34f, .93f, .34f);
        }
        else if (kind == "launcher")
        {
            for (int row = 0; row < 2; row++)
                for (int col = 0; col < 2; col++)
                    block(x + (.08f + .46f * col) * size, y + (.08f + .46f * row) * size,
                          x + (.44f + .46f * col) * size, y + (.44f + .46f * row) * size, 1, color);
        }
        else if (kind == "disk")
        {
            rect(.08f, .19f, .92f, .81f);
            seg(.19f, .56f, .82f, .56f);
            dot(x + .23f * size, y + .70f * size, .045f * size, color);
        }
        else if (kind == "gpu")
        {
            rect(.08f, .18f, .85f, .78f);
            circle(.47f, .47f, .18f);
            seg(.85f, .36f, .99f, .36f);
            seg(.19f, .78f, .19f, .93f);
        }
        else if (kind == "cpu" || kind == "cores" || kind == "system")
        {
            rect(.22f, .21f, .78f, .78f);
            for (float c : {.36f, .64f})
            {
                seg(c, .04f, c, .2f);
                seg(c, .8f, c, .96f);
                seg(.04f, c, .22f, c);
                seg(.79f, c, .96f, c);
            }
        }
        else
        {
            rect(.12f, .12f, .88f, .88f);
        }
    }
    void appIcon(float x,float y,float size)
    {
        const Widget &widget=tile.w;
        tile.pendingAppIconSize=0;
        ID2D1Bitmap *bitmap=nullptr;
        if(!contrast && widget.appIconMode=="app"){
            auto source=widgetIconSource(widget);
            bool hasExe=source.path.size()>4 && source.path[1]==L':' &&
                        !_wcsicmp(source.path.c_str()+source.path.size()-4,L".exe");
            if(source.handle || hasExe){
                int px=std::max(1,int(std::lround(size*pixelsPerDip)));
                UINT dpi=UINT(std::lround(96*pixelsPerDip));
                auto pixels=taskIcons.get(source,px,dpi);
                bitmap=tile.appImages.get(r,pixels);
                if(!pixels){tile.pendingAppIconSize=px;tile.pendingAppIconDpi=dpi;}
            }
        }
        if(bitmap)
            r->DrawBitmap(bitmap,D2D1::RectF(x,y,x+size,y+size),1.f,D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        else glyph(widget.type,x,y,size,contrast?theme.text:accent);
    }
    float appLabelStart(float left,float top,float bottom)
    {
        const Widget &widget=tile.w;
        tile.pendingAppIconSize=0;
        if(widget.appIconMode=="hidden")return left;
        float size=std::min({float(widget.appIconSize),bottom-top-4.f,w-left-pad-19.f});
        if(size<8)return left;
        appIcon(snap(left,origin.x),snap((top+bottom-size)/2,origin.y),size);
        return left+size+7;
    }
    void meltRow(const Content &c)
    {
        const auto &widget=tile.w;
        const auto &type=widget.type;
        const MeltRow row(widget,w,h);
        auto px=[&](float value){return LONG(std::lround(value*pixelsPerDip));};
        RECT body{px(origin.x),px(origin.y),px(origin.x+w),px(origin.y+h)};
        float left=(body.left+px(row.inset))/pixelsPerDip-origin.x,right=(body.right-px(row.inset))/pixelsPerDip-origin.x;
        if(row.icon>0){
            auto icon=row.iconBox(itemFace(current,widget),body,taskOuterRadius,pixelsPerDip);
            float x=icon.left/pixelsPerDip-origin.x,y=icon.top/pixelsPerDip-origin.y,size=widthOf(icon)/pixelsPerDip;
            if(size>0 && appWidget(widget))appIcon(x,y,size);
            else if(size>0){
                unsigned color=(type=="memory" || type=="network" || type=="volume")?secondary:accent;
                glyph(type,x,y,size,color);
            }
            if(row.iconOnly)return;
            if(size>0)left=(icon.right+px(6))/pixelsPerDip-origin.x;
        }
        if(type=="lyrics" && compactLyric(c,left,right))return;
        std::wstring value=compactValue(widget,c);
        if(widget.fitHeight){
            auto layout=barTextLayout(widget,theme,value,right-left,h,true);
            if(layout){ink(theme.text);r->DrawTextLayout(point(left,0),layout,brush,D2D1_DRAW_TEXT_OPTIONS_CLIP);layout->Release();}
        }else{
            if(type=="system" && w>165)value+=L"   "+bytes(sensors.mem);
            float size=std::min(fitTextSize(widget),h*(type=="clock"?.47f:.53f));
            if(type=="clock" || (type=="date" && widget.dateFormat=="long") || (type=="network" && widget.networkValue=="both"))
                fitted(value,left,0,right,h,size,theme.text,fitTextBold(widget));
            else text(value,left,0,right,h,size,theme.text,fitTextBold(widget));
        }
    }
    // Overflow arrow, then the running apps' notification icons, centered in the widget.
    // Returns false when there is nothing to show so the text fallback draws instead.
    bool trayRow(float width=-1)
    {
        tile.trayCells.clear();
        tile.trayShown.clear();
        if(galleryMode || trayIcons.icons.empty())return false;
        if(width<0)width=w;
        const bool arrow=trayArrowVisible();
        const TrayRow row(width,h,int(trayIcons.icons.size()),arrow);
        const int want=std::clamp(int(std::lround(row.icon*pixelsPerDip)),8,128);
        if(want>trayIconPixels){trayIconPixels=want;PostMessageW(control,TrayIconsRefresh,0,0);}
        auto px=[&](float d){return LONG(std::lround(d*pixelsPerDip));};
        const float cellHeight=std::max(1.f,std::min(row.cell,h-4));
        const float top=std::round((h-cellHeight)/2);
        const int hovered=tile.trayCellAt(tile.playbackPointer);
        const bool dragging=tile.trayIconDrag && tile.trayPressCell>0;
        // Cell 0 is the arrow; with no hidden icons it takes no room and cannot be hit.
        if(!arrow)tile.trayCells.push_back(RECT{});
        for(int i=arrow?0:1;i<=row.shown;++i){
            const float x=row.x(i);
            RECT box{px(origin.x+x),px(origin.y+top),px(origin.x+x+row.cell),px(origin.y+top+cellHeight)};
            tile.trayCells.push_back(box);
            const float bx=box.left/pixelsPerDip-origin.x,by=box.top/pixelsPerDip-origin.y;
            const float ex=box.right/pixelsPerDip-origin.x,ey=box.bottom/pixelsPerDip-origin.y;
            const bool target=dragging && hovered==i && i!=tile.trayPressCell;
            if(hovered==i && (!dragging || i==0))block(bx+1,by,ex-1,ey,6,contrast?accent:blend(base,theme.text,std::min(1.f,.14f*highlightStrength())));
            const float size=i==0?std::round(row.icon*.7f):row.icon;
            const float ix=snap((bx+ex-size)/2,origin.x),iy=snap((by+ey-size)/2,origin.y);
            if(i==0){glyph("tray",ix,iy,size,contrast && hovered==0?base:theme.text);continue;}
            const auto &icon=trayIcons.icons[size_t(i-1)];
            tile.trayShown.push_back(icon);
            // The dragged icon stays faint in place; an accent bar marks where it will land.
            const float opacity=dragging && i==tile.trayPressCell?.3f:1.f;
            if(auto bitmap=tile.appImages.get(r,icon.pixels))
                r->DrawBitmap(bitmap,D2D1::RectF(ix,iy,ix+size,iy+size),opacity,D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            if(target){
                const float bar=std::max(2.f,std::round(2*pixelsPerDip)/pixelsPerDip);
                block(bx-bar/2,by+3,bx+bar/2,ey-3,bar/2,contrast?theme.text:accent);
            }
        }
        return true;
    }
    // Tray icons, then a Wi-Fi / volume / battery cluster, then the time above the date.
    void systemAreaRow()
    {
        auto parts=systemAreaParts(tile.w,theme,h);
        // When the bar gives less room than measured, the tray yields first, then the clock.
        float spare=w-parts.total();
        if(spare<0){float cut=std::min(parts.tray,-spare);parts.tray-=cut;spare+=cut;}
        if(spare<0)parts.clock=std::max(0.f,parts.clock+spare);
        if(spare>0)parts.cluster+=spare; // Extra room pads the cluster so the clock stays at the end.
        tile.areaCluster={};tile.areaClock={};
        if(parts.tray>0)trayRow(parts.tray);
        else{tile.trayCells.clear();tile.trayShown.clear();}
        auto px=[&](float d){return LONG(std::lround(d*pixelsPerDip));};
        const float left=parts.tray,clockLeft=w-parts.clock;
        const int section=tile.areaSectionAt(tile.playbackPointer);
        const unsigned hoverFill=contrast?accent:blend(base,theme.text,std::min(1.f,.14f*highlightStrength()));
        const float inset=std::max(2.f,std::round(h*.12f));
        // Status cluster.
        tile.areaCluster={px(origin.x+left),px(origin.y),px(origin.x+clockLeft),px(origin.y+h)};
        if(section==1)block(left+1,inset,clockLeft-1,h-inset,6,hoverFill);
        const float s=parts.icon,y=std::round((h-s)/2);
        float x=left+(clockLeft-left-(3*s+2*parts.gap))/2;
        const auto &wifi=galleryMode?WifiStatus{true,true,L"",80}:connectivity.wifi;
        glyph("wifi",snap(x,origin.x),y,s,wifi.connected?theme.text:theme.muted);
        x+=s+parts.gap;
        glyph("volume",snap(x,origin.x),y,s,theme.text);
        if(!galleryMode && volume.get()==L"Muted")stroke(point(x+s*.1f,y+s*.9f),point(x+s*.9f,y+s*.1f),theme.text,pixelWeight(std::max(1.5f,s*.1f)));
        x+=s+parts.gap;
        SYSTEM_POWER_STATUS power{};
        const bool battery=GetSystemPowerStatus(&power) && power.BatteryLifePercent<=100 && !(power.BatteryFlag&128);
        if(battery || galleryMode){
            const float percent=galleryMode?.84f:power.BatteryLifePercent/100.f;
            glyph("battery",snap(x,origin.x),y,s,theme.text);
            // Fill the battery body to its charge, in the accent while charging.
            const float fillRight=x+s*(.1f+.68f*std::clamp(percent,0.f,1.f));
            block(x+s*.1f,y+s*.33f,std::max(x+s*.1f+1,fillRight),y+s*.68f,1,power.BatteryFlag!=255 && (power.BatteryFlag&8)?accent:theme.text);
        }else glyph("brightness",snap(x,origin.x),y,s,theme.muted);
        // Clock.
        if(parts.clock>4){
            tile.areaClock={px(origin.x+clockLeft),px(origin.y),px(origin.x+w),px(origin.y+h)};
            if(section==2)block(clockLeft+1,inset,w-1,h-inset,6,hoverFill);
            if(parts.twoLines){
                const float lineH=std::min(h/2,17.f),top=(h-2*lineH)/2;
                textLine(tile,parts.time,clockLeft+4,top,w-6,top+lineH,12.5f,theme.text,false,DWRITE_TEXT_ALIGNMENT_CENTER);
                textLine(tile,parts.date,clockLeft+4,top+lineH,w-6,top+2*lineH,12.f,theme.text,false,DWRITE_TEXT_ALIGNMENT_CENTER);
            }else textLine(tile,parts.time,clockLeft+4,0,w-6,h,12.5f,theme.text,false,DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }
    void appCard(const Content &c)
    {
        float top=h<66?21.f:pad+21.f,bottom=h<66?h-3:h-pad;
        text(c.label,pad,std::max(1.f,top-23),w-pad,top,12,theme.muted,true);
        if(top>=bottom)return;
        float left=appLabelStart(pad,top,bottom);
        bool subtitle=h>=84 && !c.sub.empty();
        float center=(top+bottom)/2;
        float size=std::clamp(w*.07f,14.f,23.f);
        text(subtitle?c.main:compactValue(tile.w,c),left,subtitle?std::max(top,center-25):top,w-pad,
             subtitle?center+4:bottom,size,theme.text,true);
        if(subtitle)text(c.sub,left,center+4,w-pad,bottom,13,theme.muted);
    }
    void header(const Content &c, unsigned color)
    {
        if (!cardCaptionShown(tile.w))
            return;
        if (w >= 126)
        {
            glyph(tile.w.type, pad, pad + 2, 13, color);
            text(c.label, pad + 21, pad - 3, w - pad, pad + 20, 12, theme.muted, true);
        }
        else
            text(c.label, pad, pad - 3, w - pad, pad + 20, 12, theme.muted, true);
    }
    // Compact bars use the same leading and trailing inset, measured in DIPs.
    float compactLabelStart(const std::string &kind, unsigned color, float minWidth = 60, float iconSize = 14)
    {
        if (w < minWidth || !barReadoutIcon(tile.w))
            return pad;
        const float gap = std::round(iconSize * .5f);
        glyph(kind, pad, (h - iconSize) / 2, iconSize, color);
        return pad + iconSize + gap;
    }
    // The Fans card: one spinning fan per fan shown, up to three in a row (more wrap), each with its
    // label and RPM beside it when the cell is wide or beneath it when narrow.
    void fansCard(const Content &c)
    {
        const auto shown = fansFor(tile.w);
        const bool caption = h >= 104 && cardCaptionShown(tile.w);
        if (caption)
            text(c.label, pad, pad - 3, w - pad, pad + 20, 12, theme.muted, true);
        const float top = caption ? pad + 22 : pad, bottom = h - pad, left = pad, right = w - pad;
        if (bottom <= top || right <= left)
            return;
        if (shown.empty())
        {
            const float mainEnd = std::min(bottom, top + std::clamp((bottom - top) * .4f, 18.f, 30.f));
            fanShape(left, top + 2, std::min(22.f, mainEnd - top - 2), theme.muted, 0, 0, pixelWeight(1.5f));
            text(c.main, left + 30, top, right, mainEnd, 15, theme.text, true);
            IDWriteTextLayout *layout = nullptr;
            if (!c.sub.empty() && bottom - mainEnd > 12 &&
                SUCCEEDED(dw->CreateTextLayout(c.sub.c_str(), UINT32(c.sub.size()), font(theme.font, 12, false), right - left,
                                               bottom - mainEnd, &layout)))
            {
                layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
                ink(theme.muted);
                r->DrawTextLayout(point(left, mainEnd + 2), layout, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                layout->Release();
            }
            return;
        }
        const auto separator = fans::thousandsSeparator();
        const int count = int(shown.size()), columns = std::min(count, 3), rows = (count + columns - 1) / columns;
        const float cellW = (right - left) / columns, cellH = (bottom - top) / rows;
        const bool label = tile.w.fanShowLabels, value = tile.w.fanShowRpm;
        const int lines = int(label) + int(value);
        for (int i = 0; i < count; i++)
        {
            const auto &f = shown[size_t(i)];
            const float x = left + cellW * float(i % columns), y = top + cellH * float(i / columns);
            const float gap = std::min(8.f, cellW * .06f);
            const float valueSize = std::clamp(cellH * .26f, 12.f, 22.f), labelSize = std::clamp(cellH * .16f, 11.f, 13.f);
            const float textHeight = (label ? labelSize * 1.35f : 0) + (value ? valueSize * 1.3f : 0);
            // Beside: the icon fills the cell's height while the number fits to its right; a
            // narrow cell drops the " RPM" unit into the label line before stacking the text.
            auto reading = fans::valueText(f, true, separator);
            const auto bare = fans::valueText(f, false, separator);
            float size = std::min({cellH - 4, 64.f, cellW * .42f});
            const float room = cellW - size - gap - 2;
            const bool beside = lines && size >= 24 && (!value || measureLine(theme.font, bare, valueSize, true) <= room);
            std::wstring caption = f.label;
            if (beside && value && reading != bare && measureLine(theme.font, reading, valueSize, true) > room)
            {
                reading = bare;
                caption = label ? f.label + L" · RPM" : L"RPM";
            }
            const bool captionLine = label || caption != f.label;
            if (!beside && lines)
                size = std::min({cellH - textHeight - 6, 72.f, cellW - 4});
            if (!lines)
                size = std::min({cellH - 4, 72.f, cellW - 4});
            size = std::max(0.f, size);
            const float pen = pixelWeight(std::max(1.2f, size * .055f));
            const double phase = fanPhaseFor(tile, f), blur = fanBlurFor(tile, f);
            const unsigned color = f.role == "gpu" ? secondary : accent;
            if (beside)
            {
                const float iconY = y + (cellH - size) / 2;
                fanShape(snap(x, origin.x), snap(iconY, origin.y), size, color, phase, blur, pen);
                const float tx = x + size + gap, mid = y + cellH / 2;
                const float besideHeight = (captionLine ? labelSize * 1.35f : 0) + (value ? valueSize * 1.3f : 0);
                float ty = mid - besideHeight / 2;
                if (captionLine)
                {
                    text(caption, tx, ty, x + cellW - 2, ty + labelSize * 1.35f, labelSize, theme.muted, true);
                    ty += labelSize * 1.35f;
                }
                if (value)
                    text(reading, tx, ty, x + cellW - 2, ty + valueSize * 1.3f, valueSize, theme.text, true);
            }
            else
            {
                const float stack = size + (lines ? 4 + textHeight : 0);
                float ty = y + (cellH - stack) / 2;
                if (size >= 4)
                    fanShape(snap(x + (cellW - size) / 2, origin.x), snap(ty, origin.y), size, color, phase, blur, pen);
                ty += size + 4;
                if (label)
                {
                    textLine(tile, f.label, x, ty, x + cellW, ty + labelSize * 1.35f, labelSize, theme.muted, true, DWRITE_TEXT_ALIGNMENT_CENTER);
                    ty += labelSize * 1.35f;
                }
                if (value)
                    fitted(reading, x + 2, ty, x + cellW - 2, ty + valueSize * 1.3f, valueSize, theme.text, true, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
        }
    }
    // Hover text: every fan shown with its RPM and, when known, its duty cycle.
    std::wstring fanTip(const Content &c)
    {
        const auto shown = fansFor(tile.w);
        if (shown.empty())
            return c.label + L": " + c.main + (c.sub.empty() ? L"" : L"\n" + c.sub);
        const auto separator = fans::thousandsSeparator();
        std::wstring tip = c.label;
        for (const auto &f : shown)
        {
            tip += L"\n" + f.label + L": " + fans::valueText(f, true, separator);
            if (std::isfinite(f.rpm) && std::isfinite(f.percent))
                tip += L" (" + std::to_wstring(int(std::lround(f.percent))) + L"%)";
        }
        return tip;
    }
    void meter(float x, float y, float ex, float thick, double value, unsigned color)
    {
        if (!std::isfinite(value) || ex <= x)
            return;
        block(x, y, ex, y + thick, thick / 2, track);
        block(x, y, x + float(std::clamp(value, 0., 1.)) * (ex - x), y + thick, thick / 2, color);
    }
    void dial(const SYSTEMTIME &time, float x, float y, float rad, bool full)
    {
        if (rad < 4)
            return;
        dot(x, y, rad, contrast ? theme.bg : blend(base, accent, full ? .13f : .06f));
        if (full)
        {
            for (int k = 0; k < 60; k++)
            {
                bool major = k % 5 == 0;
                if (!major && rad < 40)
                    continue;
                stroke(radial(x, y, rad * (major ? .81f : .88f), k / 60.f), radial(x, y, rad * .93f, k / 60.f),
                       major ? theme.muted : track, major ? 1.7f : 1);
            }
            stroke(radial(x, y, rad * .09f, (time.wHour % 12 + time.wMinute / 60.f) / 12 + .5f),
                   radial(x, y, rad * .46f, (time.wHour % 12 + time.wMinute / 60.f) / 12), theme.text,
                   std::max(2.4f, rad * .075f));
            stroke(point(x, y), radial(x, y, rad * .68f, time.wMinute / 60.f), accent,
                   std::max(1.8f, rad * .048f));
            if (tile.w.clockSeconds)
                stroke(radial(x, y, rad * .14f, time.wSecond / 60.f + .5f), radial(x, y, rad * .78f, time.wSecond / 60.f),
                       theme.muted, std::max(1.f, rad * .022f));
            dot(x, y, std::max(2.3f, rad * .065f), accent);
            dot(x, y, 1.15f, base);
        }
        else
        {
            for (int i = 0; i < 60; i++)
            {
                bool active = i < time.wMinute;
                float inset = i % 5 == 0 ? .75f : .83f;
                stroke(radial(x, y, rad * inset, i / 60.f), radial(x, y, rad * .95f, i / 60.f),
                       active ? accent : track, rad > 33 ? 1.65f : 1.1f);
            }
            auto mark = radial(x, y, rad * .86f, time.wMinute / 60.f);
            dot(mark.x, mark.y, std::max(2.f, rad * .067f), theme.text);
            if (time.wHour >= 6 && time.wHour < 18)
            {
                ring(x, y, rad * .145f, accent, 1.6f);
                for (int i = 0; i < 8; i++)
                    stroke(radial(x, y, rad * .22f, i / 8.f), radial(x, y, rad * .275f, i / 8.f), accent, 1.3f);
            }
            else
            {
                dot(x, y, rad * .22f, accent);
                dot(x + rad * .11f, y - rad * .095f, rad * .19f, blend(base, accent, .06f));
            }
        }
    }
    void clock(const Content &c)
    {
        auto now = widgetTime();
        if (h <= 46)
        {
            float left = compactLabelStart("clock", accent, 80);
            fitted(c.main, left, 0, w - pad, h, std::min(16.f, h * .47f), theme.text,
                   true);
            return;
        }
        const bool analog = tile.w.style == "analog", minimal = tile.w.style == "minimal";
        const bool showDate=edgeWidget(tile.w) || tile.w.clockShowDate;
        float right = w - pad;
        if (analog)
        {
            if (w < h * 1.28f || w < 200)
            {
                dial(now, w / 2, h / 2, std::max(5.f, std::min(w, h) / 2 - 8), true);
                return;
            }
            float rad = std::min((h - 2 * pad) / 2, w * .215f);
            dial(now, pad + rad, h / 2, rad, true);
            float left = pad * 1.8f + 2 * rad;
            fitted(c.main, left, showDate?h*.18f:pad, right, showDate?h*.57f:h-pad,
                   std::min(32.f, h * .30f), theme.text, true);
            if(showDate)fitted(longDate(now), left, h * .57f, right, h * .80f, 13.f, theme.muted, false);
            return;
        }
        bool wide = w >= 260 && h >= 94 && !minimal;
        float radius = wide ? std::min({(h - 2 * pad) / 2, w * .125f, 49.f}) : 0;
        if (wide)
        {
            dial(now, w - pad - radius, h * .50f, radius, false);
            right = w - pad * 1.7f - 2 * radius;
        }
        bool roomy = h >= 100;
        if (roomy && !minimal && showDate)
        {
            // Time first, then one calm date line. The weekday joins the date instead of a separate header.
            const float high = h * .66f;
            displayNumerals(c.main, pad - 1, pad * .55f, right, high, std::min(72.f, (high - pad * .55f) * .98f), theme.text);
            fitted(weekdayDate(now), pad, high, right, h - pad * .75f, std::min(15.f, h * .15f), accent, false);
            return;
        }
        float high = showDate?h * .68f:h-pad;
        float top = !showDate?pad:4;
        displayNumerals(c.main, pad - 1, top, right, high, std::min(69.f, (high - top) * .93f), theme.text);
        if(showDate)fitted(longDate(now), pad, high - 1, right, h - pad * .52f, std::min(15.f, h * .16f),
                           minimal ? theme.muted : accent, false);
    }
    void graph(const std::vector<double> &values, float x, float y, float ex, float ey, unsigned color)
    {
        if (values.size() < 2 || ey <= y || ex <= x)
            return;
        auto p = [&](size_t i) {
            return point(x + (ex - x) * float(i) / float(values.size() - 1),
                         ey - (ey - y) * float(std::clamp(values[i], 0., 100.)) / 100.f);
        };
        for (size_t i = 1; i < values.size(); i++)
            if (std::isfinite(values[i - 1]) && std::isfinite(values[i]))
                stroke(p(i - 1), p(i), color, 1.75f);
    }
    void coreGrid(const Content &c)
    {
        // "Show label" off drops the whole caption row (name and total) and the cells take its height.
        const bool caption=cardCaptionShown(tile.w);
        if(caption){
            text(c.label, pad, pad - 3, w - pad - 60, pad + 17, 12, theme.muted, true);
            // The total ends at the cells' trailing edge, inside the same inset as the caption's start.
            fitted(c.main, w - pad - 56, pad - 4, w - pad, pad + 18, 15, accent, true, DWRITE_TEXT_ALIGNMENT_TRAILING);
        }
        auto &values = tile.w.logical ? sensors.threads : sensors.cores;
        if (values.empty())
        {
            text(L"Waiting for sample", pad, caption ? pad + 18 : pad, w - pad, h - pad, 13, theme.muted);
            return;
        }
        int n = int(values.size());
        const auto grid=coreGridMetrics({w,h,pad,false},n,caption);
        if(!grid.columns)return;
        const int cols=grid.columns;
        const float top=caption?pad+CoreGridCaption:pad,cw=grid.width,ch=grid.height,gap=grid.gap;
        for (int i = 0; i < n; i++)
        {
            float x = pad + i % cols * cw, y = top + i / cols * ch;
            bool valid = std::isfinite(values[i]);
            float level = valid ? float(std::clamp(values[i] / 100., 0., 1.)) : 0;
            unsigned bg = contrast ? (level > .5 ? theme.text : theme.bg)
                                   : blend(track, secondary, valid ? .10f + level * .88f : 0);
            block(x, y, x + cw - gap, y + ch - gap, std::min(6.f, (ch - gap) * .24f), bg);
            if (tile.w.coreLabels!="none" && grid.labelsFit(tile.w.coreLabels))
            {
                unsigned luma = (((bg >> 16) & 255) * 30 + ((bg >> 8) & 255) * 59 + (bg & 255) * 11) / 100;
                auto label=valid?(tile.w.coreLabels=="usage"?number(values[i])+L"%":std::to_wstring(i+1)):L"\u2014";
                unsigned ink=contrast ? (level>.5?theme.bg:theme.text) : luma > 126 ? 0x15161a : theme.text;
                float fontSize=ch>24?11.f:9.f;
                float inset=std::min(6.f,cw/10);
                if(tile.w.coreLabels=="usage")fontSize=std::min(fontSize,(cw-gap-inset)/2.8f);
                text(label,x+inset,y,x+cw-gap,y+ch-gap,fontSize,ink,true);
            }
        }
    }
    void spectrum()
    {
        float top = h <= 46 ? 5 : pad + 29, bottom = h - (h <= 46 ? 5 : pad);
        if (h > 46)
            header({tile.w.style == "waveform" ? L"Waveform" : L"Spectrum", {}, {}}, accent);
        if (top >= bottom)
            return;
        float x = h < 47 ? 7 : pad, inner = w - 2 * x;
        if (tile.w.style == "waveform")
        {
            for (int i = 1; i < 128; i++)
            {
                auto p = [&](int n) {
                    return point(x + n * inner / 127,
                                 (top + bottom) / 2 + (wave[n] / 255.f - .5f) * (bottom - top));
                };
                stroke(p(i - 1), p(i), blend(accent, secondary, i / 127.f), 1.8f);
            }
        }
        else
        {
            const int count=tile.w.visualizerBands, bins=int(bands.size())/count;
            float step = inner / count;
            for (int i = 0; i < count; i++)
            {
                auto first=bands.begin()+i*bins;
                auto peak=*std::max_element(first,first+bins);
                float height = std::max(2.f, (bottom - top) * peak / 255.f);
                block(x + i * step, bottom - height, x + (i + 1) * step - std::min(2.f, step * .23f), bottom, 3,
                      blend(accent, secondary, float(i)/(count-1)));
            }
        }
    }
    void system(const Content &c)
    {
        header(c, secondary);
        const float first = pad + ReadoutRows::header;
        if (h < 91 || w < 158 || !ReadoutRows::systemFits(h,pad,0))
        {
            fitted(c.main, pad, first, w - pad, h - pad, 18, theme.text, true);
            return;
        }
        float inner = w - 2 * pad, gap = 8, cell = (inner - gap) / 2;
        float bottom = first + ReadoutRows::systemBlock,
              amount = std::clamp((bottom - first) * .40f, 11.f, 23.f);
        for (int i = 0; i < 2; i++)
        {
            float x = pad + i * (cell + gap);
            unsigned color = i ? accent : secondary;
            block(x, first, x + cell, bottom, 9, contrast ? base : blend(base, color, .075f));
            text(i ? L"Memory" : L"CPU", x + 8, first + 2, x + cell - 5, first + 19, 11, theme.muted);
            std::wstring value = i ? bytes(sensors.mem) : number(sensors.cpu) + L"%";
            fitted(value, x + 8, first + 16, x + cell - 6, bottom - 2, amount, theme.text, true);
        }
        for(int i=0;i<int(sensors.gpu.size())+2 && ReadoutRows::systemFits(h,pad,i+1);++i){
            float y=ReadoutRows::systemTop(pad,i),end=y+ReadoutRows::lineHeight;
            if(i<int(sensors.gpu.size())){
                const auto &g=sensors.gpu[i];
                fitted(g.name,pad,y,w-56,end,12,theme.muted,false);
                text(number(g.load)+L"%",w-51,y,w-pad+4,end,12,theme.text,true);
            }else if(i==int(sensors.gpu.size()))
                text(L"Disk  "+bytes(sensors.disk,true),pad,y,w-pad,end,12,theme.muted);
            else text(L"\u2193 "+bytes(sensors.down,true)+L"    \u2191 "+bytes(sensors.up,true),pad,y,w-pad,end,12,theme.muted);
        }
        if(tile.w.systemCores!="off"){
            const auto &values=systemCoreValues(tile.w);
            const SystemCoreStrip grid(w,pad,int(sensors.gpu.size()),int(values.size()));
            if(grid.fits(h,pad)){
                const auto label=std::to_wstring(values.size())+(tile.w.systemCores=="logical"?L" logical processors":L" physical cores");
                text(label,pad,grid.heading,w-pad,grid.top,11,theme.muted,true);
                for(int i=0;i<int(values.size());++i){
                    float load=std::isfinite(values[i])?float(std::clamp(values[i]/100.,0.,1.)):0;
                    float x=pad+(i%grid.columns)*(grid.cell+grid.gap),y=grid.top+(i/grid.columns)*(grid.cell+grid.gap);
                    unsigned fill=contrast?(load>.5f?theme.text:track):blend(track,secondary,.1f+load*.88f);
                    block(x,y,x+grid.cell,y+grid.cell,3,fill);
                }
            }
        }
    }
    void gpu(const Content &c)
    {
        header(c, accent);
        const bool memory=tile.w.gpuShowMemory;
        if(!ReadoutRows::gpuFits(h,pad,0,memory)){
            // Retain a useful single-value face for imported or freely sized, shallow cards.
            fitted(c.main,pad,pad+ReadoutRows::header,w-pad,h-pad,13,theme.text,true);
            return;
        }
        for(int i=0;i<int(sensors.gpu.size()) && ReadoutRows::gpuFits(h,pad,i,memory);++i){
            const auto &g=sensors.gpu[i];
            float y=ReadoutRows::gpuTop(pad,i,memory),nameEnd=y+ReadoutRows::nameHeight;
            fitted(g.name,pad,y,w-55,nameEnd,13,theme.text,true);
            text(number(g.load)+L"%",w-50,y,w-pad+4,nameEnd,12,accent,true);
            if(memory)
                text(bytes(g.used)+L" / "+bytes(g.total),pad,nameEnd,w-pad,nameEnd+ReadoutRows::memoryHeight,11,theme.muted);
        }
    }
    void playbackRow(float left,float top)
    {
        tile.playbackRadius=8*pixelsPerDip;
        for(int i=0;i<3;++i){
            const float buttonLeft=left+i*34;
            auto px=[&](float d){return LONG(std::lround(d*pixelsPerDip));};
            auto &box=tile.playbackButtons[i];
            box={px(origin.x+buttonLeft),px(origin.y+top),px(origin.x+buttonLeft+30),px(origin.y+top+28)};
            const float x=box.left/pixelsPerDip-origin.x, y=box.top/pixelsPerDip-origin.y;
            const float endX=box.right/pixelsPerDip-origin.x, endY=box.bottom/pixelsPerDip-origin.y;
            const float cx=(x+endX)/2,cy=(y+endY)/2;
            bool hover=tile.playbackButtonAt(tile.playbackPointer)==i;
            if(hover || i==1)block(x,y,endX,endY,8,contrast?(hover?accent:base):blend(base,theme.text,hover?.21f:.08f));
            unsigned color=contrast && hover?base:theme.text;
            if(i==1 && helpers.mediaState.get("playing").flag()){
                block(cx-4.5f,cy-5,cx-1.5f,cy+5,.8f,color);
                block(cx+1.5f,cy-5,cx+4.5f,cy+5,.8f,color);
            }else{
                float direction=i==0?-1.f:1.f;
                float rear=cx-3.5f*direction,front=cx+3.5f*direction;
                line(rear,cy-5,rear,cy+5,color,1.6f);
                line(rear,cy-5,front,cy,color,1.6f);line(front,cy,rear,cy+5,color,1.6f);
                if(i!=1)line(cx+6.5f*direction,cy-5,cx+6.5f*direction,cy+5,color,1.6f);
            }
        }
    }
    // Playback position from the published state, advanced by the time since it was read.
    static bool playbackClock(double &position,double &duration)
    {
        const auto &m=helpers.mediaState;
        auto number=[&](const char *key,double fallback){const auto &v=m.get(key);return v.kind==Value::Number?v.number:fallback;};
        duration=number("duration",0);position=number("position",-1);
        if(duration<=0 || position<0 || m.get("title").str().empty())return false;
        if(m.get("playing").flag())position+=double(GetTickCount64()-mediaStateTick)/1000.0;
        position=std::clamp(position,0.,duration);
        return true;
    }
    static std::wstring clockText(double seconds)
    {
        const int total=int(std::max(0.,seconds));
        const int minutes=total/60,rest=total%60;
        return (minutes>=60?std::to_wstring(minutes/60)+L":"+(minutes%60<10?L"0":L"")+std::to_wstring(minutes%60):std::to_wstring(minutes))+
               L":"+(rest<10?L"0":L"")+std::to_wstring(rest);
    }
    // A progress track from left to right centred on y; elapsed and remaining time at its ends when they fit.
    bool progressBar(float left,float right,float y,bool times,float thick=3)
    {
        double position=0,duration=0;
        if(right-left<24 || !playbackClock(position,duration))return false;
        if(times && right-left>=170){
            textLine(tile,clockText(position),left,y-9,left+42,y+9,11,theme.muted,false,DWRITE_TEXT_ALIGNMENT_LEADING);
            textLine(tile,L"-"+clockText(duration-position),right-46,y-9,right,y+9,11,theme.muted,false,DWRITE_TEXT_ALIGNMENT_TRAILING);
            left+=44;right-=48;
        }
        const float fill=left+(right-left)*float(position/duration);
        block(left,y-thick/2,right,y+thick/2,thick/2,contrast?theme.muted:blend(track,theme.muted,.35f));
        if(fill>left+.5f)block(left,y-thick/2,std::max(fill,left+thick),y+thick/2,thick/2,contrast?theme.text:accent);
        return true;
    }
    // A Combined widget's row: its values joined by the separator, with one icon to the left, to
    // the right, between the first value and the rest, or none.
    void comboRow()
    {
        const auto &parts=tile.w.parts;
        if(parts.empty())return;
        const std::string iconKind=parts[size_t(std::clamp(tile.w.iconPart,0,int(parts.size())-1))];
        const bool bar=edgeWidget(tile.w);
        const float iconSize=bar?std::clamp(std::round(h*.4f),14.f,24.f):14.f;
        const float size=bar?std::min(std::clamp(h*.3f,14.f,20.f),h*.53f):std::min(14.f,h*.53f);
        const float gap=std::round(iconSize*.5f);
        const unsigned iconColor=iconKind=="memory" || iconKind=="network" || iconKind=="volume" || iconKind=="battery" ||
                                 iconKind=="batteryRate"?secondary:accent;
        std::vector<std::wstring> values;
        for(auto &kind:parts){
            Widget part=tile.w;part.type=kind;
            auto value=compactValue(part,content(part));
            if(!value.empty())values.push_back(value);
        }
        auto join=[&](size_t from){
            std::wstring out;
            for(size_t i=from;i<values.size();++i){if(!out.empty())out+=tile.w.separator;out+=values[i];}
            return out;
        };
        const float iconY=(h-iconSize)/2;
        const auto &place=tile.w.iconPlacement;
        if(place=="none"){text(join(0),pad,0,w-pad,h,size,theme.text);return;}
        if(place=="right"){
            text(join(0),pad,0,w-pad-iconSize-gap,h,size,theme.text);
            glyph(iconKind,w-pad-iconSize,iconY,iconSize,iconColor);
            return;
        }
        if(place=="middle" && values.size()>=2){
            const auto first=values[0];
            const float firstWidth=std::ceil(measureLine(theme.font,first,size,false));
            float x=pad;
            text(first,x,0,w-pad,h,size,theme.text);
            x+=firstWidth+gap;
            glyph(iconKind,x,iconY,iconSize,iconColor);
            x+=iconSize+gap;
            text(join(1),x,0,w-pad,h,size,theme.text);
            return;
        }
        glyph(iconKind,pad,iconY,iconSize,iconColor);
        text(join(0),pad+iconSize+gap,0,w-pad,h,size,theme.text);
    }
    // Now playing in a bar row: previous / play-pause / next at the right end and, along the
    // bottom edge, a hairline of the playback position. Returns where the title must end.
    float barMediaControls(float right)
    {
        if(tile.w.type!="nowPlaying" || helpers.mediaState.get("title").str().empty())return right;
        if(tile.w.mediaProgress && h>=24){
            double position=0,duration=0;
            if(playbackClock(position,duration)){
                const float y=h-std::max(2.5f,h*.07f),from=pad,to=w-pad;
                block(from,y-1,to,y+1,1,contrast?theme.muted:blend(track,theme.muted,.25f));
                block(from,y-1,from+(to-from)*float(position/duration),y+1,1,contrast?theme.text:accent);
            }
        }
        if(!tile.w.mediaBarControls || w<200 || h<30)return right;
        playbackRow(right-98,(h-28)/2);
        return right-104;
    }
    // The Playback progress widget: a track that always spans the width it is given.
    void mediaProgressFace(const Content &c)
    {
        if(h<=46 || edgeWidget(tile.w)){
            const float y=h/2;
            if(!progressBar(pad,w-pad,y,w>=170,std::clamp(h*.09f,3.f,5.f)))
                textLine(tile,L"Nothing playing",pad,0,w-pad,h,12,theme.muted,false,DWRITE_TEXT_ALIGNMENT_CENTER);
            return;
        }
        header(c,accent);
        const float top=pad+24,bottom=h-pad;
        text(c.sub.empty()?L"Nothing playing":c.sub,pad,top,w-pad,std::min(bottom-22,top+26),std::clamp(w*.06f,13.f,19.f),theme.text,true);
        progressBar(pad,w-pad,bottom-9,true,4);
    }
    void mediaCard(const Content &c)
    {
        header(c, accent);
        const float top=pad+24, bottom=h-pad;
        const float side=std::max(0.f,std::min({160.f,bottom-top,w*.36f,w-2*pad-113.f}));
        const float left=tile.w.mediaArtwork && side>=29?pad+side+std::min(14.f,w*.045f):pad;
        const bool titled=!helpers.mediaState.get("title").str().empty();
        const bool controls=tile.w.mediaControls && bottom-top>=82 && w-pad-left>=98 && titled;
        float textBottom=controls?bottom-33:bottom;
        if(controls)playbackRow(left,bottom-28);
        // Taller cards show the playback position above the controls.
        if(tile.w.mediaProgress && titled && textBottom-top>=62){
            progressBar(left,w-pad,textBottom-6,w-pad-left>=170);
            textBottom-=18;
        }
        if(!tile.w.mediaArtwork){
            const float center=(top+textBottom)*.5f;
            const bool subtitle=!c.sub.empty() && textBottom-top>=35;
            const float titleCenter=center-(subtitle?9.f:0.f);
            fitted(c.main,pad,std::max(top,titleCenter-16),w-pad,std::min(textBottom,titleCenter+16),
                   std::clamp(w*.075f,16.f,26.f),theme.text,true);
            if(subtitle)text(c.sub,pad,titleCenter+13,w-pad,textBottom,13,theme.muted);
            return;
        }
        if (side < 29)
        {
            text(c.main, pad, top - 2, w - pad, h - 3, 16, theme.text, true);
            return;
        }
        float y = top + std::max(0.f, (h - pad - top - side) / 2), right = pad + side;
        auto art = albumArt(tile);
        if (art)
        {
            art->SetTransform(D2D1::Matrix3x2F::Scale(side / 160.f, side / 160.f) *
                              D2D1::Matrix3x2F::Translation(pad, y));
            auto box = D2D1::RoundedRect(D2D1::RectF(pad, y, right, y + side), std::min(12.f, side * .16f),
                                         std::min(12.f, side * .16f));
            r->FillRoundedRectangle(box, art);
        }
        else
        {
            auto bg = contrast ? base : blend(base, accent, .18f);
            block(pad, y, right, y + side, 9, bg);
            float cx = pad + side / 2, cy = y + side / 2;
            for (float scale : {.36f, .31f, .245f})
                ring(cx, cy, side * scale, blend(bg, theme.muted, .45f));
            dot(cx, cy, side * .14f, accent);
            dot(cx, cy, side * .035f, bg);
        }
        const float center=(top+textBottom)/2;
        float titleTop=c.sub.empty()?center-14:center-24;
        text(c.main, left, titleTop, w - pad, titleTop+28, std::clamp(w * .065f, 14.f, 23.f), theme.text,
             true);
        if(!c.sub.empty())text(c.sub, left, center + 4, w - pad, center + 26, 13, theme.muted);
    }
    float lyricParagraph(const std::wstring &line, float top, float bottom, float size, unsigned color,
                         bool bold = false, bool scrollable = false)
    {
        auto style = font(theme.font, size, bold);
        if (!style || line.empty() || bottom <= top || w <= 2 * pad)
            return 0;
        IDWriteTextLayout *layout = nullptr;
        float height = bottom - top;
        if (FAILED(dw->CreateTextLayout(line.data(), UINT32(line.size()), style, w - 2 * pad,
                                        scrollable ? 1000000.f : height, &layout)))
            return 0;
        layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        DWRITE_TRIMMING noTrim{};
        layout->SetTrimming(&noTrim,nullptr);
        layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        DWRITE_TEXT_METRICS metrics{};
        layout->GetMetrics(&metrics);
        if (scrollable)
        {
            tile.lyricScrollMax = std::max(0.f, metrics.height - height);
            tile.lyricScroll = std::clamp(tile.lyricScroll, 0.f, tile.lyricScrollMax);
        }
        r->PushAxisAlignedClip(D2D1::RectF(pad, top, w - pad, bottom), D2D1_ANTIALIAS_MODE_ALIASED);
        ink(color);
        const float offset=scrollable?std::clamp(tile.readingScroll.at(tile.lyricScroll,frameTime),0.f,tile.lyricScrollMax):0.f;
        r->DrawTextLayout(point(pad,top-offset),layout,brush);
        r->PopAxisAlignedClip();
        layout->Release();
        return std::min(height, metrics.height);
    }
    bool compactLyric(const Content &c,float left,float right)
    {
        if(helpers.mediaState.get("lyricMode").str()!="synced" || right<=left)return false;
        const float size=std::min(14.f,h*.53f),row=std::min(h,std::ceil(size*1.45f)),top=(h-row)/2;
        // Going back (a seek to an earlier line) slides the other way.
        const float direction=tile.lyricMotion.jump<0?-1.f:1.f;
        const float remaining=tile.lyricMotion.remaining(frameTime),shift=remaining*row*direction;
        r->PushAxisAlignedClip(D2D1::RectF(left,top,right,top+row),D2D1_ANTIALIAS_MODE_ALIASED);
        if(remaining>0)text(tile.lyricMotion.departing,left,top+shift-row*direction,right,top+shift-row*direction+row,size,theme.text);
        const auto value=compactValue(tile.w,c);
        const float sung=remaining>0 || value!=c.main?-1.f:lyricSungCharacters(tile.w,c.main);
        IDWriteTextLayout *line=nullptr;
        auto style=sung>=0?font(theme.font,size,false):nullptr;
        if(style && SUCCEEDED(dw->CreateTextLayout(value.data(),UINT32(value.size()),style,right-left,row,&line))){
            // As on lyric cards, the bar line waits in the secondary colour and fills as it is sung.
            line->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            line->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            DWRITE_TRIMMING ellipsis{DWRITE_TRIMMING_GRANULARITY_CHARACTER,0,0};
            IDWriteInlineObject *dots=nullptr;
            if(SUCCEEDED(dw->CreateEllipsisTrimmingSign(line,&dots))){line->SetTrimming(&ellipsis,dots);dots->Release();}
            ink(theme.muted);
            r->DrawTextLayout(point(left,top),line,brush);
            sungHighlight(*line,left,top,sung,theme.text);
            line->Release();
        }else text(value,left,top+shift,right,top+row+shift,size,theme.text);
        r->PopAxisAlignedClip();
        return true;
    }
    const LyricLayouts::Row &wrappedCue(const std::wstring &value,float size,bool bold)
    {
        auto &rows=tile.lyricLayouts.rows;
        auto key=std::make_pair(value,bold?-size:size);
        auto found=rows.find(key);
        if(found!=rows.end())return found->second;
        auto &row=rows[std::move(key)];
        auto style=font(theme.font,size,bold);
        if(!style || value.empty() || FAILED(dw->CreateTextLayout(value.data(),UINT32(value.size()),style,
                                             tile.lyricLayouts.width,100000,&row.layout)))return row;
        row.layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        if(tile.w.lyricAlign=="center")row.layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        DWRITE_TRIMMING noTrim{};
        row.layout->SetTrimming(&noTrim,nullptr);
        row.layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        DWRITE_TEXT_METRICS metrics{};
        if(SUCCEEDED(row.layout->GetMetrics(&metrics)))row.height=std::ceil(metrics.height);
        return row;
    }
    // Redraws the first `sung` characters of a laid-out line in `color`, clipped to the glyph runs
    // they occupy across wrapped rows, with the next character filled in proportion.
    void sungHighlight(IDWriteTextLayout &layout,float x,float y,float sung,unsigned color)
    {
        const UINT32 whole=UINT32(std::max(0.f,sung));
        std::vector<DWRITE_HIT_TEST_METRICS> runs(8);
        UINT32 count=0;
        if(whole>0){
            HRESULT hr=layout.HitTestTextRange(0,whole,x,y,runs.data(),UINT32(runs.size()),&count);
            if(hr==E_NOT_SUFFICIENT_BUFFER){runs.resize(count);hr=layout.HitTestTextRange(0,whole,x,y,runs.data(),count,&count);}
            if(FAILED(hr))count=0;
        }
        runs.resize(count);
        const float fraction=sung-float(whole);
        if(fraction>0){
            FLOAT px=0,py=0;DWRITE_HIT_TEST_METRICS partial{};
            if(SUCCEEDED(layout.HitTestTextPosition(whole,FALSE,&px,&py,&partial))){
                partial.left+=x;partial.top+=y;partial.width*=fraction;
                runs.push_back(partial);
            }
        }
        ink(color);
        for(const auto &run:runs){
            if(run.width<=0 || run.height<=0)continue;
            r->PushAxisAlignedClip(D2D1::RectF(run.left,run.top,run.left+run.width,run.top+run.height),D2D1_ANTIALIAS_MODE_ALIASED);
            r->DrawTextLayout(point(x,y),&layout,brush);
            r->PopAxisAlignedClip();
        }
    }
    void timedCues(const Content &c,float top,float bottom)
    {
        auto &cache=tile.lyricLayouts;
        // Lyrics sit a little further in than the card's other content.
        const float side=pad+std::min(6.f,w*.025f);
        const float width=w-2*side,room=bottom-top,gap=5;
        if(room<1 || width<1)return;
        const bool centered=tile.w.lyricAlign=="center";
        if(cache.width!=width || cache.family!=theme.font || cache.centered!=centered || cache.rows.size()>384){
            cache.clear();cache.width=width;cache.family=theme.font;cache.centered=centered;
        }
        const float mainSize=std::min(std::clamp(w*.076f,16.f,23.f),std::max(12.f,room*.66f));
        const auto &main=wrappedCue(c.main,mainSize,true);
        const float mainHeight=std::min(room,main.height);
        const auto &m=helpers.mediaState;
        const auto &past=m.get("previousLines").array,&future=m.get("nextLines").array;
        std::vector<const LyricLayouts::Row*> above,below;
        float before=0,after=0;
        auto fit=[&](const std::string &line,float budget,float &used,std::vector<const LyricLayouts::Row*> &out){
            if(line.empty())return true;
            const auto &row=wrappedCue(wide(line),14,false);
            if(!row.layout || row.height+gap>budget-used)return false;
            out.push_back(&row);used+=row.height+gap;return true;
        };
        size_t pastIndex=0;
        auto fillPast=[&](float budget){
            if(past.empty()){
                if(above.empty())fit(m.get("previous").str(),budget,before,above);
                return;
            }
            while(pastIndex<past.size() && fit(past[pastIndex].string,budget,before,above))++pastIndex;
        };
        if(tile.w.lyricContext=="both"){
            float budget=std::max(0.f,room-mainHeight);
            if(!future.empty() || !m.get("next").str().empty())budget*=.45f;
            fillPast(budget);
        }
        if(tile.w.lyricContext!="current"){
            float budget=room-mainHeight-before;
            if(!future.empty()){
                for(auto &v:future)if(!fit(v.string,budget,after,below))break;
            }else if(fit(m.get("next").str(),budget,after,below)){
                std::istringstream stream(m.get("following").str());std::string line;
                while(std::getline(stream,line) && fit(line,budget,after,below)){}
            }
        }
        if(tile.w.lyricContext=="both")fillPast(room-mainHeight-after);
        const float motion=tile.lyricMotion.remaining(frameTime);
        // A jump (a seek, or several lines at once) glides the new block in from the direction it
        // came from and fades it up while the old line drifts away, instead of snapping.
        const bool jumping=motion>0 && tile.lyricMotion.jump!=0;
        float remaining=jumping?0.f:motion;
        const float jumpDistance=std::min(32.f,room*.3f)*float(tile.lyricMotion.jump);
        const float alpha=jumping?1-motion:1.f;
        // During a line change the departing line shrinks from the current-line style into the
        // past-line style while the arriving line grows the other way. Heights are interpolated
        // and the two sizes crossfade, so every frame matches its neighbours with no jump.
        const LyricLayouts::Row *outgoing=remaining?&wrappedCue(tile.lyricMotion.departing,14,false):nullptr;
        const LyricLayouts::Row *outgoingBig=remaining?&wrappedCue(tile.lyricMotion.departing,mainSize,true):nullptr;
        const LyricLayouts::Row *arrivingSmall=remaining?&wrappedCue(c.main,14,false):nullptr;
        auto lerp=[](float a,float b,float t){return a+(b-a)*t;};
        const float outgoingHeight=outgoing?lerp(outgoing->height,std::min(room,outgoingBig->height),remaining):0;
        const float step=outgoing?outgoingHeight+gap:0;
        const float arrivingHeight=arrivingSmall?lerp(mainHeight,arrivingSmall->height,remaining):mainHeight;
        tile.lyricRestTop=top+before;
        float offset=remaining*((tile.lyricFromTop>=0?tile.lyricFromTop:tile.lyricRestTop)+step-tile.lyricRestTop);
        if(jumping)offset+=motion*jumpDistance;
        auto draw=[&](const LyricLayouts::Row &row,float y,unsigned color){
            if(!row.layout || y>=bottom || y+row.height<=top)return;
            ink(color);
            if(alpha<1)brush->SetOpacity(std::clamp(alpha,0.f,1.f));
            r->DrawTextLayout(point(side,y),row.layout,brush);
            if(alpha<1)brush->SetOpacity(1.f);
        };
        auto drawFaded=[&](const LyricLayouts::Row &row,float y,unsigned color,float opacity){
            opacity*=alpha;
            if(opacity<=.003f || !row.layout || y>=bottom || y+row.height<=top)return;
            ink(color);brush->SetOpacity(std::clamp(opacity,0.f,1.f));
            r->DrawTextLayout(point(side,y),row.layout,brush);
            brush->SetOpacity(1.f);
        };
        auto drawOutgoing=[&](float y){
            drawFaded(*outgoingBig,y,theme.text,remaining);
            drawFaded(*outgoing,y,theme.muted,1-remaining);
        };
        // Lines arriving and leaving fade out softly at the top and bottom edges.
        const D2D1_RECT_F bounds=D2D1::RectF(side-2,top,w-side+2,bottom);
        const float edge=std::min(18.f,room*.2f);
        const bool fadeTop=!above.empty() || outgoing,fadeBottom=!below.empty();
        ID2D1Layer *fadeLayer=nullptr;ID2D1LinearGradientBrush *fade=nullptr;
        if(edge>2 && (fadeTop || fadeBottom)){
            D2D1_GRADIENT_STOP stops[]={{0,D2D1::ColorF(0,0,0,fadeTop?0.f:1.f)},{edge/room,D2D1::ColorF(0,0,0,1)},
                                        {1-edge/room,D2D1::ColorF(0,0,0,1)},{1,D2D1::ColorF(0,0,0,fadeBottom?0.f:1.f)}};
            ID2D1GradientStopCollection *collection=nullptr;
            if(SUCCEEDED(r->CreateGradientStopCollection(stops,4,&collection)) &&
               SUCCEEDED(r->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(0,top),D2D1::Point2F(0,bottom)),collection,&fade)))
                r->CreateLayer(nullptr,&fadeLayer);
            release(collection);
        }
        const bool faded=fade && fadeLayer;
        if(faded)r->PushLayer(D2D1::LayerParameters(bounds,nullptr,D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,D2D1::IdentityMatrix(),1.f,fade),fadeLayer);
        else r->PushAxisAlignedClip(bounds,D2D1_ANTIALIAS_MODE_ALIASED);
        if(jumping){
            // The line being left drifts the other way and fades out under the arriving block.
            const auto &old=wrappedCue(tile.lyricMotion.departing,mainSize,true);
            if(old.layout){
                const float y0=top+before-(1-motion)*jumpDistance;
                ink(theme.text);brush->SetOpacity(std::clamp(motion,0.f,1.f));
                r->DrawTextLayout(point(side,y0),old.layout,brush);
                brush->SetOpacity(1.f);
            }
        }
        float y=top+before+offset;
        bool outgoingDrawn=false;
        for(auto row:above){
            if(row==outgoing && !outgoingDrawn){y-=step;drawOutgoing(y);outgoingDrawn=true;continue;}
            y-=row->height+gap;draw(*row,y,theme.muted);
        }
        if(outgoing && !outgoingDrawn)drawOutgoing(top+before+offset-step);
        y=top+before+offset;
        const float sung=motion>0?-1.f:lyricSungCharacters(tile.w,c.main);
        if(sung>=0 && main.layout){
            // The line waits in the secondary colour and fills with the text colour as it is sung.
            draw(main,y,theme.muted);
            sungHighlight(*main.layout,side,y,sung,theme.text);
        }else if(arrivingSmall){
            drawFaded(*arrivingSmall,y,theme.muted,remaining);
            drawFaded(main,y,theme.text,1-remaining);
        }else draw(main,y,theme.text);
        y+=arrivingHeight+gap;
        for(auto row:below){draw(*row,y,theme.muted);y+=row->height+gap;}
        if(faded)r->PopLayer();else r->PopAxisAlignedClip();
        release(fade);release(fadeLayer);
    }
    void lyricCard(const Content &c)
    {
        const auto &m = helpers.mediaState;
        const auto mode = m.get("lyricMode").str();
        auto title = wide(m.get("title").str()), artist = wide(m.get("artist").str());
        auto key = title + L"\n" + artist + L"\n" + wide(m.get("album").str()) + L"\n" + wide(m.get("source").str());
        if (key != tile.lyricTrack)
        {
            tile.lyricTrack = std::move(key);
            tile.lyricScroll = 0;
            tile.readingScroll={};
        }
        tile.lyricScrollMax = 0;
        bool reading = mode == "plain" || mode == "no-timeline";
        if (!reading){tile.lyricScroll=0;tile.readingScroll={};}
        header(c, accent);
        float y = h < 72 ? 22.f : pad + 22, bottom = h - (h < 72 ? 2 : pad);
        if (h >= 118 && !title.empty())
        {
            text(artist.empty() ? title : title + L" · " + artist, pad, bottom - 19, w - pad, bottom,
                 12, theme.muted);
            bottom -= 24;
        }
        if (reading)
        {
            lyricParagraph(wide(m.get("plainLyrics").str()), y, bottom, std::clamp(w * .063f, 14.f, 19.f),
                           theme.text, false, true);
            return;
        }
        if (mode != "synced")
        {
            lyricParagraph(c.main, y, bottom, std::min(17.f, std::max(12.f, (bottom - y) * .66f)), theme.muted);
            return;
        }
        timedCues(c,y,bottom);
    }
    float taskLabelWidth(const std::wstring &s,float size,bool bold)
    {
        auto format=font(tileTheme(tile.w).font,size,bold);
        IDWriteTextLayout *layout=nullptr;
        float width=0;
        if(format && !s.empty() && SUCCEEDED(dw->CreateTextLayout(s.data(),UINT32(std::min<size_t>(s.size(),512)),format,65536.f,256.f,&layout))){
            DWRITE_TEXT_METRICS metrics{};
            if(SUCCEEDED(layout->GetMetrics(&metrics)))width=metrics.widthIncludingTrailingWhitespace;
            layout->Release();
        }
        return width;
    }
    void tasksBar()
    {
        auto groups = tileGroups(tasks, tile.w, tile.screen);
        const bool icons=tile.w.taskButtonStyle!="label", labels=tile.w.taskButtonStyle!="icon";
        DWRITE_TEXT_ALIGNMENT alignment=DWRITE_TEXT_ALIGNMENT_LEADING;
        if(!icons && tile.w.taskLabelAlignment=="center")alignment=DWRITE_TEXT_ALIGNMENT_CENTER;
        else if(!icons && tile.w.taskLabelAlignment=="right")alignment=DWRITE_TEXT_ALIGNMENT_TRAILING;
        if (groups.empty())
        {
            float left=pad;
            if(icons && labels)left=compactLabelStart("activeWindow",secondary);
            if(labels)textLine(tile,L"Open apps",left,0,w-pad,h,13,theme.muted,false,alignment);
            else{float s=std::min({float(tile.w.taskIconSize),w*.72f,h*.72f});glyph("activeWindow",(w-s)/2,(h-s)/2,s,theme.muted);}
            return;
        }
        auto grid=widgetTaskGrid(current,tile.w,int(groups.size()),w,h);
        const float scale=pixelsPerDip, step=grid.used(w)/grid.columns;
        auto px=[&](float dip){return LONG(std::lround(dip*scale));};
        auto dx=[&](LONG x){return x/scale-origin.x;};
        auto dy=[&](LONG y){return y/scale-origin.y;};
        const RECT body{px(origin.x),px(origin.y),px(origin.x+w),px(origin.y+h)};
        const EdgeFace face=itemFace(current,tile.w);
        const bool continuous=continuousItem(current,tile.w);
        for (int i = 0; i < grid.shown; i++)
        {
            auto cell=grid.cell(i,w,scale,origin.x,origin.y);
            LONG width=cell.right-cell.left,height=cell.bottom-cell.top;
            if(width<1 || height<1)continue;
            auto highlight=taskChipFace(cell,body,scale,taskOuterRadius,float(theme.radius),face,continuous);
            RECT chip{LONG(highlight.box.left),LONG(highlight.box.top),LONG(highlight.box.right),LONG(highlight.box.bottom)};
            LONG gx=chip.left-cell.left;
            const bool more=i+1==grid.shown && int(groups.size())>grid.shown;
            const bool active=!more && taskGroupActive(groups[i],lastApp);
            const bool hovered=i==tile.hoveredTaskCell;
            if(active || hovered){
                highlight.box={dx(chip.left),dy(chip.top),dx(chip.right),dy(chip.bottom)};
                for(auto &corner:highlight.corners)corner/=scale;
                auto &shape=active?tile.taskHighlight:tile.taskHoverPath;
                if(auto path=shape.get(d2d,highlight)){
                    const float strength=highlightStrength();
                    ink(contrast ? base : hovered?blend(base,theme.text,std::min(1.f,(active?.23f:.12f)*strength))
                                                  :blend(base,accent,std::min(1.f,.13f*strength)));
                    r->FillGeometry(path,brush);
                    if(hovered && contrast){ink(theme.text);r->DrawGeometry(path,brush,1.f/scale);}
                }
            }
            int lane=taskMarkerLane(tile.w);
            LONG markerWidth=px(tile.w.taskIndicator=="dot"?4:10);
            if(chip.bottom-chip.top-px(2+lane)<px(labels?12:4) || markerWidth>chip.right-chip.left)lane=0;
            LONG air=px(1),top=chip.top+air,bottom=chip.bottom-(px(2+lane)-air);
            LONG inset=std::max(gx+air,px(std::min(pad,step*.16f)));
            LONG left=cell.left+inset,right=cell.right-inset;
            const std::wstring title=more?L"More apps":shortTaskName(groups[i].front().title,tile.w.taskLabelMaxChars);
            const float labelSize=bottom-top>=px(16)?13.f:std::max(1.f,(bottom-top)/scale*.8f);
            if(icons){
                LONG pixels=std::min({px(float(tile.w.taskIconSize)),bottom-top,labels?right-left:chip.right-chip.left-2*air});
                if(pixels>0){
                    // Icon and name move together as one group, placed by the label alignment
                    // (centred by default) whenever the name leaves spare room in the button.
                    LONG shift=0;
                    if(labels && tile.w.taskLabelAlignment!="left"){
                        LONG group=pixels+px(6)+LONG(std::ceil(taskLabelWidth(title,labelSize,active)*scale));
                        LONG room=right-left;
                        if(group<room)shift=tile.w.taskLabelAlignment=="right"?room-group:(room-group)/2;
                    }
                    LONG iconX=labels?left+shift:chip.left+(chip.right-chip.left-pixels+1)/2;
                    LONG iconY=top+(bottom-top-pixels+1)/2;
                    if(meltItem(current,tile.w)){
                        RECT room{labels?left:chip.left+air,top,labels?right:chip.right-air,bottom};
                        auto safe=meltIconBox(face,body,room,{iconX,iconY,iconX+pixels,iconY+pixels},taskOuterRadius*scale,px(2));
                        iconX=safe.left;iconY=safe.top;pixels=widthOf(safe);
                    }
                    if(pixels>0){
                        float x=dx(iconX),y=dy(iconY),size=pixels/scale;
                        if(more){
                            for(int j=-1;j<=1;++j)dot(x+size*(.5f+j*.27f),y+size*.5f,std::max(.6f,size*.065f),theme.text);
                        }else{
                            auto icon=taskIcons.get(groups[i].front(),pixels,UINT(std::lround(96*scale)));
                            auto bitmap=tile.appImages.get(r,icon);
                            if(bitmap)r->DrawBitmap(bitmap,D2D1::RectF(x,y,dx(iconX+pixels),dy(iconY+pixels)),1.f,D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                            else glyph("activeWindow",x,y,size,theme.muted);
                        }
                        left=iconX+pixels+px(6);
                    }
                }
            }
            if(labels && left<right && bottom>top)
                textLine(tile,title,dx(left),dy(top),dx(right),dy(bottom),labelSize,theme.text,active,alignment);
            if(active && lane){
                bool circle=tile.w.taskIndicator=="dot";
                LONG widthPx=px(circle?4:10),heightPx=px(circle?4:2),end=chip.bottom-px(2);
                if(widthPx<=chip.right-chip.left && end-heightPx>=chip.top){
                    LONG x=chip.left+(chip.right-chip.left-widthPx+1)/2;
                    block(dx(x),dy(end-heightPx),dx(x+widthPx),dy(end),heightPx/(2*scale),accent);
                }
            }
        }
    }

  public:
    void drawEdgeBackdrop(){backdrop();}
    Card(Tile &t, float width, float height,ULONGLONG now=GetTickCount64())
        : tile(t), r(t.target), brush(t.brush), theme(tileTheme(t.w)), w(width), h(height),
          pad(cardContentPadding(width,height)),frameTime(now),
          base(edgeWidget(t.w) ? theme.bg : theme.panel), accent(theme.accent), secondary(theme.accent2),
          track(contrast ? theme.border : blend(base, theme.muted, .20f))
    {
        float dpiX, dpiY;
        r->GetDpi(&dpiX, &dpiY);
        pixelsPerDip = dpiX / 96.f;
        D2D1_MATRIX_3X2_F transform;
        r->GetTransform(&transform);
        // Both the resident surface and the gallery draw in DIPs, with translation only.
        origin = point(transform._31, transform._32);
    }
    void draw()
    {
        if(tile.w.type=="nowPlaying")tile.playbackButtons={};
        if(!tile.cornerEnds || !tile.returnPixels){drawLogical();return;}
        const auto bounds=tileWindowBounds(tile);
        const float x=(tile.rect.left-bounds.left)/pixelsPerDip,y=(tile.rect.top-bounds.top)/pixelsPerDip;
        D2D1_MATRIX_3X2_F saved;
        r->GetTransform(&saved);
        auto local=saved;local._31+=x;local._32+=y;r->SetTransform(local);
        origin.x+=x;origin.y+=y;
        w=widthOf(tile.rect)/pixelsPerDip;h=heightOf(tile.rect)/pixelsPerDip;
        pad=cardContentPadding(w,h);
        drawLogical();
        r->SetTransform(saved);
    }
  private:
    void drawSurfaceHover(const Tile &back)
    {
        // The item HWND clips this fill to its slot. Both ends use the bar's
        // actual outline, so adjacent items have straight, independent seams.
        const float scale=pixelsPerDip;
        const bool shared=&back!=&tile;
        const float bw=shared?widthOf(back.rect)/scale:w,bh=shared?heightOf(back.rect)/scale:h;
        const auto &barTheme=tileTheme(back.w);
        const auto &finish=back.w.finish.empty()?barTheme.finish:back.w.finish;
        float border=std::min({pixelWeight(finish=="outline" || contrast ? 2.f : 1.5f),bw,bh});
        D2D1_MATRIX_3X2_F saved;
        r->GetTransform(&saved);
        auto offset=saved;
        offset._31+=(back.rect.left-tile.rect.left)/scale;
        offset._32+=(back.rect.top-tile.rect.top)/scale;
        if(shared)r->PushAxisAlignedClip(D2D1::RectF(0,0,w,h),D2D1_ANTIALIAS_MODE_ALIASED);
        r->SetTransform(offset);
        ink(contrast?barTheme.accent:barTheme.text);
        brush->SetOpacity(std::min(1.f,tile.glow*(contrast?.28f:.085f*highlightStrength())));
        const auto face=attachedFace(current,back.w);
        if(face==EdgeFace::floating){
            float radius=std::max(0.f,std::min({float(barTheme.radius),bw*.5f,bh*.5f})-border);
            r->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(border,border,bw-border,bh-border),radius,radius),brush);
        }else{
            EdgeShape shape(face,bw,bh,float(barTheme.radius),surfaceEdgeStyle(current,back.w.surface)=="melt",
                            1,back.dockBacking,back.cornerEnds,back.returnPixels/scale);
            if(tile.edgePaths.prepare(d2d,shape,border))r->FillGeometry(tile.edgePaths.inner,brush);
        }
        brush->SetOpacity(1.f);r->SetTransform(saved);
        if(shared)r->PopAxisAlignedClip();
    }
    void drawLogical()
    {
        logicalOrigin = origin;
        if (tile.dockBacking) {backdrop();return;}
        if (continuousItem(current,tile.w)) {
            if(tile.glow>0){
                if(const Tile *back=sharedBarFor(tile))drawSurfaceHover(*back);
            }
            contents();
            return;
        }
        const auto inner = backdrop();
        if(edgeWidget(tile.w) && tile.glow>0 && !tile.layer.effect)drawSurfaceHover(tile);
        EdgeShape shape(attachedFace(current, tile.w), w, h, float(theme.radius),
                        surfaceEdgeStyle(current, tile.w.surface) == "melt");
        taskOuterRadius=shape.face==EdgeFace::floating?std::min(float(theme.radius),std::min(w,h)/2):shape.radius;
        if (!edgeWidget(tile.w))
        {
            drawDesktopContents(inner);
            return;
        }
        // Keep text, icons and graphs inside the body of each tab without rotating the content.
        D2D1_MATRIX_3X2_F saved;
        r->GetTransform(&saved);
        if (shape.shoulder > 0)
        {
            const float x = shape.vertical() ? 0 : shape.shoulder;
            const float y = shape.vertical() ? shape.shoulder : 0;
            auto translated = saved;
            translated._31 += x;
            translated._32 += y;
            r->SetTransform(translated);
            origin.x += x;
            origin.y += y;
            w -= 2 * x;
            h -= 2 * y;
            pad=cardContentPadding(w,h);
        }
        contents();
        if (shape.shoulder > 0)
            r->SetTransform(saved);
    }

  private:
    void drawDesktopContents(const D2D1_ROUNDED_RECT &inner)
    {
        auto bounds = inner.rect;
        if (tile.w.type == "spacer" || bounds.right <= bounds.left || bounds.bottom <= bounds.top)
            return;
        if (inner.radiusX > 0)
        {
            // The inscribed rectangle meets each inner corner on its 45-degree diagonal.
            const float cornerInset = inner.radiusX * (1.f - 1.f / std::sqrt(2.f));
            if (h > 46)
                pad = std::max(pad, roundedCardInset(bounds.left-snap(0,origin.x),inner.radiusX));
            D2D1_ROUNDED_RECT cached{};
            if (tile.contentMask) tile.contentMask->GetRoundedRect(&cached);
            if (!tile.contentMask || cached.radiusX != inner.radiusX ||
                cached.rect.left != bounds.left || cached.rect.top != bounds.top ||
                cached.rect.right != bounds.right || cached.rect.bottom != bounds.bottom)
            {
                release(tile.contentMask);
                d2d->CreateRoundedRectangleGeometry(inner, &tile.contentMask);
            }
            if (tile.contentMask && !tile.contentLayer)
                r->CreateLayer(nullptr, &tile.contentLayer);
            if (tile.contentMask && tile.contentLayer)
            {
                auto layer = D2D1::LayerParameters(bounds, tile.contentMask);
                if (r->GetPixelFormat().alphaMode == D2D1_ALPHA_MODE_IGNORE)
                    layer.layerOptions = D2D1_LAYER_OPTIONS_INITIALIZE_FOR_CLEARTYPE;
                r->PushLayer(layer, tile.contentLayer);
                contents();
                r->PopLayer();
                return;
            }
            // If the rounded mask cannot be allocated, keep drawing in an inscribed rectangle.
            bounds.left += cornerInset;
            bounds.top += cornerInset;
            bounds.right -= cornerInset;
            bounds.bottom -= cornerInset;
        }
        r->PushAxisAlignedClip(bounds, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        contents();
        r->PopAxisAlignedClip();
    }
    void contents()
    {
        auto &type = tile.w.type;
        // Items without a text readout still get a window name, so screen readers and the
        // UI Automation tree say what they are (the Running apps strip lists its apps as children).
        if (type == "spacer" || type == "visualizer" || type == "tasks")
        {
            const std::wstring name = type == "tasks" ? L"Running apps" : type == "spacer" ? L"Spacer" : L"Audio visualizer";
            if (tile.hwnd && name != tile.accessibleName)
            {
                tile.accessibleName = name;
                SetWindowTextW(tile.hwnd, name.c_str());
            }
        }
        if (type == "spacer")
            return;
        if (type == "visualizer")
        {
            spectrum();
            return;
        }
        if (type == "tasks")
        {
            tasksBar();
            return;
        }
        auto c = content(tile.w);
        auto name = !c.spoken.empty() ? c.spoken : c.label + L" " + c.main + (c.sub.empty() ? L"" : L" " + c.sub);
        if (tile.hwnd && name != tile.accessibleName)
        {
            tile.accessibleName = name;
            SetWindowTextW(tile.hwnd, name.c_str());
        }
        if (localReadout(type))
            setTileTip(tile.hwnd, c.label + L": " + c.main + (c.sub.empty() ? L"" : L"\n" + c.sub) +
                                      (c.hint.empty() ? L"" : L"\n" + std::wstring(1, wchar_t(towupper(c.hint[0]))) + c.hint.substr(1)));
        if (type == "fans")
            setTileTip(tile.hwnd, fanTip(c));
        if(type=="tray" && trayRow())return;
        if(type=="systemArea" && edgeWidget(tile.w)){systemAreaRow();return;}
        if(type=="mediaProgress"){mediaProgressFace(c);return;}
        const bool expanded=tile.expandedDetail && h>64;
        // A narrow brightness button centres its percentage; with "Show icon" on, the icon joins it
        // as soon as the bar row has room for both (the 60 DIP compact icon width, 52 when fitted).
        const float brightnessRow=barReadoutIcon(tile.w)?(tile.w.fitHeight && edgeWidget(tile.w)?52.f:60.f):74.f;
        if(type=="brightness" && tile.w.brightnessShowPercent && brightness.value>=0 && w<brightnessRow && h<=46){
            textLine(tile,c.main,2,0,w-2,h,std::max(7.f,std::min(13.f,(w-4)*.39f)),theme.text,false,DWRITE_TEXT_ALIGNMENT_CENTER);
            return;
        }
        if(!expanded && meltItem(current,tile.w) && meltCompact(tile.w,w,h)){
            meltRow(c);
            return;
        }
        if(!expanded && type=="combo" && (h<=46 || edgeWidget(tile.w)) && !(meltItem(current,tile.w) && meltCompact(tile.w,w,h))){
            comboRow();
            return;
        }
        if(!expanded && iconOnlyItem(tile.w)){
            float size=std::max(1.f,std::min({iconOnlySize(tile.w,h),w-4,h-4}));
            float x=snap((w-size)/2,origin.x),y=snap((h-size)/2,origin.y);
            if(appWidget(tile.w))appIcon(x,y,size);
            else glyph(type,x,y,size,type=="volume"?secondary:accent);
            return;
        }
        if((type=="notifications" || (type=="brightness" && barReadoutIcon(tile.w) && (!tile.w.brightnessShowPercent || brightness.value<0))) && w<74 && (h<=46 || edgeWidget(tile.w))){
            float size=std::max(1.f,std::min({17.f,w-4,h-4}));
            glyph(type,(w-size)/2,(h-size)/2,size,accent);return;
        }
        if (!expanded && tile.w.fitHeight && edgeWidget(tile.w))
        {
            constexpr float margin = 12;
            float left = std::min(margin,w/4);
            if(appWidget(tile.w))left=appLabelStart(left,0,h);
            else if (w>=52 && barReadoutIcon(tile.w))
            {
                glyph(type,left,(h-14)/2,14,accent);
                left+=21;
            }
            if(type=="lyrics" && compactLyric(c,left,w-margin))return;
            const float right=barMediaControls(w-margin);
            auto value=compactValue(tile.w,c);
            auto layout=barTextLayout(tile.w,theme,value,std::max(1.f,right-left),h,true);
            if (layout)
            {
                ink(theme.text);
                r->DrawTextLayout(point(left,0),layout,brush,D2D1_DRAW_TEXT_OPTIONS_CLIP);
                layout->Release();
            }
            return;
        }
        if (type == "clock")
        {
            clock(c);
            return;
        }
        // Bar items keep the one-row layout at any bar height: no card caption such as
        // "Launcher", with the icon and text growing with the bar and centred vertically.
        const bool barRow=edgeWidget(tile.w) && type!="nowPlaying" && type!="cores" && type!="system" &&
                          type!="gpu" && type!="note" && type!="addon";
        if (h <= 46 || barRow)
        {
            auto color = (type == "memory" || type == "network" || type == "volume") ? secondary : accent;
            const float iconSize=barRow?std::clamp(std::round(h*.4f),14.f,24.f):14.f;
            float left = appWidget(tile.w)?appLabelStart(pad,0,h):compactLabelStart(type,color,60,iconSize);
            if(type=="lyrics" && compactLyric(c,left,w-pad))return;
            const float right=barMediaControls(w-pad);
            std::wstring value = compactValue(tile.w,c);
            if (type == "system" && w > 165)
                value += L"   " + bytes(sensors.mem);
            const float size=barRow?std::min(std::clamp(h*.3f,14.f,20.f),h*.53f):std::min(14.f,h*.53f);
            // Readouts use the room they are given, as Now playing does: a level line when the bar
            // is taller, the detail on a second line when it is tall, or after a " · " when wide.
            if(barRow && responsiveReadout(type)){
                if(std::isfinite(c.fraction) && h>=44){
                    const float y=h-std::max(3.f,h*.07f);
                    block(pad,y-1,w-pad,y+1,1,contrast?theme.muted:blend(track,theme.muted,.25f));
                    block(pad,y-1,pad+(w-2*pad)*float(std::clamp(c.fraction,0.,1.)),y+1,1,contrast?theme.text:color);
                }
                // Privacy and Lock keys fold their detail into the one-line value already
                // ("Mic · Teams"): two lines show the card's value over the detail, one line adds nothing.
                const bool ownDetail=type=="privacy" || type=="lockKeys";
                if(!c.sub.empty() && h>=56){
                    const float middle=h*.54f;
                    text(ownDetail?c.main:value,left,h*.08f,right,middle,size,theme.text,false);
                    text(c.sub,left,middle-2,right,h*.9f,std::max(11.f,size*.72f),theme.muted,false);
                    return;
                }
                if(!ownDetail && !c.sub.empty() && !tile.w.fitWidth &&
                   left+measureLine(theme.font,value+L" · "+c.sub,size,false)+2<=right)
                    value+=L" · "+c.sub;
            }
            if((type=="date" && tile.w.dateFormat=="long") || (type=="network" && tile.w.networkValue=="both"))
                fitted(value,left,0,right,h,size,theme.text,type=="date");
            else text(value, left, 0, right, h, size, theme.text,type=="date");
            return;
        }
        if (type == "fans")
        {
            fansCard(c);
            return;
        }
        if(appWidget(tile.w))
        {
            appCard(c);
            return;
        }
        if (type == "nowPlaying" && w >= 188 && h >= 80)
        {
            mediaCard(c);
            return;
        }
        if (type == "lyrics")
        {
            lyricCard(c);
            return;
        }
        if(type=="note"){
            header(c,accent);
            auto body=tile.w.noteText.empty()?L"Click to write":noteDisplayText(tile.w.noteText);
            IDWriteTextLayout *layout=nullptr;float y=pad+23;
            // Where the text sits, in DIPs from the card's corner: the editor types in exactly this spot.
            tile.noteBody=D2D1::RectF(origin.x-logicalOrigin.x+pad,origin.y-logicalOrigin.y+y,
                                      origin.x-logicalOrigin.x+w-pad,origin.y-logicalOrigin.y+h-pad);
            // While it is being edited the editor shows the text, so the card leaves that spot empty.
            if(noteEditingId==tile.w.id)return;
            if(w>2*pad && h>y+pad && SUCCEEDED(dw->CreateTextLayout(body.data(),UINT32(body.size()),font(theme.font,14,false),w-2*pad,h-y-pad,&layout))){
                DWRITE_TRIMMING plain{DWRITE_TRIMMING_GRANULARITY_NONE,0,0};layout->SetTrimming(&plain,nullptr);
                layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
                ink(theme.text);r->DrawTextLayout(point(pad,y),layout,brush,D2D1_DRAW_TEXT_OPTIONS_CLIP);layout->Release();
            }return;
        }
        if (type == "system")
        {
            system(c);
            return;
        }
        if (type == "cores")
        {
            coreGrid(c);
            return;
        }
        if (type == "gpu" && !sensors.gpu.empty())
        {
            gpu(c);
            return;
        }
        if (type == "storage" && tile.w.storageDrive == "all" && h >= 86 && shownDrives().size() > 1)
        {
            // One row per fixed drive: its free space, then a bar of the space in use.
            header(c, secondary);
            const auto &drives = shownDrives();
            const float top = cardCaptionShown(tile.w) ? pad + 24 : pad, bottom = h - pad;
            const float row = std::max(26.f, std::min(40.f, (bottom - top) / float(drives.size())));
            for (size_t i = 0; i < drives.size(); ++i)
            {
                const float y = top + row * float(i);
                if (y + 22 > bottom + .5f) break;
                const auto &d = drives[i];
                text(driveName(d) + L"  " + bytes(d.free) + L" free of " + bytes(d.total), pad, y, w - pad, y + 16, 12, theme.text);
                meter(pad, y + 18, w - pad, 4, d.total > 0 ? 1 - d.free / d.total : 0, secondary);
            }
            return;
        }
        bool media = type == "nowPlaying";
        unsigned color = type == "memory" || type == "battery" || type == "batteryRate" || type == "network" ? secondary : accent;
        header(c, color);
        const bool caption = cardCaptionShown(tile.w);
        float top = caption ? pad + 22 : pad + 2, bottom = h - pad;
        if(type=="network" && tile.w.networkValue=="both" && h>=84){
            const float middle=(top+bottom)/2;
            const float size=std::clamp((bottom-top)*.34f,12.f,26.f);
            fitted(c.main,pad,top,w-pad,middle,size,theme.text,true);
            fitted(c.sub,pad,middle,w-pad,bottom,size,theme.text,true);
            return;
        }
        bool hasSub = !c.sub.empty() && h >= 84;
        bool graphSpace = type == "cpu" && tile.w.cpuChart=="history" && h > 100 && sensors.history.size() > 1;
        bool showMeter = std::isfinite(c.fraction) && h >= 86 && (type!="cpu" || tile.w.cpuChart!="none");
        float bar = graphSpace ? std::min(32.f, h * .21f) : (showMeter ? 8.f : 0);
        float mainEnd =
            std::max(top + 10, std::min(top + (media ? 39.f : 49.f), bottom - bar - (hasSub ? 18 : 0)));
        if (h < 66)
        {
            top = caption ? 21 : std::max(3.f, pad * .5f) + 2;
            mainEnd = h - 3;
        }
        const float mainSize=std::clamp((mainEnd-top)*.78f,12.f,media?24.f:34.f);
        if(type=="date" || (type=="network" && tile.w.networkValue=="both")){
            const auto value=type=="network" && !hasSub?compactValue(tile.w,c):c.main;
            fitted(value,pad,top-2,w-pad,mainEnd,mainSize,theme.text,true);
        }else text(c.main,pad,top-2,w-pad,mainEnd,mainSize,theme.text,true);
        if (hasSub)
            text(c.sub, pad, mainEnd, w - pad, std::min(bottom - bar, mainEnd + 22), 13, theme.muted);
        if (graphSpace)
            graph(sensors.history, pad, bottom - bar + 2, w - pad, bottom, color);
        else if (showMeter)
            meter(pad, bottom - 4, w - pad, 4, c.fraction, color);
    }
};
