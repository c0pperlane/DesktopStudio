#pragma once
// The fold effect: the built-in panel's desktop is captured and drawn as a plane hinged at the bottom edge that
// swings shut in perspective, blurring (depth of field) and darkening as it closes. A click-through, topmost
// overlay that is excluded from capture shows it, so the capture never sees the overlay itself.
#include <windows.h>
#include <d3d11.h>
#include <d3dcommon.h>
#include <dxgi1_6.h>
#include <dcomp.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <cmath>
#include <string>
#include <vector>

namespace lidfold
{
using Microsoft::WRL::ComPtr;

inline void note(std::vector<std::string> *log, const std::string &s)
{
    if (log)
        log->push_back(s);
}
inline std::string hex(HRESULT hr)
{
    char b[16];
    snprintf(b, sizeof b, "0x%08lx", (unsigned long)hr);
    return b;
}

// ---- Which display is the laptop's own panel? ------------------------------------------------------------------

struct Panel
{
    ComPtr<IDXGIAdapter1> adapter;
    ComPtr<IDXGIOutput> output;
    std::wstring device;
    RECT rect{};
    int rotation = 0; // 0..3 quarter turns of the desktop relative to the panel's scan-out
    bool internal = false;
    std::string describe() const
    {
        char b[256];
        snprintf(b, sizeof b, "%ls %ldx%ld at %ld,%ld rotation %d (%s)", device.c_str(), rect.right - rect.left,
                 rect.bottom - rect.top, rect.left, rect.top, rotation * 90,
                 internal ? "built-in panel" : "primary display, no built-in panel reported");
        return b;
    }
};

inline bool isInternalTechnology(DISPLAYCONFIG_VIDEO_OUTPUT_TECHNOLOGY tech)
{
    return tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL ||
           tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED ||
           tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EMBEDDED ||
           tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_LVDS;
}

inline bool canFoldPanel(const Panel &panel, double progress)
{
    return panel.internal && progress > 0.001 &&
           panel.rect.right > panel.rect.left && panel.rect.bottom > panel.rect.top;
}

inline std::vector<std::wstring> internalDisplays()
{
    std::vector<std::wstring> names;
    UINT32 np = 0, nm = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) != ERROR_SUCCESS)
        return names;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(np);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(nm);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, paths.data(), &nm, modes.data(), nullptr) != ERROR_SUCCESS)
        return names;
    for (UINT32 i = 0; i < np; i++)
    {
        if (!isInternalTechnology(paths[i].targetInfo.outputTechnology))
            continue;
        DISPLAYCONFIG_SOURCE_DEVICE_NAME src{};
        src.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        src.header.size = sizeof src;
        src.header.adapterId = paths[i].sourceInfo.adapterId;
        src.header.id = paths[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&src.header) == ERROR_SUCCESS)
            names.push_back(src.viewGdiDeviceName);
    }
    return names;
}

inline bool findPanel(Panel &out, std::vector<std::string> *log = nullptr)
{
    out = Panel{};
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
        return false;
    auto internal = internalDisplays();
    if (internal.empty())
        return false;
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT a = 0; factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; a++, adapter.Reset())
    {
        ComPtr<IDXGIOutput> output;
        for (UINT o = 0; adapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND; o++, output.Reset())
        {
            DXGI_OUTPUT_DESC d{};
            if (FAILED(output->GetDesc(&d)) || !d.AttachedToDesktop)
                continue;
            bool isInternal = false;
            for (auto &n : internal)
                isInternal |= _wcsicmp(n.c_str(), d.DeviceName) == 0;
            if (isInternal)
            {
                out.adapter = adapter;
                out.output = output;
                out.device = d.DeviceName;
                out.rect = d.DesktopCoordinates;
                out.internal = true;
                switch (d.Rotation)
                {
                case DXGI_MODE_ROTATION_ROTATE90: out.rotation = 1; break;
                case DXGI_MODE_ROTATION_ROTATE180: out.rotation = 2; break;
                case DXGI_MODE_ROTATION_ROTATE270: out.rotation = 3; break;
                default: out.rotation = 0;
                }
                note(log, "display: " + std::string(out.describe()));
                return true;
            }
        }
    }
    return false;
}

// ---- Shaders ---------------------------------------------------------------------------------------------------

