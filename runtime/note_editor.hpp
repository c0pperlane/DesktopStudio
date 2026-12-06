#pragma once
struct NoteEditor {
    std::string id;
    std::wstring original;
    HWND field{};
    HFONT font{};
    HBRUSH fill{};
    HBITMAP backdrop{};
    COLORREF background{},ink{};
    int pad=12;
    bool closing=false;
    // In place: the editor sits exactly on the card's text area with a see-through background
    // (a colour key), so the card's own live material shows and only the text and caret are drawn.
    bool inPlace=false;
    // Behind an in-place editor: a nearly invisible window that takes clicks on the see-through
    // pixels (which a colour key lets fall through) and hands them to the text field.
    HWND catcher{};
};
LRESULT CALLBACK noteCatcherProc(HWND wnd,UINT msg,WPARAM wp,LPARAM lp){
    auto field=reinterpret_cast<HWND>(GetWindowLongPtrW(wnd,GWLP_USERDATA));
    switch(msg){
    case WM_MOUSEACTIVATE:return MA_NOACTIVATE;
    case WM_LBUTTONDOWN:case WM_LBUTTONDBLCLK:case WM_RBUTTONDOWN:case WM_RBUTTONUP:case WM_MOUSEMOVE:case WM_LBUTTONUP:
        if(field && IsWindow(field)){
            POINT p{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
            MapWindowPoints(wnd,field,&p,1);
            if(msg==WM_LBUTTONDOWN || msg==WM_LBUTTONDBLCLK)SetFocus(field);
            return SendMessageW(field,msg,wp,MAKELPARAM(p.x,p.y));
        }
        return 0;
    case WM_CLOSE:DestroyWindow(wnd);return 0;
    }
    return DefWindowProcW(wnd,msg,wp,lp);
}
// A colour for the see-through key: the card's own colour (so anti-aliased text edges blend
// toward it), nudged so it never equals the text colour.
COLORREF noteKeyColour(COLORREF panel,COLORREF ink)
{
    COLORREF key=RGB(GetRValue(panel),GetGValue(panel),GetBValue(panel)^1);
    return key==ink?RGB(GetRValue(key)^2,GetGValue(key),GetBValue(key)):key;
}
void repaintNote(const std::string &id)
{
    for(auto &t:tiles)if(t->w.id==id && t->hwnd){InvalidateRect(t->hwnd,nullptr,FALSE);UpdateWindow(t->hwnd);}
}
HWND activeNoteEditor{};
bool noteIsEditing(const std::string &id){
    auto *s=activeNoteEditor?reinterpret_cast<NoteEditor*>(GetWindowLongPtrW(activeNoteEditor,GWLP_USERDATA)):nullptr;
    return s && s->id==id;
}
bool commitNote(NoteEditor &s){
    std::wstring edited(size_t(GetWindowTextLengthW(s.field))+1,L'\0');
    edited.resize(GetWindowTextW(s.field,edited.data(),int(edited.size())));
    if(edited==s.original)return true;
    try{
        std::string bytes;
        if(!readBytes(layoutFile,bytes))return false;
        auto doc=profileFrom(bytes).doc;
        for(auto &w:doc["widgets"].array){
            if(w.get("type").str()!="note" || w.get("id").str()!=s.id)continue;
            auto previous=wide(w.get("noteText").str());
            if(previous!=s.original && previous!=edited)return false;
            w["noteText"]=utf8(edited);
            if(!writeAtomic(layoutFile,json::dump(doc)))return false;
            PostMessageW(control,Changed,0,0);return true;
        }
    }catch(const std::exception &){}
    return false;
}
// Typing a space after "-" at the start of a line, or after " -", turns that hyphen into "·".
void noteBullet(HWND field)
{
    DWORD start=0,end=0;
    SendMessageW(field,EM_GETSEL,reinterpret_cast<WPARAM>(&start),reinterpret_cast<LPARAM>(&end));
    if(start!=end || start==0)return;
    const int line=int(SendMessageW(field,EM_LINEFROMCHAR,start,0));
    const int lineStart=int(SendMessageW(field,EM_LINEINDEX,line,0));
    const int column=int(start)-lineStart;
    if(column<1 || column>1024)return;
    std::wstring text(size_t(column)+2,L'\0');
    *reinterpret_cast<WORD*>(text.data())=WORD(text.size());
    const int copied=int(SendMessageW(field,EM_GETLINE,line,reinterpret_cast<LPARAM>(text.data())));
    if(copied<column)return;
    text.resize(size_t(column));
    if(text.back()!=L'-')return;
    const auto before=text.substr(0,text.size()-1);
    const bool lineStartBullet=before.find_first_not_of(L" \t")==std::wstring::npos;
    const bool between=!before.empty() && before.back()==L' ';
    if(!lineStartBullet && !between)return;
    SendMessageW(field,EM_SETSEL,start-1,start);
    SendMessageW(field,EM_REPLACESEL,TRUE,reinterpret_cast<LPARAM>(L"·"));
}
LRESULT CALLBACK noteTextProc(HWND wnd,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR){
    if(msg==WM_KEYDOWN && (wp==VK_ESCAPE || (wp==VK_RETURN && (GetKeyState(VK_CONTROL)&0x8000)))){
        PostMessageW(GetParent(wnd),WM_CLOSE,wp==VK_ESCAPE,0);return 0;
    }
    if(msg==WM_CHAR && (wp==27 || wp==10))return 0;
    if(msg==WM_CHAR && wp==L' ')noteBullet(wnd);
    LRESULT result=DefSubclassProc(wnd,msg,wp,lp);
    // The frosted background is a pattern, so scrolled pixels must be repainted rather than moved.
    if(msg==WM_MOUSEWHEEL || msg==WM_VSCROLL || msg==WM_KEYDOWN || msg==WM_CHAR || msg==WM_CUT || msg==WM_PASTE || msg==WM_CLEAR || msg==WM_UNDO)
        InvalidateRect(wnd,nullptr,TRUE);
    return result;
}
// The note's frosted look while editing: the blurred wallpaper under the editor tinted with the
// note's panel colour, as the desktop tiles draw it. Without a wallpaper it is the plain colour.
HBITMAP noteBackdrop(const Tile &tile,RECT screen,COLORREF tint,int opacity)
{
    const int w=widthOf(screen),h=heightOf(screen);
    if(w<1 || h<1 || tile.screen>=monitors.size())return nullptr;
    const auto &d=monitors[tile.screen];
    std::shared_ptr<DesktopMaterial::Image> image;
    if(wantsBackdropBlur(tile)){
        RECT desktop=d.monitor;
        for(auto &display:monitors)UnionRect(&desktop,&desktop,&display.monitor);
        image=wallpaperCache.get(d,desktop,control);
    }
    BITMAPINFO info{};info.bmiHeader={sizeof(BITMAPINFOHEADER),w,-h,1,32,BI_RGB};
    void *bits=nullptr;
    HBITMAP bitmap=CreateDIBSection(nullptr,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    if(!bitmap)return nullptr;
    auto *out=static_cast<DWORD*>(bits);
    const float keep=std::clamp(opacity,0,100)/100.f;
    const int tr=GetRValue(tint),tg=GetGValue(tint),tb=GetBValue(tint);
    for(int y=0;y<h;y++)for(int x=0;x<w;x++){
        int r=tr,g=tg,b=tb;
        if(image && image->width && image->height){
            // Bilinear sample of the reduced, already blurred monitor image.
            const float u=(screen.left+x+.5f-d.monitor.left)/float(widthOf(d.monitor))*image->width-.5f;
            const float v=(screen.top+y+.5f-d.monitor.top)/float(heightOf(d.monitor))*image->height-.5f;
            const int x0=std::clamp(int(std::floor(u)),0,int(image->width)-1),y0=std::clamp(int(std::floor(v)),0,int(image->height)-1);
            const int x1=std::min(x0+1,int(image->width)-1),y1=std::min(y0+1,int(image->height)-1);
            const float fx=std::clamp(u-x0,0.f,1.f),fy=std::clamp(v-y0,0.f,1.f);
            auto at=[&](int px,int py){return image->pixels[size_t(py)*image->width+px];};
            auto channel=[&](int shift){
                auto c=[&](DWORD p){return float((p>>shift)&255);};
                const float top=c(at(x0,y0))*(1-fx)+c(at(x1,y0))*fx,bottom=c(at(x0,y1))*(1-fx)+c(at(x1,y1))*fx;
                return top*(1-fy)+bottom*fy;
            };
            r=int(std::lround(channel(16)*(1-keep)+tr*keep));
            g=int(std::lround(channel(8)*(1-keep)+tg*keep));
            b=int(std::lround(channel(0)*(1-keep)+tb*keep));
        }
        out[size_t(y)*w+x]=DWORD(0xFF000000u|(r<<16)|(g<<8)|b);
    }
    return bitmap;
}
LRESULT CALLBACK noteProc(HWND wnd,UINT msg,WPARAM wp,LPARAM lp){
    auto s=reinterpret_cast<NoteEditor*>(GetWindowLongPtrW(wnd,GWLP_USERDATA));
    if(msg==WM_NCCREATE){s=static_cast<NoteEditor*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(wnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(s));}
    if(!s)return DefWindowProcW(wnd,msg,wp,lp);
    switch(msg){
    case WM_CREATE:{
        // No scroll bar: the wheel and the keyboard still scroll long notes.
        s->field=CreateWindowExW(0,L"EDIT",s->original.c_str(),WS_CHILD|WS_VISIBLE|WS_TABSTOP|ES_MULTILINE|ES_WANTRETURN|ES_AUTOVSCROLL,
            0,0,1,1,wnd,nullptr,instance,nullptr);
        if(!s->field)return -1;
        SendMessageW(s->field,EM_SETLIMITTEXT,16384,0);SendMessageW(s->field,WM_SETFONT,reinterpret_cast<WPARAM>(s->font),TRUE);
        // The text starts exactly where the card draws it.
        SendMessageW(s->field,EM_SETMARGINS,EC_LEFTMARGIN|EC_RIGHTMARGIN,0);
        SetWindowSubclass(s->field,noteTextProc,1,0);return 0;}
    case WM_SIZE:{
        s->pad=s->inPlace?0:MulDiv(14,GetDpiForWindow(wnd),96);
        MoveWindow(s->field,s->pad,s->pad,std::max(1,int(LOWORD(lp))-2*s->pad),std::max(1,int(HIWORD(lp))-2*s->pad),TRUE);return 0;}
    case WM_ERASEBKGND:{RECT rect;GetClientRect(wnd,&rect);FillRect(reinterpret_cast<HDC>(wp),&rect,s->fill);return 1;}
    case WM_CTLCOLOREDIT:{
        auto dc=reinterpret_cast<HDC>(wp);
        SetTextColor(dc,s->ink);
        if(s->backdrop){SetBkMode(dc,TRANSPARENT);SetBrushOrgEx(dc,-s->pad,-s->pad,nullptr);}
        else SetBkColor(dc,s->background); // In place this is the see-through key colour.
        return reinterpret_cast<LRESULT>(s->fill);}
    case WM_SETFOCUS:SetFocus(s->field);return 0;
    case WM_ACTIVATE:if(LOWORD(wp)==WA_INACTIVE && !s->closing)PostMessageW(wnd,WM_CLOSE,0,0);break;
    case WM_CLOSE:
        if(s->closing)return 0;
        s->closing=true;
        if(!wp && !commitNote(*s)){
            MessageBoxW(wnd,L"The layout changed or could not be saved. Copy your note before closing with Escape.",L"Sticky note",MB_ICONINFORMATION);
            s->closing=false;return 0;
        }
        DestroyWindow(wnd);return 0;
    case WM_NCDESTROY:
        if(activeNoteEditor==wnd)activeNoteEditor=nullptr;
        if(noteEditingId==s->id){noteEditingId.clear();repaintNote(s->id);}
        noteHoverEditorClosed(s->id);
        if(s->catcher)PostMessageW(s->catcher,WM_CLOSE,0,0);
        DeleteObject(s->font);DeleteObject(s->fill);if(s->backdrop)DeleteObject(s->backdrop);delete s;
        SetWindowLongPtrW(wnd,GWLP_USERDATA,0);break;
    }
    return DefWindowProcW(wnd,msg,wp,lp);
}
void editNote(Tile &tile){
    if(activeNoteEditor){
        if(noteIsEditing(tile.w.id)){SetForegroundWindow(activeNoteEditor);return;}
        SendMessageW(activeNoteEditor,WM_CLOSE,0,0);
        if(activeNoteEditor)return;
    }
    WNDCLASSW cls{};cls.hInstance=instance;cls.lpfnWndProc=noteProc;cls.hCursor=LoadCursor(nullptr,IDC_IBEAM);cls.lpszClassName=L"DesktopStudio.StickyEditor";
    if(!RegisterClassW(&cls) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)return;
    auto *s=new NoteEditor{};s->id=tile.w.id;s->original=tile.w.noteText;
    auto &theme=tileTheme(tile.w);auto winColor=[](unsigned rgb){return RGB(rgb>>16,(rgb>>8)&255,rgb&255);};
    s->background=winColor(theme.panel);s->ink=winColor(theme.text);
    auto &d=monitors[tile.screen];
    // The same size the card draws its text at (14 DIP), so nothing jumps when editing starts.
    s->font=CreateFontW(-scaled(14,d.dpi),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,theme.font.c_str());
    // In place on the card's text area when the card has drawn one big enough to type in.
    const float ppd=d.dpi/96.f;
    RECT body{tile.rect.left+LONG(std::lround(tile.noteBody.left*ppd)),tile.rect.top+LONG(std::lround(tile.noteBody.top*ppd)),
              tile.rect.left+LONG(std::lround(tile.noteBody.right*ppd)),tile.rect.top+LONG(std::lround(tile.noteBody.bottom*ppd))};
    RECT placed{};
    // The recorded text area must belong to the card as it is now (a collapsed bar pill has none).
    RECT inside{};
    s->inPlace=tile.visible && tile.hwnd && widthOf(body)>=scaled(60,d.dpi) && heightOf(body)>=scaled(18,d.dpi) &&
               IntersectRect(&inside,&body,&tile.rect) && EqualRect(&inside,&body);
    if(s->inPlace){
        placed=body;
        // The card stops drawing its text; the editor draws it over the card's live material.
        noteEditingId=tile.w.id;
        repaintNote(tile.w.id);
        s->background=noteKeyColour(s->background,s->ink);
        // Grayscale edges blend toward the card colour; ClearType's coloured fringes would show.
        DeleteObject(s->font);
        s->font=CreateFontW(-scaled(14,d.dpi),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,theme.font.c_str());
        WNDCLASSW catcherClass{};catcherClass.hInstance=instance;catcherClass.lpfnWndProc=noteCatcherProc;
        catcherClass.hCursor=LoadCursor(nullptr,IDC_IBEAM);catcherClass.lpszClassName=L"DesktopStudio.StickyCatcher";
        catcherClass.style=CS_DBLCLKS;
        if(RegisterClassW(&catcherClass) || GetLastError()==ERROR_CLASS_ALREADY_EXISTS)
            s->catcher=CreateWindowExW(WS_EX_LAYERED|WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_NOACTIVATE,catcherClass.lpszClassName,L"",WS_POPUP,
                placed.left,placed.top,widthOf(placed),heightOf(placed),nullptr,nullptr,instance,nullptr);
        if(s->catcher)SetLayeredWindowAttributes(s->catcher,0,1,LWA_ALPHA);
    }
    if(!s->inPlace){
        auto rect=tile.rect,area=d.work;int width=std::min(widthOf(area),std::max(widthOf(rect),scaled(200,d.dpi)));
        int height=std::min(heightOf(area),std::max(heightOf(rect),scaled(84,d.dpi)));
        placed={std::clamp<LONG>(rect.left,area.left,area.right-width),std::clamp<LONG>(rect.top,area.top,area.bottom-height),0,0};
        placed.right=placed.left+width;placed.bottom=placed.top+height;
        // Frosted like the note itself; a solid fill when the note's material has no blur.
        s->backdrop=noteBackdrop(tile,placed,s->background,tileFaceMaterial(tile).opacity);
    }
    s->fill=s->backdrop?CreatePatternBrush(s->backdrop):CreateSolidBrush(s->background);
    // Owned by the catcher, so the editor always stays just above it.
    activeNoteEditor=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST|(s->inPlace?WS_EX_LAYERED:0),cls.lpszClassName,L"Sticky note",WS_POPUP,
        placed.left,placed.top,widthOf(placed),heightOf(placed),s->catcher,nullptr,instance,s);
    if(!activeNoteEditor && s->inPlace){noteEditingId.clear();repaintNote(tile.w.id);if(s->catcher)DestroyWindow(s->catcher);}
    if(activeNoteEditor && s->inPlace){
        SetLayeredWindowAttributes(activeNoteEditor,s->background,0,LWA_COLORKEY);
        if(s->catcher){
            SetWindowLongPtrW(s->catcher,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(s->field));
            ShowWindow(s->catcher,SW_SHOWNOACTIVATE);
        }
    }
    if(activeNoteEditor){
        // In place: no frame at all. Otherwise rounded corners and a border in the note's own colour.
        const DWORD round=s->inPlace?1:2;DwmSetWindowAttribute(activeNoteEditor,33,&round,sizeof(round));
        const COLORREF border=s->inPlace?COLORREF(0xFFFFFFFE):winColor(theme.border);DwmSetWindowAttribute(activeNoteEditor,34,&border,sizeof(border));
        ShowWindow(activeNoteEditor,SW_SHOW);SetForegroundWindow(activeNoteEditor);SetFocus(s->field);
        // The caret goes where the note was clicked, or after the last character.
        int caret=GetWindowTextLengthW(s->field);
        POINT click{};GetCursorPos(&click);MapWindowPoints(nullptr,s->field,&click,1);
        RECT area{};GetClientRect(s->field,&area);
        if(PtInRect(&area,click)){
            const LRESULT at=SendMessageW(s->field,EM_CHARFROMPOS,0,MAKELPARAM(click.x,click.y));
            if(at!=-1)caret=std::min(caret,int(LOWORD(at)));
        }
        SendMessageW(s->field,EM_SETSEL,caret,caret);
        SendMessageW(s->field,EM_SCROLLCARET,0,0);
    }
}
