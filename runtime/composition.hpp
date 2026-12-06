#pragma once
#include "platform.hpp"
#include <d3d11.h>
#include <dxgi1_6.h>
#include <dcomp.h>

// The DWM retains each tile's swap chain and its independently animated highlight.
// Supports cross-adapter rendering on the discrete GPU while Windows desktop runs on the iGPU,
// and cleanly releases/transfers onto the iGPU when unplugged or when the dGPU disconnects.
inline bool sameAdapterLuid(const LUID &a, const LUID &b)
{
    return a.LowPart == b.LowPart && a.HighPart == b.HighPart;
}

struct GpuAdapterProbe
{
    LUID minPowerLuid{}, highPerfLuid{};
    std::wstring minPowerName, highPerfName;
    bool haveMinPower = false, haveHighPerf = false, haveDistinctDiscrete = false;
};

inline GpuAdapterProbe probeGpuAdapters()
{
    GpuAdapterProbe out;
    IDXGIFactory6 *f6 = nullptr;
    IDXGIFactory1 *f1 = nullptr;
    LUID prefMinLuid{}, prefHighLuid{};
    std::wstring prefMinName, prefHighName;
    bool havePrefMin = false, havePrefHigh = false;
    if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory6), reinterpret_cast<void **>(&f6))) && f6)
    {
        auto queryPref = [&](DXGI_GPU_PREFERENCE pref, LUID &luid, std::wstring &name, bool &have) {
            for (UINT i = 0; i < 8; ++i)
            {
                IDXGIAdapter1 *a = nullptr;
                if (FAILED(f6->EnumAdapterByGpuPreference(i, pref, __uuidof(IDXGIAdapter1), reinterpret_cast<void **>(&a))) || !a)
                    break;
                DXGI_ADAPTER_DESC1 d{};
                const bool ok = SUCCEEDED(a->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE);
                release(a);
                if (ok)
                {
                    luid = d.AdapterLuid;
                    name = d.Description;
                    have = true;
                    break;
                }
            }
        };
        queryPref(DXGI_GPU_PREFERENCE_MINIMUM_POWER, prefMinLuid, prefMinName, havePrefMin);
        queryPref(DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, prefHighLuid, prefHighName, havePrefHigh);
        f1 = f6;
    }
    else
    {
        CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(&f1));
    }

    struct Candidate
    {
        LUID luid{};
        std::wstring name;
        SIZE_T dedicatedVram = 0;
    };
    std::vector<Candidate> hw;
    if (f1)
    {
        for (UINT i = 0; i < 16; ++i)
        {
            IDXGIAdapter1 *a = nullptr;
            if (f1->EnumAdapters1(i, &a) == DXGI_ERROR_NOT_FOUND || !a)
                break;
            DXGI_ADAPTER_DESC1 d{};
            const bool ok = SUCCEEDED(a->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE);
            release(a);
            if (!ok)
                continue;
            hw.push_back({d.AdapterLuid, d.Description, d.DedicatedVideoMemory});
        }
    }
    release(f1); // releases f6 when f1 == f6

    if (hw.size() == 1)
    {
        out.minPowerLuid = out.highPerfLuid = hw[0].luid;
        out.minPowerName = out.highPerfName = hw[0].name;
        out.haveMinPower = out.haveHighPerf = true;
        out.haveDistinctDiscrete = false;
        return out;
    }

    if (hw.size() >= 2)
    {
        auto findByLuid = [&](const LUID &target) -> const Candidate * {
            for (const auto &c : hw)
                if (sameAdapterLuid(c.luid, target))
                    return &c;
            return nullptr;
        };
        const Candidate *minCand = havePrefMin ? findByLuid(prefMinLuid) : nullptr;
        const Candidate *highCand = havePrefHigh ? findByLuid(prefHighLuid) : nullptr;
        if (minCand && highCand && !sameAdapterLuid(minCand->luid, highCand->luid))
        {
            out.minPowerLuid = minCand->luid;
            out.minPowerName = minCand->name;
            out.highPerfLuid = highCand->luid;
            out.highPerfName = highCand->name;
        }
        else
        {
            // UserGpuPreferences poisoning (both preferences return identical LUID) or no DXGI 1.6:
            // rank hardware adapters by DedicatedVideoMemory.
            minCand = &hw[0];
            highCand = &hw[0];
            for (size_t k = 1; k < hw.size(); ++k)
            {
                if (hw[k].dedicatedVram < minCand->dedicatedVram)
                    minCand = &hw[k];
                if (hw[k].dedicatedVram >= highCand->dedicatedVram)
                    highCand = &hw[k];
            }
            out.minPowerLuid = minCand->luid;
            out.minPowerName = minCand->name;
            out.highPerfLuid = highCand->luid;
            out.highPerfName = highCand->name;
        }
        out.haveMinPower = true;
        out.haveHighPerf = true;
        out.haveDistinctDiscrete = !sameAdapterLuid(out.highPerfLuid, out.minPowerLuid);
        return out;
    }

    if (havePrefMin)
    {
        out.minPowerLuid = prefMinLuid;
        out.minPowerName = prefMinName;
        out.haveMinPower = true;
    }
    if (havePrefHigh)
    {
        out.highPerfLuid = prefHighLuid;
        out.highPerfName = prefHighName;
        out.haveHighPerf = true;
    }
    out.haveDistinctDiscrete = out.haveMinPower && out.haveHighPerf && !sameAdapterLuid(out.highPerfLuid, out.minPowerLuid);
    return out;
}