// Modelled on the iPhone Duo fold transition: the screen is a sheet of frosted glass hinged along the bottom edge
// that tips toward you. Every pixel casts a ray from the eye onto that tilted sheet and reads the desktop where
// it lands, so the desktop keeps its proportions and still fills the screen. Blur is zero at the hinge and rises
// steeply toward the free edge; as the lid nears closed it reaches the hinge too, and the screen reads as covered.
static const char ShaderSource[] = R"(
cbuffer Frame : register(b0)
{
    float lodMax;   // blur at the free edge, in levels of the source's mip chain
    float falloff;  // exponent over distance from the hinge: 3 keeps the hinge sharp, lower spreads the blur
    float dimEdge;  // extra darkening toward the free edge
    float dimAll;   // darkening everywhere
    float2 texel;   // 1 / source size
    float rotation; // quarter turns between the desktop and the captured surface
    float frost;    // milky lift of frosted glass, 0..1
    float cosA;     // tilt of the sheet toward the viewer
    float sinA;
    float eye;      // eye distance in half screen heights
    float zoom;     // >= 1, keeps the tilted sheet covering the whole screen
    float fade;     // overall opacity, output is premultiplied
    float base;     // share of lodMax applied everywhere, hinge included
    float2 pad;
};
Texture2D desk : register(t0);
SamplerState trilinear : register(s0);
struct V { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
V vs(float4 pos : POSITION, float2 uv : TEXCOORD0) { V o; o.pos = pos; o.uv = uv; return o; }
float2 orient(float2 uv)
{
    if (rotation > 2.5) return float2(1 - uv.y, uv.x);
    if (rotation > 1.5) return float2(1 - uv.x, 1 - uv.y);
    if (rotation > 0.5) return float2(uv.y, 1 - uv.x);
    return uv;
}
float3 blurred(float2 t, float lod)
{
    float2 o = texel * exp2(lod) * 0.75 * saturate(lod); // no softening at all where lod is 0
    float3 c = desk.SampleLevel(trilinear, t, lod).rgb * 0.25;
    c += (desk.SampleLevel(trilinear, t + float2( o.x, 0), lod).rgb + desk.SampleLevel(trilinear, t + float2(-o.x, 0), lod).rgb +
          desk.SampleLevel(trilinear, t + float2(0,  o.y), lod).rgb + desk.SampleLevel(trilinear, t + float2(0, -o.y), lod).rgb) * 0.125;
    c += (desk.SampleLevel(trilinear, t + o, lod).rgb + desk.SampleLevel(trilinear, t - o, lod).rgb +
          desk.SampleLevel(trilinear, t + float2(o.x, -o.y), lod).rgb + desk.SampleLevel(trilinear, t + float2(-o.x, o.y), lod).rgb) * 0.0625;
    return c;
}
float4 sheet(V i) : SV_Target
{
    // Screen point in NDC, zoomed about the hinge's centre (0, -1).
    float x = (i.uv.x * 2 - 1) / zoom;
    float y = -1 + (2 - i.uv.y * 2) / zoom;
    // Ray (x, y, eye) against the sheet through the hinge (0, -1, eye) tilted toward the eye.
    float v = (y + 1) / (cosA + y * sinA / eye); // distance up the sheet from the hinge, 0..2
    float t = 1 - v * sinA / eye;
    float2 src = float2((x * t + 1) * 0.5, 1 - v * 0.5);
    float d = saturate(v * 0.5);
    float lod = lodMax * (base + (1 - base) * pow(d, falloff));
    float3 c = blurred(orient(saturate(src)), lod);
    // Frosted glass: the more it blurs, the milkier and less saturated it gets.
    float k = frost * saturate(lod / 5);
    float grey = dot(c, float3(0.299, 0.587, 0.114));
    c = lerp(c, grey.xxx * 0.8 + 0.14, k * 0.4);
    c *= (1 - dimAll) * (1 - dimEdge * d);
    return float4(c, 1) * fade;
}
)";

using D3DCompileFn = HRESULT(WINAPI *)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO *, ID3DInclude *, LPCSTR,
                                       LPCSTR, UINT, UINT, ID3DBlob **, ID3DBlob **);

