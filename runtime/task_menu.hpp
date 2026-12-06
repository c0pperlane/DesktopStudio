#pragma once

// All hit testing, tooltips and window-list anchors use the same content box as Card::tasksBar.
struct TaskButtonLayout
{
    TaskGrid grid;
    float x, y, width, height, scale;
    float outerRadius,themeRadius;
    EdgeFace face;
    bool shared;

    TaskButtonLayout(const Tile &tile,int count)
    {
        scale=monitors[tile.screen].dpi/96.f;
        width=widthOf(tile.rect)/scale;
        height=heightOf(tile.rect)/scale;
        EdgeShape shape(itemFace(current,tile.w),width,height,float(tileTheme(tile.w).radius),
                        surfaceEdgeStyle(current,tile.w.surface)=="melt");
        face=shape.face;themeRadius=float(tileTheme(tile.w).radius);shared=continuousItem(current,tile.w);
        outerRadius=face==EdgeFace::floating?std::min({themeRadius,width*.5f,height*.5f}):shape.radius;
        x=shape.vertical()?0:shape.shoulder;
        y=shape.vertical()?shape.shoulder:0;
        width-=2*x; height-=2*y;
        const auto window=tileWindowBounds(tile);
        x+=(tile.rect.left-window.left)/scale;
        y+=(tile.rect.top-window.top)/scale;
        grid=widgetTaskGrid(current,tile.w,count,width,height);
    }
    int hit(POINT client,int count) const
    {
        const int index=grid.hit(client,count,width,scale,x,y);
        if(index==-2)return -2;
        auto px=[&](float dip){return LONG(std::lround(dip*scale));};
        RECT body{px(x),px(y),px(x+width),px(y+height)};
        auto chip=taskChipFace(cell(index<0?grid.shown-1:index),body,scale,outerRadius,themeRadius,face,shared);
        return chip.contains(client.x+.5f,client.y+.5f)?index:-2;
    }
    RECT cell(int i) const
    {
        return grid.cell(i,width,scale,x,y);
    }
};

inline COLORREF menuColor(unsigned value){return RGB(value>>16,(value>>8)&255,value&255);}

// Windows owns navigation, scrolling, dismissal and the screen-reader menu tree.
// The row data and its accessible name stay alive for the entire native menu loop.
class TaskWindowMenu
{
    struct Row
    {
        MSAAMENUINFO access{};
        std::wstring title, state, spoken;
        Task source{};
        HBITMAP icon=nullptr;
    };
    std::vector<Row> rows;
    Theme theme;
    bool detailed,compact,hc;
    UINT dpi;
    int width,height,iconSize;
    HFONT font=nullptr,small=nullptr;
    HBRUSH backdrop=nullptr;
public:
    HMENU menu=nullptr;