inline bool canOpenAdapterLuid(const LUID &target)
{
    IDXGIFactory4 *f4 = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory4), reinterpret_cast<void **>(&f4))) || !f4)
        return false;
    IDXGIAdapter1 *adapter = nullptr;
    HRESULT hr = f4->EnumAdapterByLuid(target, __uuidof(IDXGIAdapter1), reinterpret_cast<void **>(&adapter));
    release(f4);
    if (FAILED(hr) || !adapter)
        return false;
    ID3D11Device *testDev = nullptr;
    hr = D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                           nullptr, 0, D3D11_SDK_VERSION, &testDev, nullptr, nullptr);
    release(testDev);
    release(adapter);
    return SUCCEEDED(hr);
}

struct Compositor
{
    ID3D11Device *device = nullptr;
    IDXGIFactory2 *factory = nullptr;
    IDCompositionDevice *comp = nullptr;
    IDCompositionSurface *highlight = nullptr;
    std::wstring adapterName;
    LUID adapterLuid{};
    bool isDiscrete = false;
    bool preferDiscrete = true;
    bool forceIgpuFallback = false;
    bool tried = false;

    std::string effectiveGpuTag() const
    {
        return (preferDiscrete && !forceIgpuFallback) ? "dgpu" : "igpu";
    }

    bool healthy() const
    {
        if (!device || !factory || !comp)
            return false;
        return device->GetDeviceRemovedReason() == S_OK;
    }

    bool wantsSwitch(bool wantDiscretePref) const
    {
        if (!tried || !device)
            return false;
        if (!healthy())
            return true;
        const bool allowDiscrete = wantDiscretePref && !forceIgpuFallback;
        const auto probe = probeGpuAdapters();
        if (isDiscrete && (!allowDiscrete || !probe.haveDistinctDiscrete))
            return true;
        if (!isDiscrete && allowDiscrete && probe.haveDistinctDiscrete &&
            !sameAdapterLuid(adapterLuid, probe.highPerfLuid) && canOpenAdapterLuid(probe.highPerfLuid))
            return true;
        return false;
    }