inline D3DCompileFn compiler()
{
    static D3DCompileFn fn = [] {
        const wchar_t *names[] = {L"d3dcompiler_47.dll", L"d3dcompiler_46.dll", L"d3dcompiler_43.dll"};
        for (auto n : names)
            if (HMODULE m = LoadLibraryExW(n, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
                if (auto f = reinterpret_cast<D3DCompileFn>(GetProcAddress(m, "D3DCompile")))
                    return f;
        return D3DCompileFn(nullptr);
    }();
    return fn;
}

struct FoldParams
{
    double progress = 0; // 0 open .. 1 folded
    double blur = 1.0;   // strength multiplier from lidfold.json
    bool opaque = false; // offline renders: ignore the fade-in so the PNG has no transparency
};

class Renderer
{
public:
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    std::string adapterName;
    LUID adapterLuid{};
    bool warp = false;
    UINT sourceWidth = 0, sourceHeight = 0;
    DXGI_FORMAT sourceFormat = DXGI_FORMAT_UNKNOWN;
    bool hasSource = false;
    int rotation = 0;

    void close()
    {
        sourceView.Reset();
        source.Reset();
        raster.Reset();
        sampler.Reset();
        constants.Reset();
        vertices.Reset();
        layout.Reset();
        sheet.Reset();
        vs.Reset();
        if (context)
        {
            context->ClearState();
            context->Flush();
        }
        context.Reset();
        device.Reset();
        adapterName.clear();
        adapterLuid = {};
        warp = false;
        sourceWidth = sourceHeight = 0;
        sourceFormat = DXGI_FORMAT_UNKNOWN;
        hasSource = false;
    }

    bool deviceLost() const
    {
        return !device || device->GetDeviceRemovedReason() != S_OK;
    }

    bool init(IDXGIAdapter1 *adapter, std::vector<std::string> *log = nullptr, bool allowWarp = true)
    {
        close();
        const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                            D3D_FEATURE_LEVEL_10_0};
        HRESULT hr = E_FAIL;
        if (adapter)
            hr = D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                                   4, D3D11_SDK_VERSION, &device, nullptr, &context);
        if (FAILED(hr))
        {
            // Prefer power-saving integrated GPU so LidFold never holds the discrete GPU awake on hybrid laptops.
            ComPtr<IDXGIFactory6> f6;
            ComPtr<IDXGIAdapter1> minPower;
            if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&f6))) && f6 &&
                SUCCEEDED(f6->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_MINIMUM_POWER, IID_PPV_ARGS(&minPower))) &&
                minPower)
            {
                DXGI_ADAPTER_DESC1 md{};
                if (SUCCEEDED(minPower->GetDesc1(&md)) && !(md.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
                    hr = D3D11CreateDevice(minPower.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                                           D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 4, D3D11_SDK_VERSION, &device,
                                           nullptr, &context);
            }
        }
        if (FAILED(hr))
            hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                   levels, 4, D3D11_SDK_VERSION, &device, nullptr, &context);
        if (FAILED(hr) && allowWarp)
        {
            hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                                   4, D3D11_SDK_VERSION, &device, nullptr, &context);
            warp = SUCCEEDED(hr);
        }
        if (FAILED(hr))
        {
            note(log, "renderer: no Direct3D 11 device (" + hex(hr) + ")");
            return false;
        }
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> used;
        DXGI_ADAPTER_DESC ad{};
        if (SUCCEEDED(device.As(&dxgi)) && SUCCEEDED(dxgi->GetAdapter(&used)) && SUCCEEDED(used->GetDesc(&ad)))
        {
            char b[256];
            snprintf(b, sizeof b, "%ls", ad.Description);
            adapterName = b;
            adapterLuid = ad.AdapterLuid;
        }
        return build(log);
    }

    // Copy a captured GPU frame into the mip-mapped source.
    bool setSource(ID3D11Texture2D *frame)
    {
        D3D11_TEXTURE2D_DESC d{};
        frame->GetDesc(&d);
        if (!ensureSource(d.Width, d.Height, d.Format))
            return false;
        context->CopySubresourceRegion(source.Get(), 0, 0, 0, 0, frame, 0, nullptr);
        context->GenerateMips(sourceView.Get());
        return hasSource = true;
    }
    // Upload BGRA pixels (GDI capture fallback, synthetic test desktop).
    bool setSource(const void *bgra, UINT width, UINT height, UINT pitch)
    {
        if (!ensureSource(width, height, DXGI_FORMAT_B8G8R8A8_UNORM))
            return false;
        context->UpdateSubresource(source.Get(), 0, nullptr, bgra, pitch, 0);
        context->GenerateMips(sourceView.Get());
        return hasSource = true;
    }

    void draw(ID3D11RenderTargetView *target, UINT width, UINT height, const FoldParams &p)
    {
        const float clear[4] = {0, 0, 0, 0};
        context->ClearRenderTargetView(target, clear);
        if (!hasSource)
            return;
        double t = std::min(1.0, std::max(0.0, p.progress));
        // The sheet tips toward you by up to 34 degrees. Past that its top edge would drop far below the screen
        // edge; up to there, perspective keeps it near the top and a little zoom covers the rest.
        const double eye = 3.2, phi = t * 34.0 * 3.14159265358979 / 180.0;
        const double c = std::cos(phi), s = std::sin(phi);
        const double top = eye * (-1 + 2 * c) / (eye - 2 * s); // where the sheet's top edge lands, in NDC
        UINT maxLod = 0;
        for (UINT w = std::max(sourceWidth, sourceHeight); w > 1; w >>= 1)
            maxLod++;
        struct
        {
            float lodMax, falloff, dimEdge, dimAll, tx, ty, rotation, frost, cosA, sinA, eye, zoom, fade, base, pad[2];
        } frame{};
        // Blur at the free edge grows with the fold, to 2^8 = 256 px on a 1600 px tall panel (scaled to the panel's
        // real height). The falloff flattens from cubic toward linear, and a base level that only builds up late
        // carries the blur down to the hinge, so near the end the whole screen reads as covered.
        double lod = 8.0 * p.blur * std::pow(t, 0.7) + std::log2(sourceHeight / 1600.0);
        frame.lodMax = float(std::min<double>(maxLod - 1, std::max(0.0, lod)));
        frame.falloff = float(3.0 - 2.4 * t * t);
        frame.base = float(0.6 * std::pow(t, 2.5));
        frame.dimEdge = float(0.35 * t);
        frame.dimAll = float(0.4 * t * t);
        frame.frost = float(t);
        frame.tx = 1.f / float(sourceWidth);
        frame.ty = 1.f / float(sourceHeight);
        frame.rotation = float(rotation);
        frame.cosA = float(c);
        frame.sinA = float(s);
        frame.eye = float(eye);
        frame.zoom = float(std::max(1.0, 2.0 / (top + 1)));
        frame.fade = p.opaque ? 1.f : float(std::min(1.0, t / 0.04));
        context->UpdateSubresource(constants.Get(), 0, nullptr, &frame, 0, 0);

        D3D11_VIEWPORT vp{0, 0, float(width), float(height), 0, 1};
        UINT stride = 24, offset = 0;
        context->RSSetViewports(1, &vp);
        context->RSSetState(raster.Get());
        context->OMSetRenderTargets(1, &target, nullptr);
        context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        context->IASetInputLayout(layout.Get());
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        context->IASetVertexBuffers(0, 1, vertices.GetAddressOf(), &stride, &offset);
        context->VSSetShader(vs.Get(), nullptr, 0);
        context->PSSetConstantBuffers(0, 1, constants.GetAddressOf());
        context->PSSetSamplers(0, 1, sampler.GetAddressOf());
        context->PSSetShaderResources(0, 1, sourceView.GetAddressOf());
        context->PSSetShader(sheet.Get(), nullptr, 0);
        context->Draw(4, 0);
        ID3D11ShaderResourceView *none = nullptr;
        context->PSSetShaderResources(0, 1, &none);
    }

    // Offline render into BGRA pixels (self-test and --render).
    bool renderToPixels(UINT width, UINT height, const FoldParams &p, std::vector<unsigned char> &out)
    {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = width;
        d.Height = height;
        d.MipLevels = d.ArraySize = 1;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> rt, staging;
        ComPtr<ID3D11RenderTargetView> view;
        if (FAILED(device->CreateTexture2D(&d, nullptr, &rt)) ||
            FAILED(device->CreateRenderTargetView(rt.Get(), nullptr, &view)))
            return false;
        draw(view.Get(), width, height, p);
        d.BindFlags = 0;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(device->CreateTexture2D(&d, nullptr, &staging)))
            return false;
        context->CopyResource(staging.Get(), rt.Get());
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m)))
            return false;
        out.resize(size_t(width) * height * 4);
        for (UINT y = 0; y < height; y++)
            memcpy(&out[size_t(y) * width * 4], static_cast<unsigned char *>(m.pData) + size_t(y) * m.RowPitch,
                   size_t(width) * 4);
        context->Unmap(staging.Get(), 0);
        return true;
    }

