#pragma once

static constexpr UINT WM_OCR_SCROLL = WM_APP + 2;
static constexpr UINT_PTR SCROLL_TIMER = 1;

static void stop_smooth_scroll(GuiData* g) {
    if (g->scroll_animating) KillTimer(g->display,SCROLL_TIMER);
    g->scroll_animating=false;
}

static void smooth_wheel(GuiData* g, WPARAM wp) {
    SCROLLINFO si{sizeof(si),SIF_ALL};
    if (!GetScrollInfo(g->edit,SB_VERT,&si)) return;
    POINT pos{}; SendMessageW(g->edit,EM_GETSCROLLPOS,0,reinterpret_cast<LPARAM>(&pos));
    UINT lines=3; SystemParametersInfoW(SPI_GETWHEELSCROLLLINES,0,&lines,0);
    if (!lines) return;
    HDC dc=GetDC(g->edit); HGDIOBJ font=SelectObject(dc,g->result_font);
    TEXTMETRICW metrics{}; GetTextMetricsW(dc,&metrics);
    SelectObject(dc,font); ReleaseDC(g->edit,dc);
    RECT client{}; GetClientRect(g->edit,&client);
    int distance=lines==WHEEL_PAGESCROLL?client.bottom:static_cast<int>(std::min(lines,100u))*metrics.tmHeight;
    int base=g->scroll_animating?g->scroll_target:pos.y;
    int maximum=std::max(si.nMin,si.nMax-static_cast<int>(si.nPage)+1);
    int delta=static_cast<int>(std::round(double(GET_WHEEL_DELTA_WPARAM(wp))*distance/WHEEL_DELTA));
    g->scroll_from=pos.y; g->scroll_target=std::max(si.nMin,std::min(maximum,base-delta));
    g->scroll_started=GetTickCount();
    if (g->scroll_target==pos.y) { stop_smooth_scroll(g); return; }
    g->scroll_animating=SetTimer(g->display,SCROLL_TIMER,15,nullptr)!=0;
    if (!g->scroll_animating) {
        pos.y=g->scroll_target; SendMessageW(g->edit,EM_SETSCROLLPOS,0,reinterpret_cast<LPARAM>(&pos));
    }
}

static std::wstring get_editor_text(HWND edit) {
    GETTEXTLENGTHEX request{GTL_NUMCHARS|GTL_PRECISE,1200};
    LRESULT length=SendMessageW(edit,EM_GETTEXTLENGTHEX,reinterpret_cast<WPARAM>(&request),0);
    if (length<=0) return {};
    std::wstring text(static_cast<size_t>(length)+1,L'\0');
    GETTEXTEX get{static_cast<DWORD>(text.size()*sizeof(wchar_t)),GT_DEFAULT,1200,nullptr,nullptr};
    LRESULT copied=SendMessageW(edit,EM_GETTEXTEX,reinterpret_cast<WPARAM>(&get),reinterpret_cast<LPARAM>(&text[0]));
    if (copied<0) return {};
    text.resize(static_cast<size_t>(copied));
    return text;
}

static bool editor_position(HWND edit, LONG index, POINTL& position) {
    return SendMessageW(edit,EM_POSFROMCHAR,reinterpret_cast<WPARAM>(&position),index)!=-1;
}

static void sync_scroll(GuiData* g) {
    if (!g->scroll || !g->edit) return;
    SCROLLINFO si{sizeof(si),SIF_ALL};
    bool visible=GetScrollInfo(g->edit,SB_VERT,&si) && si.nMax-si.nMin+1>static_cast<int>(si.nPage);
    bool shown=(GetWindowLongPtrW(g->scroll,GWL_STYLE)&WS_VISIBLE)!=0;
    if (visible!=shown) ShowWindow(g->scroll,visible?SW_SHOWNA:SW_HIDE);
    if (visible) InvalidateRect(g->scroll,nullptr,FALSE);
}

