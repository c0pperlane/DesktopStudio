#pragma once

// A per-pixel alpha surface for a click-through dock backing and for content
// windows when DirectComposition isn't available. Storage is reused between paints.
class LayeredTileSurface
{
    IWICBitmap *bitmap = nullptr;
    HDC dc = nullptr;
    HBITMAP dib = nullptr;
    HGDIOBJ previous = nullptr;
    BYTE *bits = nullptr;
    SIZE size{};
  public:
    ~LayeredTileSurface() { close(); }
    void close()
    {
        if(previous && dc) SelectObject(dc,previous);
        if(dib)DeleteObject(dib);
        if(dc)DeleteDC(dc);
        release(bitmap);
        dc=nullptr;dib=nullptr;previous=nullptr;bits=nullptr;size={};
    }
    bool create(ID2D1Factory *factory,int width,int height,unsigned dpi,ID2D1RenderTarget **target)
    {
        close();
        if(width<=0 || height<=0 || uint64_t(width)*height*4>UINT_MAX)return false;
        IWICImagingFactory *wic=nullptr;
        if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&wic))))return false;
        HRESULT hr=wic->CreateBitmap(width,height,GUID_WICPixelFormat32bppPBGRA,WICBitmapCacheOnLoad,&bitmap);
        release(wic);
        if(FAILED(hr))return false;
        BITMAPINFO info{};
        info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth=width;info.bmiHeader.biHeight=-height;
        info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;info.bmiHeader.biCompression=BI_RGB;
        dc=CreateCompatibleDC(nullptr);
        dib=CreateDIBSection(dc,&info,DIB_RGB_COLORS,reinterpret_cast<void**>(&bits),nullptr,0);
        if(!dc || !dib || !bits){close();return false;}
        previous=SelectObject(dc,dib);
        size={width,height};
        auto props=D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),float(dpi),float(dpi));
        if(FAILED(factory->CreateWicBitmapRenderTarget(bitmap,props,target))){close();return false;}
        return true;
    }
    HRESULT present(HWND window,BYTE opacity)
    {
        UINT stride=UINT(size.cx)*4;
        HRESULT hr=bitmap->CopyPixels(nullptr,stride,stride*UINT(size.cy),bits);
        if(FAILED(hr))return hr;
        POINT from{};
        BLENDFUNCTION alpha{AC_SRC_OVER,0,opacity,AC_SRC_ALPHA};
        return UpdateLayeredWindow(window,nullptr,nullptr,&size,dc,&from,0,&alpha,ULW_ALPHA)?S_OK:E_FAIL;
    }
};