private:
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> sheet;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11Buffer> vertices, constants;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11Texture2D> source;
    ComPtr<ID3D11ShaderResourceView> sourceView;

    bool compile(const char *entry, const char *profile, ComPtr<ID3DBlob> &blob, std::vector<std::string> *log)
    {
        auto fn = compiler();
        if (!fn)
        {
            note(log, "renderer: no HLSL compiler (d3dcompiler_47.dll) on this system");
            return false;
        }
        ComPtr<ID3DBlob> errors;
        HRESULT hr = fn(ShaderSource, sizeof ShaderSource - 1, "lidfold", nullptr, nullptr, entry, profile,
                        1u << 15 /* optimization level 3 */, 0, &blob, &errors);
        if (FAILED(hr))
        {
            note(log, std::string("renderer: shader ") + entry + " failed: " +
                          (errors ? std::string(static_cast<const char *>(errors->GetBufferPointer()),
                                                errors->GetBufferSize())
                                  : hex(hr)));
            return false;
        }
        return true;
    }
    bool build(std::vector<std::string> *log)
    {
        ComPtr<ID3DBlob> bvs, bsheet;
        if (!compile("vs", "vs_4_0", bvs, log) || !compile("sheet", "ps_4_0", bsheet, log))
            return false;
        const D3D11_INPUT_ELEMENT_DESC input[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0}};
        // One full-screen quad; the pixel shader does the 3D by casting a ray per pixel.
        const float quad[4][6] = {{-1, 1, 0.5f, 1, 0, 0}, {1, 1, 0.5f, 1, 1, 0}, {-1, -1, 0.5f, 1, 0, 1},
                                  {1, -1, 0.5f, 1, 1, 1}};
        D3D11_BUFFER_DESC vb{};
        vb.ByteWidth = sizeof quad;
        vb.Usage = D3D11_USAGE_IMMUTABLE;
        vb.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA vbData{quad, 0, 0};
        D3D11_BUFFER_DESC cb{};
        cb.ByteWidth = 64;
        cb.Usage = D3D11_USAGE_DEFAULT;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        D3D11_RASTERIZER_DESC rd{};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.DepthClipEnable = TRUE;
        HRESULT hr;
        if (FAILED(hr = device->CreateVertexShader(bvs->GetBufferPointer(), bvs->GetBufferSize(), nullptr, &vs)) ||
            FAILED(hr = device->CreatePixelShader(bsheet->GetBufferPointer(), bsheet->GetBufferSize(), nullptr,
                                                  &sheet)) ||
            FAILED(hr = device->CreateInputLayout(input, 2, bvs->GetBufferPointer(), bvs->GetBufferSize(),
                                                  &layout)) ||
            FAILED(hr = device->CreateBuffer(&vb, &vbData, &vertices)) ||
            FAILED(hr = device->CreateBuffer(&cb, nullptr, &constants)) ||
            FAILED(hr = device->CreateSamplerState(&sd, &sampler)) ||
            FAILED(hr = device->CreateRasterizerState(&rd, &raster)))
        {
            note(log, "renderer: pipeline creation failed (" + hex(hr) + ")");
            return false;
        }
        return true;
    }
    bool ensureSource(UINT width, UINT height, DXGI_FORMAT format)
    {
        if (source && width == sourceWidth && height == sourceHeight && format == sourceFormat)
            return true;
        source.Reset();
        sourceView.Reset();
        hasSource = false;
        D3D11_TEXTURE2D_DESC d{};
        d.Width = width;
        d.Height = height;
        d.MipLevels = 0; // full chain: each level is one more step of blur
        d.ArraySize = 1;
        d.Format = format;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        d.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        if (FAILED(device->CreateTexture2D(&d, nullptr, &source)) ||
            FAILED(device->CreateShaderResourceView(source.Get(), nullptr, &sourceView)))
        {
            source.Reset();
            return false;
        }
        sourceWidth = width;
        sourceHeight = height;
        sourceFormat = format;
        return true;
    }
};