    bool init(ID2D1Factory *d2)
    {
        if (tried)
            return comp && factory;
        tried = true;
        adapterLuid = {};
        isDiscrete = false;
        const auto probe = probeGpuAdapters();
        const bool tryDiscrete = preferDiscrete && !forceIgpuFallback && probe.haveDistinctDiscrete;

        auto createOnLuid = [&](const LUID &luid) -> HRESULT {
            IDXGIFactory4 *f4 = nullptr;
            if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory4), reinterpret_cast<void **>(&f4))) || !f4)
                return E_FAIL;
            IDXGIAdapter1 *chosen = nullptr;
            HRESULT hr = f4->EnumAdapterByLuid(luid, __uuidof(IDXGIAdapter1), reinterpret_cast<void **>(&chosen));
            release(f4);
            if (FAILED(hr) || !chosen)
                return E_FAIL;
            hr = D3D11CreateDevice(chosen, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                   nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, nullptr);
            release(chosen);
            return hr;
        };

        HRESULT created = E_FAIL;
        if (tryDiscrete)
            created = createOnLuid(probe.highPerfLuid);
        if (FAILED(created) && probe.haveMinPower)
            created = createOnLuid(probe.minPowerLuid);
        if (FAILED(created))
            created = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, nullptr);
        if (FAILED(created))
            return false;
        IDXGIDevice *dx = nullptr;
        IDXGIAdapter *a = nullptr;
        if (SUCCEEDED(device->QueryInterface(__uuidof(IDXGIDevice), (void **)&dx)))
        {
            if (SUCCEEDED(dx->GetAdapter(&a))) {
                DXGI_ADAPTER_DESC info{};
                if (SUCCEEDED(a->GetDesc(&info))) {
                    adapterName = info.Description;
                    adapterLuid = info.AdapterLuid;
                    isDiscrete = probe.haveDistinctDiscrete && sameAdapterLuid(adapterLuid, probe.highPerfLuid);
                }
                a->GetParent(__uuidof(IDXGIFactory2), (void **)&factory);
            }
            DCompositionCreateDevice(dx, __uuidof(IDCompositionDevice), (void **)&comp);
        }
        release(a);
        release(dx);
        if (comp && SUCCEEDED(comp->CreateSurface(1, 1, DXGI_FORMAT_B8G8R8A8_UNORM,
                                                  DXGI_ALPHA_MODE_PREMULTIPLIED, &highlight)))
        {
            IDXGISurface *s = nullptr;
            POINT offset{};
            if (SUCCEEDED(highlight->BeginDraw(nullptr, __uuidof(IDXGISurface), (void **)&s, &offset)))
            {
                ID2D1RenderTarget *r = nullptr;
                auto prop = D2D1::RenderTargetProperties(
                    D2D1_RENDER_TARGET_TYPE_DEFAULT,
                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
                if (SUCCEEDED(d2->CreateDxgiSurfaceRenderTarget(s, &prop, &r)))
                {
                    r->BeginDraw();
                    r->PushAxisAlignedClip(D2D1::RectF(float(offset.x), float(offset.y), float(offset.x + 1),
                                                       float(offset.y + 1)),
                                           D2D1_ANTIALIAS_MODE_ALIASED);
                    r->Clear(D2D1::ColorF(1.f, 1.f, 1.f, 1.f));
                    r->PopAxisAlignedClip();
                    r->EndDraw();
                    r->Release();
                }
                s->Release();
                highlight->EndDraw();
            }
        }
        return factory && comp;
    }
    void close()
    {
        release(highlight);
        release(comp);
        release(factory);
        release(device);
        adapterLuid = {};
        isDiscrete = false;
        tried = false;
    }
};
struct Layer
{
    IDXGISwapChain1 *chain = nullptr;
    IDCompositionTarget *host = nullptr;
    IDCompositionVisual *base = nullptr, *overlay = nullptr;
    IDCompositionEffectGroup *effect = nullptr;
    IDCompositionEffectGroup *liftEffect = nullptr; // whole-tile opacity while it is dragged
    bool failed = false;
    void close()
    {
        release(liftEffect);
        release(effect);
        release(overlay);
        release(base);
        release(host);
        release(chain);
    }
    ~Layer()
    {
        close();
    }
    HRESULT bindBuffer(ID2D1Factory *d2,unsigned dpi,ID2D1RenderTarget **out)
    {
        IDXGISurface *s = nullptr;
        HRESULT hr = chain->GetBuffer(0, __uuidof(IDXGISurface), (void **)&s);
        if (FAILED(hr)) return hr;
        auto properties = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                         D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),
                         float(dpi),float(dpi));
        hr=d2->CreateDxgiSurfaceRenderTarget(s,&properties,out);
        release(s);
        return hr;
    }
    HRESULT shapeOverlay(Compositor &c,unsigned width,unsigned height,unsigned dpi,int radiusDip)
    {
        auto mat = D2D1::Matrix3x2F::Scale(float(width), float(height));
        // The hover surface is a single pixel stretched over the tile. Clip in its local coordinates.
        IDCompositionRectangleClip *clip = nullptr;
        HRESULT highlightResult = S_OK;
        const float outerRadius = std::min(radiusDip * (dpi / 96.f), .5f * std::min(width, height));
        // Keep the highlight inside the stroke (at most 2 DIP) so it can never tint pixels
        // beyond the antialiased outline or the window region at the corners.
        const float stroke = std::min(std::ceil(2.f * dpi / 96.f), .25f * std::min(width, height));
        const float radiusPixels = std::max(0.f, outerRadius - stroke);
        if (outerRadius > 0)
        {
            float x = radiusPixels / width, y = radiusPixels / height;
            const float left = stroke / width, top = stroke / height;
            highlightResult = c.comp->CreateRectangleClip(&clip);
            if (SUCCEEDED(highlightResult))
            {
                if (FAILED(clip->SetLeft(left)) || FAILED(clip->SetTop(top)) ||
                    FAILED(clip->SetRight(1.f - left)) || FAILED(clip->SetBottom(1.f - top)) ||
                    FAILED(clip->SetTopLeftRadiusX(x)) || FAILED(clip->SetTopLeftRadiusY(y)) ||
                    FAILED(clip->SetTopRightRadiusX(x)) || FAILED(clip->SetTopRightRadiusY(y)) ||
                    FAILED(clip->SetBottomLeftRadiusX(x)) || FAILED(clip->SetBottomLeftRadiusY(y)) ||
                    FAILED(clip->SetBottomRightRadiusX(x)) || FAILED(clip->SetBottomRightRadiusY(y)))
                    highlightResult = E_FAIL;
                else
                    highlightResult = overlay->SetClip(clip);
                release(clip);
            }
        }
        else
            highlightResult = overlay->SetClip(static_cast<IDCompositionClip *>(nullptr));
        return FAILED(highlightResult) ? highlightResult : overlay->SetTransform(mat);
    }
    HRESULT resize(Compositor &c, ID2D1Factory *d2,unsigned width,unsigned height,unsigned dpi,
                   int radiusDip,ID2D1RenderTarget **out)
    {
        HRESULT hr=chain->ResizeBuffers(0,width,height,DXGI_FORMAT_UNKNOWN,0);
        if (SUCCEEDED(hr)) hr=bindBuffer(d2,dpi,out);
        if (SUCCEEDED(hr) && overlay)
        {
            hr=shapeOverlay(c,width,height,dpi,radiusDip);
            if (SUCCEEDED(hr)) hr=c.comp->Commit();
        }
        return hr;
    }
    HRESULT create(Compositor &c, ID2D1Factory *d2, HWND hwnd, unsigned width, unsigned height, unsigned dpi,
                   int radiusDip, ID2D1RenderTarget **out, bool roundedOverlay = true)
    {
        if (failed || !c.init(d2))
            return E_FAIL;
        failed = true;
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = width;
        desc.Height = height;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        HRESULT hr = c.factory->CreateSwapChainForComposition(c.device, &desc, nullptr, &chain);
        if (FAILED(hr))
            return hr;
        if (FAILED(hr = c.comp->CreateTargetForHwnd(hwnd, TRUE, &host)) ||
            FAILED(hr = c.comp->CreateVisual(&base)) || FAILED(hr = base->SetContent(chain)) ||
            FAILED(hr = host->SetRoot(base)))
        {
            close();
            return hr;
        }
        hr = bindBuffer(d2,dpi,out);
        if (FAILED(hr))
        {
            close();
            return hr;
        }
        if (roundedOverlay && c.highlight && SUCCEEDED(c.comp->CreateVisual(&overlay)) &&
            SUCCEEDED(c.comp->CreateEffectGroup(&effect)))
        {
            if (FAILED(shapeOverlay(c,width,height,dpi,radiusDip)) ||
                FAILED(overlay->SetContent(c.highlight)) || FAILED(effect->SetOpacity(0.f)) ||
                FAILED(overlay->SetEffect(effect)) || FAILED(base->AddVisual(overlay, TRUE, nullptr)))
            {
                release(effect);
                release(overlay);
            }
        }
        c.comp->Commit();
        failed = false;
        return S_OK;
    }
    // Drag feedback: the picked-up tile eases to a slightly see-through "lifted" state and back.
    // Returns false without a composition surface (the caller then uses the layered alpha).
    bool lift(Compositor &c, bool on, bool animate, float liftedOpacity = .86f)
    {
        if (!base || !c.comp)
            return false;
        if (!liftEffect)
        {
            if (FAILED(c.comp->CreateEffectGroup(&liftEffect)))
                return false;
            if (FAILED(base->SetEffect(liftEffect)))
            {
                release(liftEffect);
                return false;
            }
        }
        const float from = on ? 1.f : liftedOpacity, to = on ? liftedOpacity : 1.f;
        IDCompositionAnimation *a = nullptr;
        bool ok = false;
        if (animate && SUCCEEDED(c.comp->CreateAnimation(&a)))
        {
            a->AddCubic(0, from, (to - from) / .12f, 0, 0);
            a->End(.12, to);
            ok = SUCCEEDED(liftEffect->SetOpacity(a));
            release(a);
        }
        if (!ok)
            ok = SUCCEEDED(liftEffect->SetOpacity(to));
        c.comp->Commit();
        return ok;
    }
    // Whole-tile opacity from `from` to `to` over `seconds` with a cubic ease-out, run by DWM itself
    // (no frames from the UI thread). Used to fade tiles in and out when a profile is applied in
    // place. seconds <= 0 sets `to` at once. Shares the lift effect, so a drop afterwards resets it.
    bool opacity(Compositor &c, float from, float to, float seconds)
    {
        if (!base || !c.comp)
            return false;
        if (!liftEffect)
        {
            if (FAILED(c.comp->CreateEffectGroup(&liftEffect)))
                return false;
            if (FAILED(base->SetEffect(liftEffect)))
            {
                release(liftEffect);
                return false;
            }
        }
        IDCompositionAnimation *a = nullptr;
        bool ok = false;
        if (seconds > 0 && SUCCEEDED(c.comp->CreateAnimation(&a)))
        {
            // v(t) = from + D(1-(1-t/T)^3) = from + 3D/T t - 3D/T^2 t^2 + D/T^3 t^3
            const float d = to - from, t = seconds;
            a->AddCubic(0, from, 3 * d / t, -3 * d / (t * t), d / (t * t * t));
            a->End(t, to);
            ok = SUCCEEDED(liftEffect->SetOpacity(a));
            release(a);
        }
        if (!ok)
            ok = SUCCEEDED(liftEffect->SetOpacity(to));
        c.comp->Commit();
        return ok;
    }
    // strength scales the stock 8.5% hover tint (the profile's highlight opacity).
    bool fade(Compositor &c, float from, float to, bool animate, float strength = 1.f)
    {
        if (!effect)
            return false;
        IDCompositionAnimation *a = nullptr;
        bool ok = false;
        const float tint = std::clamp(.085f * strength, 0.f, 1.f);
        if (animate && SUCCEEDED(c.comp->CreateAnimation(&a)))
        {
            float end = to * tint, begin = from * tint;
            a->AddCubic(0, begin, (end - begin) / .09f, 0, 0);
            a->End(.09, end);
            ok = SUCCEEDED(effect->SetOpacity(a));
            release(a);
        }
        if (!ok)
            ok = SUCCEEDED(effect->SetOpacity(to * tint));
        c.comp->Commit();
        return ok;
    }
};
