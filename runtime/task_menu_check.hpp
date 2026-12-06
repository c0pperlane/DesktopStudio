#pragma once

// Exercise the same native menu item data, layout and drawing callbacks as TrackPopupMenuEx
// without taking focus from the user's desktop.
template<class Report> void checkTaskWindowList(const std::wstring &dir,Report add)
{
    Widget w;w.type="tasks";
    std::vector<Task> sample={{reinterpret_cast<HWND>(1),nullptr,L"Project & notes",L"notes"},
                              {reinterpret_cast<HWND>(2),nullptr,L"Terminal",L"terminal"}};
    sample[1].minimized=true;
    auto readRow=[](const TaskWindowMenu &picker,int index,MEASUREITEMSTRUCT &out,std::wstring &spoken){
        MENUITEMINFOW item{sizeof(item)};item.fMask=MIIM_DATA|MIIM_ID|MIIM_FTYPE;
        if(!picker.menu || !GetMenuItemInfoW(picker.menu,index,TRUE,&item) || !(item.fType&MFT_OWNERDRAW))return false;
        auto *acc=reinterpret_cast<const MSAAMENUINFO*>(item.dwItemData);
        if(!acc || acc->dwMSAASignature!=DWORD(MSAA_MENU_SIG) || !acc->pszWText)return false;
        spoken.assign(acc->pszWText,acc->cchWText);
        out.CtlType=ODT_MENU;out.itemID=item.wID;out.itemData=item.dwItemData;
        return picker.measure(out) && out.itemWidth>=120 && out.itemHeight>=24;
    };
    w.taskMenuDensity="compact";w.taskMenuDetail="titles";
    TaskWindowMenu compact(w,sample,sample[0].handle,96,600);
    std::wstring name;MEASUREITEMSTRUCT a{},b{},c{};
    bool valid=readRow(compact,0,a,name) && name==L"Project & notes";
    w.taskMenuDetail="status";
    TaskWindowMenu details(w,sample,sample[0].handle,96,600);
    valid&=readRow(details,0,b,name) && name==L"Project & notes, Focused" && b.itemHeight>a.itemHeight;
    w.taskMenuDensity="comfortable";
    TaskWindowMenu roomy(w,sample,sample[0].handle,96,600);
    valid&=readRow(roomy,1,c,name) && name==L"Terminal, Minimized" && c.itemHeight>b.itemHeight;
    valid&=roomy.findInitial(L't')==MAKELRESULT(1,MNC_SELECT) && roomy.findInitial(L'z')==MAKELRESULT(0,MNC_IGNORE);
    TaskWindowMenu doubleDpi(w,sample,nullptr,192,900);
    MEASUREITEMSTRUCT scaledRow{};
    valid&=readRow(doubleDpi,0,scaledRow,name) && name==L"Project & notes, Open" && scaledRow.itemHeight==2*c.itemHeight;
    add("taskWindowListStyles",valid);
    if(!valid){add("taskWindowListPaint",false);return;}
    const int width=int(c.itemWidth),height=int(c.itemHeight)*2;
    BITMAPINFO bi{};bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);bi.bmiHeader.biWidth=width;
    bi.bmiHeader.biHeight=-height;bi.bmiHeader.biPlanes=1;bi.bmiHeader.biBitCount=32;bi.bmiHeader.biCompression=BI_RGB;
    HDC dc=CreateCompatibleDC(nullptr);
    void *bits=nullptr;HBITMAP image=dc?CreateDIBSection(dc,&bi,DIB_RGB_COLORS,&bits,nullptr,0):nullptr;
    bool ok=false;
    if(image && bits){
        auto old=SelectObject(dc,image);ok=true;
        for(UINT i=0;i<2;i++){
            DRAWITEMSTRUCT paint{};paint.CtlType=ODT_MENU;paint.itemID=i+1;paint.hDC=dc;
            paint.hwndItem=reinterpret_cast<HWND>(roomy.menu);paint.itemState=i==0?ODS_SELECTED:0;
            paint.rcItem={0,LONG(c.itemHeight*i),width,LONG(c.itemHeight*(i+1))};
            ok &= roomy.paint(paint);
        }
        GdiFlush();
        auto start=static_cast<const DWORD*>(bits);
        std::vector<DWORD> pixels(start,start+size_t(width)*height);
        for(auto &pixel:pixels)pixel|=0xff000000;
        ok &= pixels[(c.itemHeight/2)*width+width-12]!=pixels[(height-c.itemHeight/2)*width+width-12];
        ok &= EdgeChecks::writeSample(join(dir,L"task-window-list.bmp"),pixels,width,height);
        SelectObject(dc,old);
    }
    if(image)DeleteObject(image);
    if(dc)DeleteDC(dc);
    add("taskWindowListPaint",ok);
}