// ---- Capture: desktop duplication, then GDI, then a frozen snapshot -------------------------------------------

class Capture
{
public:
    enum Mode
    {
        None,
        Duplication,
        Gdi
    } mode = None;
    bool frozen = false; // the overlay couldn't be excluded from capture: grab once before showing it

    bool start(Renderer &r, Panel &panel, std::vector<std::string> *log = nullptr)
    {
        stop();
        r.rotation = panel.rotation;
        HRESULT hr = E_FAIL;
        if (panel.output && !r.warp)
        {
            ComPtr<IDXGIOutput5> o5;
            if (SUCCEEDED(panel.output.As(&o5)))
            {
                const DXGI_FORMAT formats[] = {DXGI_FORMAT_B8G8R8A8_UNORM};
                hr = o5->DuplicateOutput1(r.device.Get(), 0, 1, formats, &dup);
            }
            if (FAILED(hr))
            {
                ComPtr<IDXGIOutput1> o1;
                if (SUCCEEDED(panel.output.As(&o1)))
                    hr = o1->DuplicateOutput(r.device.Get(), &dup);
            }
        }
        if (SUCCEEDED(hr) && dup)
        {
            DXGI_OUTDUPL_DESC d{};
            dup->GetDesc(&d);
            // Duplication hands out the surface as scanned out; the shader turns it back upright.
            switch (d.Rotation)
            {
            case DXGI_MODE_ROTATION_ROTATE90: r.rotation = 1; break;
            case DXGI_MODE_ROTATION_ROTATE180: r.rotation = 2; break;
            case DXGI_MODE_ROTATION_ROTATE270: r.rotation = 3; break;
            default: r.rotation = 0;
            }
            mode = Duplication;
            return true;
        }
        note(log, "capture: desktop duplication unavailable (" + hex(hr) + "), using GDI");
        // GDI reads the desktop already upright.
        r.rotation = 0;
        rect = panel.rect;
        mode = Gdi;
        return true;
    }
    void stop()
    {
        if (dup && held)
            dup->ReleaseFrame();
        held = false;
        dup.Reset();
        mode = None;
    }
    // Refresh the renderer's source. Returns whether it holds a frame (new or the previous one).
    bool grab(Renderer &r, Panel &panel, UINT timeoutMs)
    {
        if (frozen && r.hasSource)
            return true;
        if (mode == Duplication)
        {
            if (held)
                dup->ReleaseFrame(), held = false;
            DXGI_OUTDUPL_FRAME_INFO info{};
            ComPtr<IDXGIResource> resource;
            HRESULT hr = dup->AcquireNextFrame(timeoutMs, &info, &resource);
            if (hr == DXGI_ERROR_WAIT_TIMEOUT)
                return r.hasSource;
            if (hr == DXGI_ERROR_ACCESS_LOST || hr == DXGI_ERROR_INVALID_CALL)
            {
                // Mode change, full-screen app or the secure desktop: rebuild, keep showing the last frame.
                start(r, panel);
                return r.hasSource;
            }
            if (FAILED(hr))
                return r.hasSource;
            held = true;
            ComPtr<ID3D11Texture2D> tex;
            if ((info.LastPresentTime.QuadPart || !r.hasSource) && SUCCEEDED(resource.As(&tex)))
                r.setSource(tex.Get());
            return r.hasSource;
        }
        if (mode == Gdi)
            return gdi(r);
        return r.hasSource;
    }

private:
    ComPtr<IDXGIOutputDuplication> dup;
    bool held = false;
    RECT rect{};
    std::vector<unsigned char> pixels;