static void render_text_display(HDC dc, const RECT& client, GuiData* g) {
    int width=client.right, height=client.bottom;
    if (width<=0 || height<=0) return;
    FillRect(dc,&client,g->white);
    auto oldfont=SelectObject(dc,g->result_font);
    SetBkMode(dc,TRANSPARENT); SetTextColor(dc,RGB(35,35,35));
    TEXTMETRICW metrics{}; GetTextMetricsW(dc,&metrics);
    std::wstring text=get_editor_text(g->edit);
    int length=static_cast<int>(text.size());
    DWORD start=0,end=0;
    SendMessageW(g->edit,EM_GETSEL,reinterpret_cast<WPARAM>(&start),reinterpret_cast<LPARAM>(&end));
    end=std::min(end,static_cast<DWORD>(text.size()));
    int first=static_cast<int>(SendMessageW(g->edit,EM_GETFIRSTVISIBLELINE,0,0));
    int count=static_cast<int>(SendMessageW(g->edit,EM_GETLINECOUNT,0,0));
    int limit=std::min(count,first+height/std::max(1,static_cast<int>(metrics.tmHeight))+3);
    for (int line=first;line<limit;++line) {
        LRESULT line_start=SendMessageW(g->edit,EM_LINEINDEX,line,0);
        if (line_start<0) continue;
        int len=static_cast<int>(SendMessageW(g->edit,EM_LINELENGTH,line_start,0));
        len=std::max(0,std::min(len,length-static_cast<int>(line_start)));
        if (!len) continue;
        POINTL pos{}; if (!editor_position(g->edit,static_cast<LONG>(line_start),pos)) continue;
        int x=pos.x, y=pos.y;
        if (y+metrics.tmHeight<0 || y>=height) continue;
        TextOutW(dc,x,y,text.data()+line_start,len);
        DWORD from=std::max(start,static_cast<DWORD>(line_start));
        DWORD to=std::min(end,static_cast<DWORD>(line_start+len));
        if (from>=to) continue;
        POINTL selpos{}; if (!editor_position(g->edit,static_cast<LONG>(from),selpos)) continue;
        int sx=selpos.x;
        POINTL endpos{};
        int right;
        if (to<static_cast<DWORD>(line_start+len) && editor_position(g->edit,static_cast<LONG>(to),endpos)) right=endpos.x;
        else { SIZE size{}; GetTextExtentPoint32W(dc,text.data()+line_start,len,&size); right=x+size.cx; }
        int bottom=y+metrics.tmHeight;
        if (line+1<count) {
            LRESULT next=SendMessageW(g->edit,EM_LINEINDEX,line+1,0);
            POINTL nextpos{};
            if (next>=0 && editor_position(g->edit,static_cast<LONG>(next),nextpos) && nextpos.y>y)
                bottom=nextpos.y;
        }
        RECT selected{sx,y,right,bottom};
        HBRUSH highlight=CreateSolidBrush(RGB(175,231,202)); FillRect(dc,&selected,highlight); DeleteObject(highlight);
        int saved=SaveDC(dc); IntersectClipRect(dc,selected.left,selected.top,selected.right,selected.bottom);
        SetTextColor(dc,RGB(32,48,42)); TextOutW(dc,x,y,text.data()+line_start,len);
        RestoreDC(dc,saved);
        SetTextColor(dc,RGB(35,35,35));
    }
    SelectObject(dc,oldfont);
}

static void paint_text_display(HWND display, GuiData* g) {
    PAINTSTRUCT ps; HDC window_dc=BeginPaint(display,&ps);
    RECT client{}; GetClientRect(display,&client);
    int width=client.right-client.left, height=client.bottom-client.top;
    HDC buffer=CreateCompatibleDC(window_dc);
    HBITMAP bitmap=width>0 && height>0?CreateCompatibleBitmap(window_dc,width,height):nullptr;
    if (buffer && bitmap) {
        HGDIOBJ old=SelectObject(buffer,bitmap);
        render_text_display(buffer,client,g);
        BitBlt(window_dc,0,0,width,height,buffer,0,0,SRCCOPY);
        SelectObject(buffer,old);
    } else render_text_display(window_dc,client,g);
    if (bitmap) DeleteObject(bitmap);
    if (buffer) DeleteDC(buffer);
    EndPaint(display,&ps);
}