    TaskWindowMenu(const Widget &widget,const std::vector<Task> &choices,HWND active,UINT resolution,int availableWidth)
        : rows(choices.size()),theme(tileTheme(widget)),detailed(widget.taskMenuDetail=="status"),
          compact(widget.taskMenuDensity=="compact"),hc(contrast),dpi(resolution)
    {
        auto px=[&](int dip){return scaled(dip,dpi);};
        iconSize=px(widget.taskIconSize);
        height=std::max(iconSize+px(compact?6:12),px(detailed?(compact?41:51):(compact?28:36)));
        width=std::min(px(292),availableWidth);
        auto menuFont=[&](int size){return CreateFontW(-px(size),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,theme.font.c_str());};
        font=menuFont(14); small=menuFont(12);
        menu=CreatePopupMenu();
        if(!menu)return;
        backdrop=CreateSolidBrush(hc?GetSysColor(COLOR_MENU):menuColor(theme.panel));
        MENUINFO info{sizeof(info)};info.fMask=MIM_BACKGROUND|MIM_STYLE;info.hbrBack=backdrop;info.dwStyle=MNS_NOCHECK;
        SetMenuInfo(menu,&info);
        HDC measure=GetDC(nullptr);
        auto previous=measure && font?SelectObject(measure,font):nullptr;
        for(size_t i=0;i<choices.size();++i){
            auto &row=rows[i];const auto &task=choices[i];
            row.source=task;
            row.title=task.title.empty()?L"Untitled window":task.title;
            if(detailed)row.state=task.minimized?L"Minimized":task.handle==active?L"Focused":L"Open";
            row.spoken=row.title+(detailed?L", "+row.state:L"");
            row.access={DWORD(MSAA_MENU_SIG),DWORD(row.spoken.size()),row.spoken.data()};
            if(auto image=taskIcons.get(task,iconSize,dpi))row.icon=taskMenuBitmap(*image);
            SIZE extent{};
            if(measure && GetTextExtentPoint32W(measure,row.title.data(),int(row.title.size()),&extent))
                width=std::max(width,std::min({int(extent.cx)+iconSize+px(44),px(460),availableWidth}));
            MENUITEMINFOW item{sizeof(item)};item.fMask=MIIM_FTYPE|MIIM_DATA|MIIM_ID|MIIM_STRING;
            item.fType=MFT_OWNERDRAW;item.wID=UINT(i+1);item.dwTypeData=row.title.data();
            item.dwItemData=reinterpret_cast<ULONG_PTR>(&row);
            if(!InsertMenuItemW(menu,UINT(i),TRUE,&item)){DestroyMenu(menu);menu=nullptr;break;}
        }
        if(previous)SelectObject(measure,previous);
        if(measure)ReleaseDC(nullptr,measure);
    }
    ~TaskWindowMenu()
    {
        if(menu)DestroyMenu(menu);
        for(auto &r:rows)if(r.icon)DeleteObject(r.icon);
        if(font)DeleteObject(font);
        if(small)DeleteObject(small);
        if(backdrop)DeleteObject(backdrop);
    }
    TaskWindowMenu(const TaskWindowMenu&)=delete;
    TaskWindowMenu& operator=(const TaskWindowMenu&)=delete;
    void refreshIcons()
    {
        bool changed=false;
        for(auto &row:rows)if(!row.icon){
            if(auto image=taskIcons.get(row.source,iconSize,dpi)){
                row.icon=taskMenuBitmap(*image);
                if(row.icon)changed=true;
            }
        }
        if(!changed)return;
        EnumThreadWindows(GetCurrentThreadId(),[](HWND w,LPARAM data)->BOOL{
            wchar_t name[32]{};
            if(GetClassNameW(w,name,32) && wcscmp(name,L"#32768")==0 && SendMessageW(w,MN_GETHMENU,0,0)==data)
                InvalidateRect(w,nullptr,FALSE);
            return TRUE;
        },reinterpret_cast<LPARAM>(menu));
    }
    bool measure(MEASUREITEMSTRUCT &m) const
    {
        if(m.CtlType!=ODT_MENU || !m.itemID || m.itemID>rows.size() ||
           m.itemData!=reinterpret_cast<ULONG_PTR>(&rows[m.itemID-1]))return false;
        m.itemHeight=height;m.itemWidth=std::max(1,width);return true;
    }
    bool paint(const DRAWITEMSTRUCT &d) const
    {
        if(d.CtlType!=ODT_MENU || reinterpret_cast<HMENU>(d.hwndItem)!=menu ||
           !d.itemID || d.itemID>rows.size())return false;
        const auto &row=rows[d.itemID-1];
        auto px=[&](int dip){return scaled(dip,dpi);};
        int saved=SaveDC(d.hDC);
        const bool selected=(d.itemState&ODS_SELECTED)!=0;
        FillRect(d.hDC,&d.rcItem,backdrop);
        if(selected){
            SelectObject(d.hDC,GetStockObject(DC_BRUSH));SelectObject(d.hDC,GetStockObject(NULL_PEN));
            SetDCBrushColor(d.hDC,hc?GetSysColor(COLOR_HIGHLIGHT):menuColor(blend(theme.panel,theme.accent,.22f)));
            int radius=px(std::min(theme.radius,10))*2;
            RoundRect(d.hDC,d.rcItem.left+px(3),d.rcItem.top+px(1),d.rcItem.right-px(3),d.rcItem.bottom-px(1),radius,radius);
        }
        int left=d.rcItem.left+px(12),top=(d.rcItem.top+d.rcItem.bottom-iconSize)/2;
        if(row.icon){
            HDC mem=CreateCompatibleDC(d.hDC);
            if(mem){
                auto old=SelectObject(mem,row.icon);
                BITMAP bm{};GetObjectW(row.icon,sizeof(bm),&bm);
                BLENDFUNCTION blending{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
                AlphaBlend(d.hDC,left,top,iconSize,iconSize,mem,0,0,bm.bmWidth,bm.bmHeight,blending);
                SelectObject(mem,old);DeleteDC(mem);
            }
        }else DrawIconEx(d.hDC,left,top,LoadIconW(nullptr,IDI_APPLICATION),iconSize,iconSize,0,nullptr,DI_NORMAL);
        COLORREF normal=hc?GetSysColor(selected?COLOR_HIGHLIGHTTEXT:COLOR_MENUTEXT):menuColor(theme.text);
        SetBkMode(d.hDC,TRANSPARENT);
        RECT textBox{left+iconSize+px(10),d.rcItem.top,d.rcItem.right-px(12),d.rcItem.bottom};
        if(detailed){textBox.top+=px(compact?3:6);textBox.bottom=textBox.top+px(19);}
        if(font)SelectObject(d.hDC,font);SetTextColor(d.hDC,normal);
        UINT flags=DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS|DT_NOPREFIX;
        DrawTextW(d.hDC,row.title.c_str(),int(row.title.size()),&textBox,flags);
        if(detailed){
            textBox.top=textBox.bottom;textBox.bottom=d.rcItem.bottom-px(compact?3:6);
            if(small)SelectObject(d.hDC,small);SetTextColor(d.hDC,hc?normal:menuColor(theme.muted));
            DrawTextW(d.hDC,row.state.c_str(),int(row.state.size()),&textBox,flags);
        }
        RestoreDC(d.hDC,saved);return true;
    }
    LRESULT findInitial(wchar_t letter) const
    {
        int count=GetMenuItemCount(menu),first=0;
        if(count<=0)return MAKELRESULT(0,MNC_IGNORE);
        for(int i=0;i<count;i++)if(GetMenuState(menu,i,MF_BYPOSITION)&MF_HILITE){first=i+1;break;}
        for(int i=0;i<count;i++){
            int at=(first+i)%count;
            if(std::towupper(rows[at].title.front())==std::towupper(letter))return MAKELRESULT(at,MNC_SELECT);
        }
        return MAKELRESULT(0,MNC_IGNORE);
    }
};
TaskWindowMenu *openTaskMenu=nullptr;

// The shell tooltip runs its own hover delay. Build its hit regions only when the
// pointer enters Running apps or its data changes, then relay ordinary mouse moves.
struct TaskButtonHints
{
    HWND window=nullptr,owner=nullptr;
    std::vector<std::wstring> labels;
    std::unique_ptr<TaskButtonLayout> layout;
    int groupCount=0;
    static void highlight(Tile &tile,int cell)
    {
        if(tile.hoveredTaskCell==cell)return;
        tile.hoveredTaskCell=cell;
        refreshFrost(tile);
        invalidate(tile,"task button hover");
    }
    void clear(HWND source)
    {
        if(source!=owner || !owner)return;
        auto tile=reinterpret_cast<Tile*>(GetWindowLongPtrW(owner,GWLP_USERDATA));
        if(tile)highlight(*tile,-1);
        if(window && IsWindow(window))DestroyWindow(window);
        owner=nullptr;window=nullptr;labels.clear();layout.reset();groupCount=0;
    }
    void move(Tile &tile,WPARAM buttons,LPARAM point)
    {
        if(tile.pressed || !tile.visible)return;
        if(owner!=tile.hwnd){
            clear(owner);
            auto groups=tileGroups(tasks,tile.w,tile.screen);
            owner=tile.hwnd;
            groupCount=int(groups.size());
            if(groups.empty())return;
            layout=std::make_unique<TaskButtonLayout>(tile,groupCount);
            INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_WIN95_CLASSES};
            if(!harness && InitCommonControlsEx(&controls))window=CreateWindowExW(WS_EX_TOPMOST|WS_EX_NOACTIVATE,TOOLTIPS_CLASSW,nullptr,WS_POPUP|TTS_ALWAYSTIP|TTS_NOPREFIX,
                                   CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,owner,nullptr,instance,nullptr);
            labels.reserve(layout->grid.shown);
            for(int i=0;window && i<layout->grid.shown;++i){
                const auto &group=groups[i];
                auto label=group.front().title;
                if(group.size()>1)label+=L" ("+std::to_wstring(group.size())+L" windows)";
                if(i+1==layout->grid.shown && groupCount>layout->grid.shown)label=L"More apps";
                labels.push_back(std::move(label));
                TTTOOLINFOW tool{sizeof(tool)};tool.hwnd=owner;tool.uId=UINT_PTR(i+1);
                tool.rect=layout->cell(i);tool.lpszText=labels.back().data();
                SendMessageW(window,TTM_ADDTOOLW,0,reinterpret_cast<LPARAM>(&tool));
            }
            if(window)SendMessageW(window,TTM_SETMAXTIPWIDTH,0,scaled(360,monitors[tile.screen].dpi));
        }
        if(layout){
            int hit=layout->hit({short(LOWORD(point)),short(HIWORD(point))},groupCount);
            if(window && ((hit==-2)!=(tile.hoveredTaskCell<0)))
                SendMessageW(window,TTM_ACTIVATE,hit!=-2,0);
            highlight(tile,hit==-1?layout->grid.shown-1:hit<0?-1:hit);
        }
        if(window && tile.hoveredTaskCell>=0){
            MSG event{};event.hwnd=tile.hwnd;event.message=WM_MOUSEMOVE;event.wParam=buttons;event.lParam=point;
            event.time=GetMessageTime();GetCursorPos(&event.pt);
            SendMessageW(window,TTM_RELAYEVENT,0,reinterpret_cast<LPARAM>(&event));
        }
    }
};
TaskButtonHints taskHints;
void clearTaskHints(HWND owner){taskHints.clear(owner);}