    bool gdi(Renderer &r)
    {
        int w = rect.right - rect.left, h = rect.bottom - rect.top;
        if (w <= 0 || h <= 0)
            return r.hasSource;
        HDC screen = GetDC(nullptr), mem = CreateCompatibleDC(screen);
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof bi.bmiHeader;
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        void *bits = nullptr;
        HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        bool ok = false;
        if (bmp)
        {
            HGDIOBJ old = SelectObject(mem, bmp);
            ok = BitBlt(mem, 0, 0, w, h, screen, rect.left, rect.top, SRCCOPY | CAPTUREBLT) != FALSE;
            SelectObject(mem, old);
            if (ok)
            {
                auto *p = static_cast<unsigned char *>(bits);
                for (size_t i = 3; i < size_t(w) * h * 4; i += 4)
                    p[i] = 255;
                r.setSource(bits, UINT(w), UINT(h), UINT(w) * 4);
            }
            DeleteObject(bmp);
        }
        DeleteDC(mem);
        ReleaseDC(nullptr, screen);
        return r.hasSource;
    }
};

// ---- The overlay window ----------------------------------------------------------------------------------------

class Overlay
{
public:
    HWND hwnd = nullptr;
    bool visible = false, excluded = false;
    UINT width = 0, height = 0;

    bool attached() const { return chain != nullptr; }