static LRESULT CALLBACK ocr_menu_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* g=reinterpret_cast<GuiData*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if (msg==WM_NCCREATE) {
        g=static_cast<GuiData*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(g));
    }
    if (!g) return DefWindowProcW(hwnd,msg,wp,lp);
    switch (msg) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc=BeginPaint(hwnd,&ps); RECT r; GetClientRect(hwnd,&r);
        HBRUSH bg=CreateSolidBrush(RGB(250,250,250)); FillRect(dc,&r,bg); DeleteObject(bg);
        POINT p; GetCursorPos(&p); ScreenToClient(hwnd,&p);
        if (PtInRect(&r,p)) { RECT item{3,3,r.right-3,r.bottom-3}; HBRUSH over=CreateSolidBrush(RGB(233,233,233)); FillRect(dc,&item,over); DeleteObject(over); }
        DWORD a=0,b=0; SendMessageW(g->edit,EM_GETSEL,reinterpret_cast<WPARAM>(&a),reinterpret_cast<LPARAM>(&b));
        SetTextColor(dc,a!=b?RGB(48,48,48):RGB(170,170,170)); SetBkMode(dc,TRANSPARENT);
        auto old=SelectObject(dc,g->small_font); RECT label{12,0,r.right-5,r.bottom};
        DrawTextW(dc,L"复制",-1,&label,DT_LEFT|DT_VCENTER|DT_SINGLELINE); SelectObject(dc,old);
        HPEN border=CreatePen(PS_SOLID,1,RGB(190,190,190)); auto oldpen=SelectObject(dc,border);
        auto oldbrush=SelectObject(dc,GetStockObject(NULL_BRUSH));
        RoundRect(dc,0,0,r.right-1,r.bottom-1,8,8);
        SelectObject(dc,oldbrush); SelectObject(dc,oldpen); DeleteObject(border);
        EndPaint(hwnd,&ps); return 0;
    }
    case WM_SETCURSOR: {
        DWORD a=0,b=0; SendMessageW(g->edit,EM_GETSEL,reinterpret_cast<WPARAM>(&a),reinterpret_cast<LPARAM>(&b));
        SetCursor(LoadCursorW(nullptr,a!=b?IDC_HAND:IDC_ARROW)); return TRUE;
    }
    case WM_MOUSEMOVE: SendMessageW(hwnd,WM_SETCURSOR,reinterpret_cast<WPARAM>(hwnd),MAKELPARAM(HTCLIENT,WM_MOUSEMOVE)); InvalidateRect(hwnd,nullptr,FALSE); return 0;
    case WM_LBUTTONUP: {
        POINT p{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)}; RECT r; GetClientRect(hwnd,&r);
        if (PtInRect(&r,p)) SendMessageW(g->edit,WM_COPY,0,0);
        DestroyWindow(hwnd); return 0;
    }
    case WM_RBUTTONDOWN: case WM_CANCELMODE: DestroyWindow(hwnd); return 0;
    case WM_NCDESTROY:
        if (g->context==hwnd) g->context=nullptr;
        if (GetCapture()==hwnd) ReleaseCapture();
        break;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}

static void show_text_menu(GuiData* g, POINT point) {
    if (g->context) DestroyWindow(g->context);
    RECT work{}; SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0);
    const int width=112,height=38;
    point.x=std::max(work.left,std::min(point.x,work.right-width));
    point.y=std::max(work.top,std::min(point.y,work.bottom-height));
    HWND menu=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_NOACTIVATE,L"OcrTextMenu",L"",WS_POPUP,
        point.x,point.y,width,height,g->window,nullptr,GetModuleHandleW(nullptr),g);
    if (!menu) return;
    HRGN corners=CreateRoundRectRgn(0,0,width+1,height+1,8,8);
    if (corners && !SetWindowRgn(menu,corners,FALSE)) DeleteObject(corners);
    g->context=menu;
    ShowWindow(menu,SW_SHOWNOACTIVATE);
    SetCapture(menu);
    SendMessageW(menu,WM_SETCURSOR,reinterpret_cast<WPARAM>(menu),MAKELPARAM(HTCLIENT,WM_MOUSEMOVE));
}