    bool createWindow(const RECT &rc, WNDPROC proc, void *user, std::vector<std::string> *log = nullptr)
    {
        static const wchar_t cls[] = L"DesktopStudio.LidFold.Overlay";
        WNDCLASSEXW wc{sizeof wc};
        wc.lpfnWndProc = proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = cls;
        RegisterClassExW(&wc);
        width = UINT(std::max<LONG>(1, rc.right - rc.left));
        height = UINT(std::max<LONG>(1, rc.bottom - rc.top));
        // Layered + transparent: every click and scroll goes to the windows underneath.
        hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT |
                                   WS_EX_LAYERED | WS_EX_NOREDIRECTIONBITMAP,
                               cls, L"Desktop Studio lid fold", WS_POPUP, rc.left, rc.top, int(width), int(height),
                               nullptr, nullptr, wc.hInstance, user);
        if (!hwnd)
            return false;
        SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
        excluded = SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE) != FALSE;
        if (!excluded)
            note(log, "overlay: can't exclude itself from capture (needs Windows 10 2004+), frames freeze while folding");
        return true;
    }
    bool create(Renderer &r, const RECT &rc, WNDPROC proc, void *user, std::vector<std::string> *log = nullptr)
    {
        return createWindow(rc, proc, user, log) && attach(r, log);
    }
    void move(Renderer &r, const RECT &rc)
    {
        UINT w = UINT(rc.right - rc.left), h = UINT(rc.bottom - rc.top);
        SetWindowPos(hwnd, HWND_TOPMOST, rc.left, rc.top, int(w), int(h), SWP_NOACTIVATE);
        if ((w != width || h != height) && chain)
        {
            width = w, height = h;
            view.Reset();
            r.context->ClearState();
            r.context->Flush();
            chain->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0);
        }
    }
    void show(bool on)
    {
        if (on == visible)
            return;
        visible = on;
        if (on)
            SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        else
            ShowWindow(hwnd, SW_HIDE);
    }
    bool present(Renderer &r, const FoldParams &p)
    {
        if (!chain)
            return false;
        if (!view)
        {
            ComPtr<ID3D11Texture2D> buffer;
            if (FAILED(chain->GetBuffer(0, IID_PPV_ARGS(&buffer))) ||
                FAILED(r.device->CreateRenderTargetView(buffer.Get(), nullptr, &view)))
                return false;
        }
        r.draw(view.Get(), width, height, p);
        HRESULT hr = chain->Present(1, 0);
        view.Reset(); // flip model rotates buffers
        return SUCCEEDED(hr);
    }
    void detachDevice()
    {
        view.Reset();
        visual.Reset();
        target.Reset();
        dcomp.Reset();
        chain.Reset();
    }
    bool reattach(Renderer &r, const RECT &rc, std::vector<std::string> *log = nullptr)
    {
        detachDevice();
        width = UINT(rc.right - rc.left);
        height = UINT(rc.bottom - rc.top);
        if (hwnd)
            SetWindowPos(hwnd, HWND_TOPMOST, rc.left, rc.top, int(width), int(height), SWP_NOACTIVATE);
        return attach(r, log);
    }
    void destroy()
    {
        detachDevice();
        if (hwnd)
            DestroyWindow(hwnd);
        hwnd = nullptr;
    }