static LRESULT CALLBACK ocr_display_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* g=reinterpret_cast<GuiData*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if (msg==WM_NCCREATE) {
        g=static_cast<GuiData*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(g));
    }
    if (!g) return DefWindowProcW(hwnd,msg,wp,lp);
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: paint_text_display(hwnd,g); return 0;
    case WM_SETCURSOR: SetCursor(LoadCursorW(nullptr,IDC_IBEAM)); return TRUE;
    case WM_LBUTTONDOWN: {
        stop_smooth_scroll(g);
        SetFocus(g->edit);
        POINTL point{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
        LONG index=static_cast<LONG>(SendMessageW(g->edit,EM_CHARFROMPOS,0,reinterpret_cast<LPARAM>(&point)));
        if (GetKeyState(VK_SHIFT)&0x8000) {
            DWORD start=0,end=0; SendMessageW(g->edit,EM_GETSEL,reinterpret_cast<WPARAM>(&start),reinterpret_cast<LPARAM>(&end));
            g->text_anchor=static_cast<LONG>(start);
        } else g->text_anchor=index;
        SendMessageW(g->edit,EM_SETSEL,g->text_anchor,index);
        g->text_dragging=true; SetCapture(hwnd); InvalidateRect(hwnd,nullptr,FALSE); return 0;
    }
    case WM_MOUSEMOVE:
        if (g->text_dragging) {
            RECT bounds{}; GetClientRect(hwnd,&bounds);
            int y=GET_Y_LPARAM(lp);
            if (y<0) SendMessageW(g->edit,EM_LINESCROLL,0,-1);
            else if (y>=bounds.bottom) SendMessageW(g->edit,EM_LINESCROLL,0,1);
            POINTL point{GET_X_LPARAM(lp),y};
            LONG index=static_cast<LONG>(SendMessageW(g->edit,EM_CHARFROMPOS,0,reinterpret_cast<LPARAM>(&point)));
            SendMessageW(g->edit,EM_SETSEL,g->text_anchor,index);
            InvalidateRect(hwnd,nullptr,FALSE); PostMessageW(g->window,WM_OCR_SCROLL,0,0);
        }
        return 0;
    case WM_LBUTTONUP:
        if (g->text_dragging) {
            POINTL point{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
            LONG index=static_cast<LONG>(SendMessageW(g->edit,EM_CHARFROMPOS,0,reinterpret_cast<LPARAM>(&point)));
            SendMessageW(g->edit,EM_SETSEL,g->text_anchor,index);
            g->text_dragging=false; ReleaseCapture(); InvalidateRect(hwnd,nullptr,FALSE);
        }
        return 0;
    case WM_CAPTURECHANGED: g->text_dragging=false; return 0;
    case WM_LBUTTONDBLCLK:
        SendMessageW(g->edit,msg,wp,lp); InvalidateRect(hwnd,nullptr,FALSE); return 0;
    case WM_MOUSEWHEEL:
        smooth_wheel(g,wp); return 0;
    case WM_TIMER:
        if (wp==SCROLL_TIMER && g->scroll_animating) {
            double t=std::min(1.0,double(GetTickCount()-g->scroll_started)/160.0);
            double eased=1.0-(1.0-t)*(1.0-t)*(1.0-t);
            POINT pos{}; SendMessageW(g->edit,EM_GETSCROLLPOS,0,reinterpret_cast<LPARAM>(&pos));
            pos.y=g->scroll_from+static_cast<int>(std::round((g->scroll_target-g->scroll_from)*eased));
            SendMessageW(g->edit,EM_SETSCROLLPOS,0,reinterpret_cast<LPARAM>(&pos));
            if (t>=1.0) stop_smooth_scroll(g);
            return 0;
        }
        break;
    case WM_RBUTTONDOWN: return 0;
    case WM_RBUTTONUP: {
        POINT point{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)}; ClientToScreen(hwnd,&point);
        show_text_menu(g,point); return 0;
    }
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}