private:
    ComPtr<IDXGISwapChain1> chain;
    ComPtr<IDCompositionDevice> dcomp;
    ComPtr<IDCompositionTarget> target;
    ComPtr<IDCompositionVisual> visual;
    ComPtr<ID3D11RenderTargetView> view;

    bool attach(Renderer &r, std::vector<std::string> *log)
    {
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> factory;
        HRESULT hr;
        if (FAILED(hr = r.device.As(&dxgi)) || FAILED(hr = dxgi->GetAdapter(&adapter)) ||
            FAILED(hr = adapter->GetParent(IID_PPV_ARGS(&factory))))
        {
            note(log, "overlay: no DXGI factory (" + hex(hr) + ")");
            return false;
        }
        DXGI_SWAP_CHAIN_DESC1 d{};
        d.Width = width;
        d.Height = height;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        d.BufferCount = 2;
        d.Scaling = DXGI_SCALING_STRETCH;
        d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        d.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        if (FAILED(hr = factory->CreateSwapChainForComposition(r.device.Get(), &d, nullptr, &chain)) ||
            FAILED(hr = DCompositionCreateDevice(dxgi.Get(), IID_PPV_ARGS(&dcomp))) ||
            FAILED(hr = dcomp->CreateTargetForHwnd(hwnd, TRUE, &target)) ||
            FAILED(hr = dcomp->CreateVisual(&visual)) || FAILED(hr = visual->SetContent(chain.Get())) ||
            FAILED(hr = target->SetRoot(visual.Get())) || FAILED(hr = dcomp->Commit()))
        {
            note(log, "overlay: composition setup failed (" + hex(hr) + ")");
            return false;
        }
        return true;
    }
};

// ---- PNG output and a synthetic desktop for tests ------------------------------------------------------------

inline bool savePng(const std::wstring &path, const std::vector<unsigned char> &bgra, UINT w, UINT h)
{
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    return SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
           SUCCEEDED(wic->CreateStream(&stream)) &&
           SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
           SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
           SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
           SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) &&
           SUCCEEDED(frame->SetSize(w, h)) && SUCCEEDED(frame->SetPixelFormat(&format)) &&
           SUCCEEDED(frame->WritePixels(h, w * 4, UINT(bgra.size()), const_cast<BYTE *>(bgra.data()))) &&
           SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
}

// A stand-in desktop: wallpaper gradient, a grid, two windows and a taskbar.
inline std::vector<unsigned char> syntheticDesktop(UINT w, UINT h)
{
    std::vector<unsigned char> px(size_t(w) * h * 4);
    auto put = [&](UINT x, UINT y, int r, int g, int b) {
        unsigned char *p = &px[(size_t(y) * w + x) * 4];
        p[0] = (unsigned char)b, p[1] = (unsigned char)g, p[2] = (unsigned char)r, p[3] = 255;
    };
    auto rect = [&](UINT x0, UINT y0, UINT x1, UINT y1, int r, int g, int b) {
        for (UINT y = y0; y < y1 && y < h; y++)
            for (UINT x = x0; x < x1 && x < w; x++)
                put(x, y, r, g, b);
    };
    for (UINT y = 0; y < h; y++)
        for (UINT x = 0; x < w; x++)
        {
            double fx = double(x) / w, fy = double(y) / h;
            int r = int(30 + 120 * fx), g = int(40 + 60 * (1 - fy)), b = int(120 + 110 * fy);
            if (x % 64 == 0 || y % 64 == 0)
                r += 25, g += 25, b += 25;
            put(x, y, std::min(r, 255), std::min(g, 255), std::min(b, 255));
        }
    rect(w / 10, h / 8, w / 2, h / 2, 245, 245, 245);
    rect(w / 10, h / 8, w / 2, h / 8 + h / 24, 40, 44, 52);
    for (UINT line = 0; line < 8; line++)
        rect(w / 10 + w / 40, h / 8 + h / 14 + line * h / 40, w / 2 - w / 12 - (line % 3) * w / 20,
             h / 8 + h / 14 + line * h / 40 + h / 120, 120, 125, 135);
    rect(w * 11 / 20, h / 3, w * 9 / 10, h * 4 / 5, 230, 120, 60);
    rect(w * 11 / 20, h / 3, w * 9 / 10, h / 3 + h / 24, 70, 30, 20);
    rect(0, h - h / 20, w, h, 22, 24, 30);
    for (UINT i = 0; i < 6; i++)
        rect(w / 2 - 3 * h / 20 + i * h / 20 + h / 160, h - h / 20 + h / 160, w / 2 - 3 * h / 20 + (i + 1) * h / 20 - h / 160,
             h - h / 160, 90 + 25 * int(i), 160 - 15 * int(i), 220);
    return px;
}
} // namespace lidfold