static LRESULT CALLBACK edit_subclass(HWND edit, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR ref) {
    auto* g=reinterpret_cast<GuiData*>(ref);
    if (msg==WM_MOUSEWHEEL && cursor_over_preview(g->window,lp)) return SendMessageW(g->window,msg,wp,lp);
    if (msg==WM_MOUSEWHEEL) { smooth_wheel(g,wp); return 0; }
    if (msg==WM_KEYDOWN) stop_smooth_scroll(g);
    if (msg==WM_RBUTTONDOWN) return 0;
    if (msg==WM_RBUTTONUP) {
        POINT point{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)}; ClientToScreen(edit,&point);
        show_text_menu(g,point); return 0;
    }
    if (msg==WM_CONTEXTMENU) {
        POINT point{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
        if (point.x==-1 && point.y==-1) { GetCaretPos(&point); ClientToScreen(edit,&point); }
        show_text_menu(g,point); return 0;
    }
    if (msg==WM_KEYDOWN && wp==VK_ESCAPE && g->context) { DestroyWindow(g->context); return 0; }
    LRESULT result=DefSubclassProc(edit,msg,wp,lp);
    if (msg==WM_SIZE) {
        RECT rect{}; GetClientRect(edit,&rect);
        rect.left+=13; rect.right=std::max(rect.left+1,rect.right-18);
        SendMessageW(edit,EM_SETRECTNP,0,reinterpret_cast<LPARAM>(&rect));
    }
    if (msg==WM_LBUTTONDOWN || msg==WM_LBUTTONUP || (msg==WM_MOUSEMOVE && (wp&MK_LBUTTON)) ||
        msg==WM_KEYDOWN || msg==WM_KEYUP || msg==WM_SETFOCUS || msg==WM_KILLFOCUS ||
        msg==WM_MOUSEWHEEL || msg==WM_VSCROLL || msg==WM_SIZE || msg==WM_SETTEXT || msg==EM_LINESCROLL || msg==EM_SETSCROLLPOS)
        if (g->display) InvalidateRect(g->display,nullptr,FALSE);
    if (msg==WM_MOUSEWHEEL || msg==WM_VSCROLL || msg==WM_SIZE || msg==WM_SETTEXT || msg==WM_KEYUP || msg==EM_LINESCROLL || msg==EM_SETSCROLLPOS)
        PostMessageW(g->window,WM_OCR_SCROLL,0,0);
    if (msg==WM_NCDESTROY) RemoveWindowSubclass(edit,edit_subclass,id);
    return result;
}

static RECT scroll_thumb(GuiData* g, HWND hwnd) {
    RECT r; GetClientRect(hwnd,&r);
    SCROLLINFO si{sizeof(si),SIF_ALL}; GetScrollInfo(g->edit,SB_VERT,&si);
    int range=std::max(1,si.nMax-si.nMin+1), height=r.bottom-r.top;
    int thumb=std::min(height,std::max(24,int(double(height)*si.nPage/range)));
    int maxpos=std::max(0,range-static_cast<int>(si.nPage));
    int top=maxpos?int(double(height-thumb)*(si.nPos-si.nMin)/maxpos):0;
    return RECT{3,top,9,top+thumb};
}

static void scroll_to_mouse(GuiData* g, HWND hwnd, int y) {
    RECT track; GetClientRect(hwnd,&track); RECT thumb=scroll_thumb(g,hwnd);
    SCROLLINFO si{sizeof(si),SIF_ALL}; GetScrollInfo(g->edit,SB_VERT,&si);
    int available=(track.bottom-track.top)-(thumb.bottom-thumb.top);
    int maxpos=std::max(0,si.nMax-si.nMin+1-static_cast<int>(si.nPage));
    int target=available>0?int(double(std::max(0,std::min(available,y-int(thumb.bottom-thumb.top)/2)))*maxpos/available)+si.nMin:si.nMin;
    POINT pos{};
    SendMessageW(g->edit,EM_GETSCROLLPOS,0,reinterpret_cast<LPARAM>(&pos));
    pos.y=target;
    SendMessageW(g->edit,EM_SETSCROLLPOS,0,reinterpret_cast<LPARAM>(&pos));
    InvalidateRect(g->display,nullptr,FALSE); InvalidateRect(hwnd,nullptr,FALSE);
}

static LRESULT CALLBACK ocr_scroll_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* g=reinterpret_cast<GuiData*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if (msg==WM_NCCREATE) { g=static_cast<GuiData*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams); SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(g)); }
    if (!g) return DefWindowProcW(hwnd,msg,wp,lp);
    switch (msg) {
    case WM_SETCURSOR: SetCursor(LoadCursorW(nullptr,IDC_HAND)); return TRUE;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC window_dc=BeginPaint(hwnd,&ps); RECT r; GetClientRect(hwnd,&r);
        HDC buffer=CreateCompatibleDC(window_dc);
        HBITMAP surface=r.right>0 && r.bottom>0?CreateCompatibleBitmap(window_dc,r.right,r.bottom):nullptr;
        HGDIOBJ previous=nullptr;
        HDC dc=window_dc;
        if (buffer && surface) { previous=SelectObject(buffer,surface); dc=buffer; }
        HBRUSH bg=CreateSolidBrush(RGB(247,247,247)); FillRect(dc,&r,bg); DeleteObject(bg);
        RECT thumb=scroll_thumb(g,hwnd); HBRUSH color=CreateSolidBrush(RGB(170,170,170));
        int w=thumb.right-thumb.left, h=thumb.bottom-thumb.top;
        HDC mem=CreateCompatibleDC(dc); HBITMAP bitmap=CreateCompatibleBitmap(dc,w*4,h*4);
        if (mem && bitmap) {
            auto oldbitmap=SelectObject(mem,bitmap); RECT area{0,0,w*4,h*4};
            HBRUSH background=CreateSolidBrush(RGB(247,247,247)); FillRect(mem,&area,background); DeleteObject(background);
            auto old=SelectObject(mem,color); auto pen=SelectObject(mem,GetStockObject(NULL_PEN));
            RoundRect(mem,0,0,w*4,h*4,w*4,w*4);
            SetStretchBltMode(dc,HALFTONE); SetBrushOrgEx(dc,0,0,nullptr);
            StretchBlt(dc,thumb.left,thumb.top,w,h,mem,0,0,w*4,h*4,SRCCOPY);
            SelectObject(mem,pen); SelectObject(mem,old); SelectObject(mem,oldbitmap);
        } else {
            auto old=SelectObject(dc,color); auto pen=SelectObject(dc,GetStockObject(NULL_PEN));
            RoundRect(dc,thumb.left,thumb.top,thumb.right,thumb.bottom,w,w);
            SelectObject(dc,pen); SelectObject(dc,old);
        }
        if (bitmap) DeleteObject(bitmap); if (mem) DeleteDC(mem);
        DeleteObject(color);
        if (dc==buffer) { BitBlt(window_dc,0,0,r.right,r.bottom,buffer,0,0,SRCCOPY); SelectObject(buffer,previous); }
        if (surface) DeleteObject(surface); if (buffer) DeleteDC(buffer);
        EndPaint(hwnd,&ps); return 0;
    }
    case WM_LBUTTONDOWN: stop_smooth_scroll(g); g->scroll_dragging=true; SetCapture(hwnd); scroll_to_mouse(g,hwnd,GET_Y_LPARAM(lp)); return 0;
    case WM_MOUSEMOVE: if (g->scroll_dragging) scroll_to_mouse(g,hwnd,GET_Y_LPARAM(lp)); return 0;
    case WM_LBUTTONUP: if (g->scroll_dragging) { g->scroll_dragging=false; ReleaseCapture(); } return 0;
    case WM_CAPTURECHANGED: g->scroll_dragging=false; return 0;
    case WM_MOUSEWHEEL: smooth_wheel(g,wp); return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}
