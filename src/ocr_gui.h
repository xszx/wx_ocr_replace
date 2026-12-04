#pragma once
#include <commctrl.h>
#include <commdlg.h>
#include <richedit.h>
#include <windowsx.h>
#include <cstring>
#include <memory>

static constexpr UINT WM_OCR_DONE = WM_APP + 1;
static constexpr int ID_COPY = 101, ID_COPY_IMAGE = 105;
static constexpr UINT_PTR PREVIEW_TIMER = 2;
static constexpr int ID_MINIMIZE = 102, ID_MAXIMIZE = 103, ID_CLOSE = 104;
static constexpr int TITLE_HEIGHT = 40;
struct GuiData {
    Image image;
    std::vector<unsigned char> pixels32;
    std::wstring model, output;
    fs::path dir;
    HWND window = nullptr, edit = nullptr, copy = nullptr, minimize = nullptr, maximize = nullptr, close = nullptr;
    HWND empty = nullptr, scroll = nullptr, context = nullptr, display = nullptr, copy_image = nullptr, tooltip = nullptr;
    HFONT text_font = nullptr, result_font = nullptr, small_font = nullptr, icon_font = nullptr;
    HBRUSH white = nullptr;
    bool loading = true, scroll_dragging = false, text_dragging = false, image_dragging = false, image_zoomed = false;
    double image_zoom = 1.0, image_offset_x = 0.0, image_offset_y = 0.0;
    double reset_scale = 1.0, reset_x = 0.0, reset_y = 0.0;
    DWORD reset_started = 0;
    bool reset_animating = false;
    POINT image_drag_start{};
    LONG text_anchor = 0;
    int scroll_from = 0, scroll_target = 0;
    DWORD scroll_started = 0;
    bool scroll_animating = false;
    int hovered = 0, resizing = 0;
    POINT resize_start{};
    RECT resize_rect{};
    std::wstring result;
};
struct GuiResult { std::string text, error; };

static std::wstring utf8_to_wide(const std::string& value) {
    if (value.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), int(value.size()), nullptr, 0);
    if (!n) return L"无法解码识别结果";
    std::wstring result(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), int(value.size()), &result[0], n);
    return result;
}

static std::wstring edit_text(const std::wstring& value) {
    std::wstring result;
    for (wchar_t c : value) { if (c == L'\n') result += L'\r'; result += c; }
    return result;
}

static DWORD WINAPI gui_worker(void* value) {
    std::unique_ptr<std::shared_ptr<GuiData>> owner(static_cast<std::shared_ptr<GuiData>*>(value));
    auto data = *owner;
    auto result = std::make_unique<GuiResult>();
    try {
        result->text = perform_ocr(data->image, data->model, data->dir);
        if (data->output != L"stdout") write_output(data->output, result->text);
    } catch (const std::exception& e) { result->error = e.what(); }
    GuiResult* raw = result.release();
    if (!PostMessageW(data->window, WM_OCR_DONE, 0, reinterpret_cast<LPARAM>(raw))) delete raw;
    return 0;
}

static void copy_result(HWND hwnd, const std::wstring& text) {
    if (!OpenClipboard(hwnd)) return;
    if (!EmptyClipboard()) { CloseClipboard(); return; }
    std::wstring copied = edit_text(text);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, (copied.size()+1)*sizeof(wchar_t));
    if (memory) {
        void* ptr = GlobalLock(memory);
        if (ptr) {
            std::memcpy(ptr, copied.c_str(), (copied.size()+1)*sizeof(wchar_t));
            GlobalUnlock(memory);
            if (!SetClipboardData(CF_UNICODETEXT, memory)) GlobalFree(memory);
        } else GlobalFree(memory);
    }
    CloseClipboard();
}

static void copy_image(HWND hwnd, const GuiData& g) {
    size_t bytes=g.pixels32.size();
    if (bytes>SIZE_MAX-sizeof(BITMAPINFOHEADER)) return;
    HGLOBAL memory=GlobalAlloc(GMEM_MOVEABLE,sizeof(BITMAPINFOHEADER)+bytes);
    if (!memory) return;
    auto* data=static_cast<unsigned char*>(GlobalLock(memory));
    if (!data) { GlobalFree(memory); return; }
    BITMAPINFOHEADER header{}; header.biSize=sizeof(header); header.biWidth=static_cast<LONG>(g.image.w);
    header.biHeight=-static_cast<LONG>(g.image.h); header.biPlanes=1; header.biBitCount=32; header.biCompression=BI_RGB;
    std::memcpy(data,&header,sizeof(header)); std::memcpy(data+sizeof(header),g.pixels32.data(),bytes);
    GlobalUnlock(memory);
    if (!OpenClipboard(hwnd)) { GlobalFree(memory); return; }
    if (!EmptyClipboard() || !SetClipboardData(CF_DIB,memory)) GlobalFree(memory);
    CloseClipboard();
}

static RECT preview_badge(const RECT& client) {
    int width=std::max(0,int(client.right)-286);
    int x=(width-64)/2, y=client.bottom-36;
    return RECT{x,y,x+64,y+24};
}

static void stop_preview_reset(HWND hwnd, GuiData* g) {
    if (g->reset_animating) KillTimer(hwnd,PREVIEW_TIMER);
    g->reset_animating=false;
}

static double preview_scale(const GuiData& g, int pane_width, int pane_height) {
    if (g.image_zoomed) return g.image_zoom;
    if (!g.image.w || !g.image.h || pane_width<=0 || pane_height<=0) return 1.0;
    return std::min(1.0,std::min(double(pane_width)/g.image.w,double(pane_height)/g.image.h));
}

static void zoom_preview(GuiData& g, int width, int height, double x, double y, int delta) {
    if (width<=0 || height<=0 || !delta) return;
    double old_scale=preview_scale(g,width,height);
    bool previous=g.image_zoomed; g.image_zoomed=false;
    double minimum=std::min(0.01,preview_scale(g,width,height)*0.25);
    g.image_zoomed=previous;
    double next=std::max(minimum,std::min(8.0,old_scale*std::pow(1.15,double(delta)/WHEEL_DELTA)));
    double ratio=next/old_scale;
    g.image_offset_x=(x-width/2.0)-(x-width/2.0-g.image_offset_x)*ratio;
    g.image_offset_y=(y-height/2.0)-(y-height/2.0-g.image_offset_y)*ratio;
    g.image_zoom=next; g.image_zoomed=true;
}

static bool cursor_over_preview(HWND window, LPARAM position) {
    POINT point{GET_X_LPARAM(position),GET_Y_LPARAM(position)};
    ScreenToClient(window,&point); RECT client{}; GetClientRect(window,&client);
    return point.x>=0 && point.x<std::max(0,int(client.right)-286) &&
           point.y>=TITLE_HEIGHT && point.y<client.bottom;
}

#include "ocr_text_ui.h"

static LRESULT CALLBACK ocr_tooltip_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* g=reinterpret_cast<GuiData*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if (msg==WM_NCCREATE) {
        g=static_cast<GuiData*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(g));
    }
    if (msg==WM_ERASEBKGND) return 1;
    if (msg==WM_PAINT && g) {
        PAINTSTRUCT ps{}; HDC dc=BeginPaint(hwnd,&ps); RECT r{}; GetClientRect(hwnd,&r);
        HBRUSH background=CreateSolidBrush(RGB(53,53,53)); FillRect(dc,&r,background); DeleteObject(background);
        wchar_t text[32]{}; GetWindowTextW(hwnd,text,32);
        auto old=SelectObject(dc,g->small_font); SetBkMode(dc,TRANSPARENT); SetTextColor(dc,RGB(245,245,245));
        DrawTextW(dc,text,-1,&r,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX); SelectObject(dc,old);
        EndPaint(hwnd,&ps); return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}

static LRESULT CALLBACK button_subclass(HWND button, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR ref) {
    auto* g=reinterpret_cast<GuiData*>(ref);
    if (id==ID_COPY || id==ID_COPY_IMAGE) {
        if (msg==WM_MOUSEMOVE && g->hovered!=static_cast<int>(id) && IsWindowEnabled(button))
            SetTimer(button,1,400,nullptr);
        if (msg==WM_TIMER && wp==1) {
            KillTimer(button,1);
            POINT cursor{}; GetCursorPos(&cursor);
            RECT bounds{}; GetWindowRect(button,&bounds);
            if (g->tooltip && IsWindowEnabled(button) && PtInRect(&bounds,cursor) && GetForegroundWindow()==g->window) {
                const wchar_t* text=id==ID_COPY?L"复制所有内容":L"复制图片";
                SetWindowTextW(g->tooltip,text);
                int width=id==ID_COPY?94:66, height=28;
                HRGN corners=CreateRoundRectRgn(0,0,width+1,height+1,8,8);
                if (corners && !SetWindowRgn(g->tooltip,corners,FALSE)) DeleteObject(corners);
                SetWindowPos(g->tooltip,HWND_TOPMOST,(bounds.left+bounds.right-width)/2,bounds.top-height-5,width,height,SWP_NOACTIVATE|SWP_SHOWWINDOW);
                InvalidateRect(g->tooltip,nullptr,FALSE);
            }
            return 0;
        }
        if (msg==WM_MOUSELEAVE || msg==WM_LBUTTONDOWN || msg==WM_NCDESTROY) {
            KillTimer(button,1);
            if (g->tooltip) ShowWindow(g->tooltip,SW_HIDE);
        }
    }
    if (msg==WM_SETCURSOR && IsWindowEnabled(button)) { SetCursor(LoadCursorW(nullptr,IDC_HAND)); return TRUE; }
    if (msg==WM_MOUSEMOVE && g->hovered!=static_cast<int>(id)) {
        if (g->hovered) {
            HWND old=GetDlgItem(g->window,g->hovered);
            if (old) InvalidateRect(old,nullptr,TRUE);
        }
        g->hovered=static_cast<int>(id);
        TRACKMOUSEEVENT tracking{sizeof(tracking),TME_LEAVE,button,0};
        TrackMouseEvent(&tracking);
        InvalidateRect(button,nullptr,TRUE);
    } else if (msg==WM_MOUSELEAVE && g->hovered==static_cast<int>(id)) {
        g->hovered=0;
        InvalidateRect(button,nullptr,TRUE);
    } else if (msg==WM_NCDESTROY) {
        RemoveWindowSubclass(button,button_subclass,id);
    }
    return DefSubclassProc(button,msg,wp,lp);
}

static LRESULT CALLBACK ocr_window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    GuiData* g = reinterpret_cast<GuiData*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        g = static_cast<GuiData*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        g->window = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(g));
    }
    if (!g) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_NCCALCSIZE:
        if (wp) return 0;
        break;
    case WM_NCHITTEST: {
        LRESULT hit=DefWindowProcW(hwnd,msg,wp,lp);
        if (hit != HTCLIENT) return hit;
        POINT p{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)}; ScreenToClient(hwnd,&p);
        RECT r; GetClientRect(hwnd,&r);
        if (!IsZoomed(hwnd)) {
            bool l=p.x<6, rt=p.x>=r.right-6, top=p.y<6, bottom=p.y>=r.bottom-6;
            if (top && l) return HTTOPLEFT; if (top && rt) return HTTOPRIGHT;
            if (bottom && l) return HTBOTTOMLEFT; if (bottom && rt) return HTBOTTOMRIGHT;
            if (l) return HTLEFT; if (rt) return HTRIGHT; if (top) return HTTOP; if (bottom) return HTBOTTOM;
        }
        if (p.y<TITLE_HEIGHT && p.x<r.right-138) return HTCAPTION;
        return HTCLIENT;
    }
    case WM_NCLBUTTONDOWN:
        if (wp>=HTLEFT && wp<=HTBOTTOMRIGHT && !IsZoomed(hwnd)) {
            g->resizing=static_cast<int>(wp); GetWindowRect(hwnd,&g->resize_rect);
            GetCursorPos(&g->resize_start); SetCapture(hwnd); return 0;
        }
        break;
    case WM_NCLBUTTONDBLCLK:
        if (wp==HTCAPTION) { ShowWindow(hwnd,IsZoomed(hwnd)?SW_RESTORE:SW_MAXIMIZE); return 0; }
        break;
    case WM_MOUSEMOVE:
        if (g->resizing) {
            POINT p; GetCursorPos(&p);
            int dx=p.x-g->resize_start.x, dy=p.y-g->resize_start.y;
            RECT r=g->resize_rect;
            int hit=g->resizing;
            if (hit==HTLEFT || hit==HTTOPLEFT || hit==HTBOTTOMLEFT) r.left=std::min(r.left+dx,r.right-520);
            if (hit==HTRIGHT || hit==HTTOPRIGHT || hit==HTBOTTOMRIGHT) r.right=std::max(r.right+dx,r.left+520);
            if (hit==HTTOP || hit==HTTOPLEFT || hit==HTTOPRIGHT) r.top=std::min(r.top+dy,r.bottom-320);
            if (hit==HTBOTTOM || hit==HTBOTTOMLEFT || hit==HTBOTTOMRIGHT) r.bottom=std::max(r.bottom+dy,r.top+320);
            SetWindowPos(hwnd,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE);
            return 0;
        }
        if (g->image_dragging) {
            POINT p{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
            g->image_offset_x+=p.x-g->image_drag_start.x; g->image_offset_y+=p.y-g->image_drag_start.y;
            g->image_drag_start=p;
            InvalidateRect(hwnd,nullptr,FALSE); return 0;
        }
        break;
    case WM_LBUTTONDOWN: {
        RECT r{}; GetClientRect(hwnd,&r); POINT p{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
        if (p.x>=0 && p.x<std::max(0,int(r.right)-286) && p.y>=TITLE_HEIGHT && p.y<r.bottom) {
            RECT badge=preview_badge(r);
            if (PtInRect(&badge,p)) return 0;
            stop_preview_reset(hwnd,g);
            g->image_dragging=true; g->image_drag_start=p; SetCapture(hwnd); return 0;
        }
        break;
    }
    case WM_LBUTTONDBLCLK: {
        RECT r{}; GetClientRect(hwnd,&r); RECT badge=preview_badge(r);
        POINT p{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
        if (PtInRect(&badge,p) && !g->pixels32.empty()) {
            stop_preview_reset(hwnd,g);
            g->reset_scale=preview_scale(*g,std::max(0,int(r.right)-286),std::max(0,int(r.bottom)-TITLE_HEIGHT));
            g->reset_x=g->image_offset_x; g->reset_y=g->image_offset_y; g->reset_started=GetTickCount();
            g->image_zoom=g->reset_scale; g->image_zoomed=true;
            g->reset_animating=SetTimer(hwnd,PREVIEW_TIMER,15,nullptr)!=0;
            if (!g->reset_animating) { g->image_zoomed=false; g->image_offset_x=0; g->image_offset_y=0; InvalidateRect(hwnd,nullptr,FALSE); }
            return 0;
        }
        break;
    }
    case WM_TIMER:
        if (wp==PREVIEW_TIMER && g->reset_animating) {
            RECT r{}; GetClientRect(hwnd,&r);
            double t=std::min(1.0,double(GetTickCount()-g->reset_started)/220.0);
            double eased=1.0-(1.0-t)*(1.0-t)*(1.0-t);
            g->image_zoomed=false;
            double fit=preview_scale(*g,std::max(0,int(r.right)-286),std::max(0,int(r.bottom)-TITLE_HEIGHT));
            g->image_zoomed=true; g->image_zoom=g->reset_scale+(fit-g->reset_scale)*eased;
            g->image_offset_x=g->reset_x*(1.0-eased); g->image_offset_y=g->reset_y*(1.0-eased);
            if (t>=1.0) { stop_preview_reset(hwnd,g); g->image_zoomed=false; g->image_offset_x=0; g->image_offset_y=0; }
            InvalidateRect(hwnd,nullptr,FALSE); return 0;
        }
        break;
    case WM_LBUTTONUP:
        if (g->resizing) { g->resizing=0; ReleaseCapture(); return 0; }
        if (g->image_dragging) { g->image_dragging=false; ReleaseCapture(); return 0; }
        break;
    case WM_CAPTURECHANGED:
        g->resizing=0; g->image_dragging=false; break;
    case WM_SETCURSOR:
        if (LOWORD(lp)==HTCLIENT) {
            POINT p{}; GetCursorPos(&p); LPARAM position=MAKELPARAM(p.x,p.y);
            if (cursor_over_preview(hwnd,position)) { SetCursor(LoadCursorW(nullptr,IDC_ARROW)); return TRUE; }
        }
        break;
    case WM_MOUSEWHEEL:
        if (cursor_over_preview(hwnd,lp)) {
            stop_preview_reset(hwnd,g);
            POINT p{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)}; ScreenToClient(hwnd,&p);
            RECT r{}; GetClientRect(hwnd,&r); int width=std::max(0,int(r.right)-286), height=std::max(0,int(r.bottom)-TITLE_HEIGHT);
            zoom_preview(*g,width,height,p.x,p.y-TITLE_HEIGHT,GET_WHEEL_DELTA_WPARAM(wp));
            InvalidateRect(hwnd,nullptr,FALSE); return 0;
        }
        break;
    case WM_CREATE: {
        g->white = CreateSolidBrush(RGB(247,247,247));
        g->text_font = CreateFontW(-15,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Microsoft YaHei UI");
        g->result_font = CreateFontW(-14,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Microsoft YaHei UI");
        g->small_font = CreateFontW(-12,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Microsoft YaHei UI");
        g->icon_font = CreateFontW(-16,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,L"Segoe MDL2 Assets");
        g->edit = CreateWindowExW(0,MSFTEDIT_CLASS,L"",WS_CHILD|WS_VISIBLE|WS_CLIPSIBLINGS|WS_VSCROLL|ES_MULTILINE|ES_READONLY|ES_AUTOVSCROLL|ES_NOHIDESEL,
            0,0,0,0,hwnd,nullptr,GetModuleHandleW(nullptr),nullptr);
        if (!g->edit) return -1;
        SendMessageW(g->edit, WM_SETFONT, reinterpret_cast<WPARAM>(g->result_font), TRUE);
        SendMessageW(g->edit, EM_SETBKGNDCOLOR, 0, RGB(247,247,247));
        SetWindowSubclass(g->edit,edit_subclass,1,reinterpret_cast<DWORD_PTR>(g));
        g->display=CreateWindowExW(0,L"OcrTextDisplay",L"",WS_CHILD|WS_VISIBLE|WS_CLIPSIBLINGS,
            0,0,0,0,hwnd,nullptr,GetModuleHandleW(nullptr),g);
        g->empty=CreateWindowExW(0,L"STATIC",L"未识别到文字",WS_CHILD|SS_CENTER|SS_CENTERIMAGE,
            0,0,0,0,hwnd,nullptr,GetModuleHandleW(nullptr),nullptr);
        SendMessageW(g->empty,WM_SETFONT,reinterpret_cast<WPARAM>(g->text_font),TRUE);
        g->scroll=CreateWindowExW(0,L"OcrScrollbar",L"",WS_CHILD,0,0,0,0,hwnd,nullptr,GetModuleHandleW(nullptr),g);
        SetWindowPos(g->display,HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
        SetWindowPos(g->scroll,HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
        SetWindowPos(g->empty,HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
        g->copy = CreateWindowExW(0,L"BUTTON",L"\xE8C8",WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_OWNERDRAW,
            0,0,0,0,hwnd,reinterpret_cast<HMENU>(ID_COPY),GetModuleHandleW(nullptr),nullptr);
        EnableWindow(g->copy, FALSE);
        g->copy_image=CreateWindowExW(0,L"BUTTON",L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_OWNERDRAW,
            0,0,0,0,hwnd,reinterpret_cast<HMENU>(ID_COPY_IMAGE),GetModuleHandleW(nullptr),nullptr);
        g->minimize=CreateWindowExW(0,L"BUTTON",L"",WS_CHILD|WS_VISIBLE|BS_OWNERDRAW,0,0,0,0,hwnd,reinterpret_cast<HMENU>(ID_MINIMIZE),GetModuleHandleW(nullptr),nullptr);
        g->maximize=CreateWindowExW(0,L"BUTTON",L"",WS_CHILD|WS_VISIBLE|BS_OWNERDRAW,0,0,0,0,hwnd,reinterpret_cast<HMENU>(ID_MAXIMIZE),GetModuleHandleW(nullptr),nullptr);
        g->close=CreateWindowExW(0,L"BUTTON",L"",WS_CHILD|WS_VISIBLE|BS_OWNERDRAW,0,0,0,0,hwnd,reinterpret_cast<HMENU>(ID_CLOSE),GetModuleHandleW(nullptr),nullptr);
        SetWindowSubclass(g->copy,button_subclass,ID_COPY,reinterpret_cast<DWORD_PTR>(g));
        SetWindowSubclass(g->copy_image,button_subclass,ID_COPY_IMAGE,reinterpret_cast<DWORD_PTR>(g));
        SetWindowSubclass(g->minimize,button_subclass,ID_MINIMIZE,reinterpret_cast<DWORD_PTR>(g));
        SetWindowSubclass(g->maximize,button_subclass,ID_MAXIMIZE,reinterpret_cast<DWORD_PTR>(g));
        SetWindowSubclass(g->close,button_subclass,ID_CLOSE,reinterpret_cast<DWORD_PTR>(g));
        g->tooltip=CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"OcrTooltip",L"",
            WS_POPUP,0,0,0,0,hwnd,nullptr,GetModuleHandleW(nullptr),g);
        return 0;
    }
    case WM_GETMINMAXINFO: {
        auto m = reinterpret_cast<MINMAXINFO*>(lp); m->ptMinTrackSize.x=520; m->ptMinTrackSize.y=320;
        MONITORINFO info{}; info.cbSize=sizeof(info);
        if (GetMonitorInfoW(MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST),&info)) {
            m->ptMaxPosition.x=info.rcWork.left-info.rcMonitor.left; m->ptMaxPosition.y=info.rcWork.top-info.rcMonitor.top;
            m->ptMaxSize.x=info.rcWork.right-info.rcWork.left; m->ptMaxSize.y=info.rcWork.bottom-info.rcWork.top;
        }
        return 0;
    }
    case WM_SIZE: {
        int width=LOWORD(lp), height=HIWORD(lp), right=286, x=std::max(0,width-right);
        MoveWindow(g->edit,x+1,TITLE_HEIGHT+16,right-2,std::max(0,height-TITLE_HEIGHT-68),TRUE);
        MoveWindow(g->display,x+1,TITLE_HEIGHT+16,right-2,std::max(0,height-TITLE_HEIGHT-68),TRUE);
        MoveWindow(g->empty,x+1,TITLE_HEIGHT+1,right-2,std::max(0,height-TITLE_HEIGHT-54),TRUE);
        MoveWindow(g->scroll,width-13,TITLE_HEIGHT+16,12,std::max(0,height-TITLE_HEIGHT-68),TRUE);
        MoveWindow(g->copy,x+4,std::max(0,height-38),30,30,TRUE);
        MoveWindow(g->copy_image,x+38,std::max(0,height-38),30,30,TRUE);
        MoveWindow(g->minimize,width-138,0,46,TITLE_HEIGHT,TRUE);
        MoveWindow(g->maximize,width-92,0,46,TITLE_HEIGHT,TRUE);
        MoveWindow(g->close,width-46,0,46,TITLE_HEIGHT,TRUE);
        sync_scroll(g); InvalidateRect(hwnd,nullptr,TRUE); return 0;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
        if (reinterpret_cast<HWND>(lp)==g->empty) {
            SetBkColor(reinterpret_cast<HDC>(wp),RGB(247,247,247));
            SetTextColor(reinterpret_cast<HDC>(wp),RGB(155,155,155));
            return reinterpret_cast<LRESULT>(g->white);
        }
        if (reinterpret_cast<HWND>(lp)==g->edit) {
            SetBkColor(reinterpret_cast<HDC>(wp),RGB(247,247,247));
            SetTextColor(reinterpret_cast<HDC>(wp),RGB(35,35,35));
            return reinterpret_cast<LRESULT>(g->white);
        }
        break;
    case WM_DRAWITEM: {
        auto d=reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        if (d->CtlID == ID_MINIMIZE || d->CtlID == ID_MAXIMIZE || d->CtlID == ID_CLOSE) {
            bool active=(d->itemState & ODS_SELECTED)!=0 || g->hovered==static_cast<int>(d->CtlID);
            HBRUSH bg=CreateSolidBrush(active?(d->CtlID==ID_CLOSE?RGB(232,75,75):RGB(220,220,220)):RGB(236,236,236));
            FillRect(d->hDC,&d->rcItem,bg); DeleteObject(bg);
            COLORREF color=(active && d->CtlID==ID_CLOSE)?RGB(255,255,255):RGB(65,65,65);
            HPEN pen=CreatePen(PS_SOLID,1,color); auto old=SelectObject(d->hDC,pen);
            int x=(d->rcItem.left+d->rcItem.right)/2, y=(d->rcItem.top+d->rcItem.bottom)/2;
            if (d->CtlID==ID_MINIMIZE) { MoveToEx(d->hDC,x-5,y,nullptr); LineTo(d->hDC,x+5,y); }
            else if (d->CtlID==ID_CLOSE) {
                MoveToEx(d->hDC,x-4,y-4,nullptr); LineTo(d->hDC,x+5,y+5);
                MoveToEx(d->hDC,x+4,y-4,nullptr); LineTo(d->hDC,x-5,y+5);
            } else {
                auto oldbrush=SelectObject(d->hDC,GetStockObject(NULL_BRUSH));
                if (IsZoomed(hwnd)) { Rectangle(d->hDC,x-2,y-5,x+5,y+2); Rectangle(d->hDC,x-5,y-2,x+2,y+5); }
                else Rectangle(d->hDC,x-4,y-4,x+5,y+5);
                SelectObject(d->hDC,oldbrush);
            }
            SelectObject(d->hDC,old); DeleteObject(pen);
            return TRUE;
        }
        if (d->CtlID != ID_COPY && d->CtlID != ID_COPY_IMAGE) break;
        bool hover=(d->itemState & ODS_SELECTED)!=0 || g->hovered==static_cast<int>(d->CtlID);
        HBRUSH bg=CreateSolidBrush(hover?RGB(231,231,231):RGB(247,247,247));
        FillRect(d->hDC,&d->rcItem,bg); DeleteObject(bg);
        SetBkMode(d->hDC,TRANSPARENT);
        SetTextColor(d->hDC,IsWindowEnabled(d->hwndItem)?RGB(95,95,95):RGB(190,190,190));
        auto old=SelectObject(d->hDC,g->icon_font);
        DrawTextW(d->hDC,d->CtlID==ID_COPY?L"\xE8C8":L"\xEB9F",1,&d->rcItem,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
        SelectObject(d->hDC,old);
        if (d->itemState & ODS_FOCUS) DrawFocusRect(d->hDC,&d->rcItem);
        return TRUE;
    }
    case WM_COMMAND:
        if (LOWORD(wp)==ID_COPY && HIWORD(wp)==BN_CLICKED) { copy_result(hwnd,g->result); return 0; }
        if (LOWORD(wp)==ID_COPY_IMAGE && HIWORD(wp)==BN_CLICKED) { copy_image(hwnd,*g); return 0; }
        if (LOWORD(wp)==ID_MINIMIZE && HIWORD(wp)==BN_CLICKED) { ShowWindow(hwnd,SW_MINIMIZE); return 0; }
        if (LOWORD(wp)==ID_MAXIMIZE && HIWORD(wp)==BN_CLICKED) { ShowWindow(hwnd,IsZoomed(hwnd)?SW_RESTORE:SW_MAXIMIZE); return 0; }
        if (LOWORD(wp)==ID_CLOSE && HIWORD(wp)==BN_CLICKED) { PostMessageW(hwnd,WM_CLOSE,0,0); return 0; }
        break;
    case WM_OCR_DONE: {
        std::unique_ptr<GuiResult> result(reinterpret_cast<GuiResult*>(lp));
        g->loading=false;
        if (result->error.empty()) {
            g->result=utf8_to_wide(result->text);
            SetWindowTextW(g->edit,edit_text(g->result).c_str());
            ShowWindow(g->edit,g->result.empty()?SW_HIDE:SW_SHOW);
            ShowWindow(g->display,g->result.empty()?SW_HIDE:SW_SHOW);
            ShowWindow(g->empty,g->result.empty()?SW_SHOW:SW_HIDE);
            EnableWindow(g->copy,!g->result.empty());
        } else {
            std::wstring error=L"识别失败："+utf8_to_wide(result->error);
            SetWindowTextW(g->edit,error.c_str());
        }
        sync_scroll(g); InvalidateRect(hwnd,nullptr,TRUE); return 0;
    }
    case WM_OCR_SCROLL: sync_scroll(g); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC window_dc=BeginPaint(hwnd,&ps); RECT r; GetClientRect(hwnd,&r);
        HDC buffer=CreateCompatibleDC(window_dc);
        HBITMAP surface=r.right>0 && r.bottom>0?CreateCompatibleBitmap(window_dc,r.right,r.bottom):nullptr;
        HGDIOBJ previous=nullptr; HDC dc=window_dc;
        if (buffer && surface) { previous=SelectObject(buffer,surface); dc=buffer; }
        int split=std::max(0,int(r.right)-286);
        RECT title{0,0,r.right,TITLE_HEIGHT}, left{0,TITLE_HEIGHT,split,r.bottom}, right{split,TITLE_HEIGHT,r.right,r.bottom};
        HBRUSH title_bg=CreateSolidBrush(RGB(236,236,236)); FillRect(dc,&title,title_bg); DeleteObject(title_bg);
        SetBkMode(dc,TRANSPARENT); SetTextColor(dc,RGB(35,35,35)); auto oldfont=SelectObject(dc,g->text_font);
        RECT label{15,0,std::max(15,int(r.right)-145),TITLE_HEIGHT};
        DrawTextW(dc,L"ocr识别结果",-1,&label,DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS); SelectObject(dc,oldfont);
        HBRUSH bg=CreateSolidBrush(RGB(247,247,247)); FillRect(dc,&left,bg); DeleteObject(bg);
        FillRect(dc,&right,g->white);
        HPEN pen=CreatePen(PS_SOLID,1,RGB(232,232,232)); auto oldpen=SelectObject(dc,pen);
        MoveToEx(dc,0,TITLE_HEIGHT-1,nullptr); LineTo(dc,r.right,TITLE_HEIGHT-1);
        MoveToEx(dc,split,TITLE_HEIGHT,nullptr); LineTo(dc,split,r.bottom);
        MoveToEx(dc,split,r.bottom-52,nullptr); LineTo(dc,r.right,r.bottom-52);
        SelectObject(dc,oldpen); DeleteObject(pen);
        if (split>0 && r.bottom>TITLE_HEIGHT && !g->pixels32.empty()) {
            double scale=preview_scale(*g,split,r.bottom-TITLE_HEIGHT);
            int iw=std::max(1,int(g->image.w*scale)), ih=std::max(1,int(g->image.h*scale));
            int x=(split-iw)/2+int(std::round(g->image_offset_x)), y=TITLE_HEIGHT+(r.bottom-TITLE_HEIGHT-ih)/2+int(std::round(g->image_offset_y));
            BITMAPINFO bi{}; bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth=g->image.w;
            bi.bmiHeader.biHeight=-static_cast<LONG>(g->image.h); bi.bmiHeader.biPlanes=1; bi.bmiHeader.biBitCount=32; bi.bmiHeader.biCompression=BI_RGB;
            SetStretchBltMode(dc,HALFTONE); SetBrushOrgEx(dc,0,0,nullptr);
            int saved=SaveDC(dc); if (saved) IntersectClipRect(dc,left.left,left.top,left.right,left.bottom);
            StretchDIBits(dc,x,y,iw,ih,0,0,g->image.w,g->image.h,g->pixels32.data(),&bi,DIB_RGB_COLORS,SRCCOPY);
            if (saved) RestoreDC(dc,saved);
        }
        if (g->loading && split>0 && r.bottom>TITLE_HEIGHT) {
            int content_height=r.bottom-TITLE_HEIGHT;
            HDC mem=CreateCompatibleDC(dc); HBITMAP bitmap=CreateCompatibleBitmap(dc,split,content_height);
            if (mem && bitmap) {
                auto old=SelectObject(mem,bitmap); HBRUSH overlay=CreateSolidBrush(RGB(235,235,235));
                RECT overlay_rect{0,0,split,content_height}; FillRect(mem,&overlay_rect,overlay); DeleteObject(overlay);
                BLENDFUNCTION blend{AC_SRC_OVER,0,170,0}; AlphaBlend(dc,0,TITLE_HEIGHT,split,content_height,mem,0,0,split,content_height,blend);
                SelectObject(mem,old);
            }
            if (bitmap) DeleteObject(bitmap); if (mem) DeleteDC(mem);
            SetBkMode(dc,TRANSPARENT); SetTextColor(dc,RGB(105,105,105)); auto old=SelectObject(dc,g->text_font);
            DrawTextW(dc,L"识别中...",-1,&left,DT_CENTER|DT_VCENTER|DT_SINGLELINE); SelectObject(dc,old);
        }
        if (split>=64 && r.bottom-TITLE_HEIGHT>=36 && !g->pixels32.empty()) {
            constexpr int badge_width=64, badge_height=24;
            int x=(split-badge_width)/2, y=r.bottom-badge_height-12;
            wchar_t percentage[32];
            swprintf(percentage,32,L"%d%%",static_cast<int>(std::round(preview_scale(*g,split,r.bottom-TITLE_HEIGHT)*100.0)));
            HDC overlay=CreateCompatibleDC(dc); HBITMAP bitmap=CreateCompatibleBitmap(dc,badge_width,badge_height);
            if (overlay && bitmap) {
                auto old=SelectObject(overlay,bitmap);
                RECT bounds{0,0,badge_width,badge_height}; HBRUSH fill=CreateSolidBrush(RGB(50,50,50));
                FillRect(overlay,&bounds,fill); DeleteObject(fill);
                auto font=SelectObject(overlay,g->small_font); SetBkMode(overlay,TRANSPARENT); SetTextColor(overlay,RGB(255,255,255));
                DrawTextW(overlay,percentage,-1,&bounds,DT_CENTER|DT_VCENTER|DT_SINGLELINE); SelectObject(overlay,font);
                BLENDFUNCTION blend{AC_SRC_OVER,0,153,0};
                AlphaBlend(dc,x,y,badge_width,badge_height,overlay,0,0,badge_width,badge_height,blend);
                SelectObject(overlay,old);
            }
            if (bitmap) DeleteObject(bitmap); if (overlay) DeleteDC(overlay);
        }
        if (dc==buffer) { BitBlt(window_dc,0,0,r.right,r.bottom,buffer,0,0,SRCCOPY); SelectObject(buffer,previous); }
        if (surface) DeleteObject(surface); if (buffer) DeleteDC(buffer);
        EndPaint(hwnd,&ps); return 0;
    }
    case WM_DESTROY:
        if (g->text_font) DeleteObject(g->text_font);
        if (g->result_font) DeleteObject(g->result_font);
        if (g->small_font) DeleteObject(g->small_font);
        if (g->icon_font) DeleteObject(g->icon_font);
        if (g->white) DeleteObject(g->white);
        PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}

static int show_ocr_window(Image image, const std::wstring& model, const std::wstring& output, const fs::path& dir) {
    HMODULE rich_edit=LoadLibraryW(L"Msftedit.dll");
    if (!rich_edit) throw std::runtime_error("Cannot load Windows rich text control");
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);
    auto g=std::make_shared<GuiData>();
    g->image=std::move(image); g->model=model; g->output=output; g->dir=dir;
    g->pixels32.resize(size_t(g->image.w)*g->image.h*4);
    for (size_t i=0; i<size_t(g->image.w)*g->image.h; ++i) {
        g->pixels32[i*4]=g->image.data[i*3]; g->pixels32[i*4+1]=g->image.data[i*3+1];
        g->pixels32[i*4+2]=g->image.data[i*3+2]; g->pixels32[i*4+3]=255;
    }
    HINSTANCE instance=GetModuleHandleW(nullptr);
    WNDCLASSW wc{}; wc.lpfnWndProc=ocr_window_proc; wc.hInstance=instance; wc.lpszClassName=L"NativeOcrWindow";
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW); wc.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_WINDOW+1); wc.style=CS_DBLCLKS;
    if (!RegisterClassW(&wc)) throw std::runtime_error("Cannot register GUI window");
    WNDCLASSW scroll_class{}; scroll_class.lpfnWndProc=ocr_scroll_proc; scroll_class.hInstance=instance;
    scroll_class.lpszClassName=L"OcrScrollbar"; scroll_class.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    if (!RegisterClassW(&scroll_class)) throw std::runtime_error("Cannot register scrollbar");
    WNDCLASSW display_class{}; display_class.lpfnWndProc=ocr_display_proc; display_class.hInstance=instance;
    display_class.lpszClassName=L"OcrTextDisplay"; display_class.hCursor=LoadCursorW(nullptr,IDC_IBEAM); display_class.style=CS_DBLCLKS;
    if (!RegisterClassW(&display_class)) throw std::runtime_error("Cannot register text display");
    WNDCLASSW menu_class{}; menu_class.lpfnWndProc=ocr_menu_proc; menu_class.hInstance=instance;
    menu_class.lpszClassName=L"OcrTextMenu"; menu_class.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    if (!RegisterClassW(&menu_class)) throw std::runtime_error("Cannot register context menu");
    WNDCLASSW tooltip_class{}; tooltip_class.lpfnWndProc=ocr_tooltip_proc; tooltip_class.hInstance=instance;
    tooltip_class.lpszClassName=L"OcrTooltip"; tooltip_class.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    if (!RegisterClassW(&tooltip_class)) throw std::runtime_error("Cannot register tooltip");
    HWND window=CreateWindowExW(WS_EX_APPWINDOW,wc.lpszClassName,L"ocr识别结果",
        WS_POPUP|WS_MINIMIZEBOX|WS_MAXIMIZEBOX|WS_SYSMENU|WS_CLIPCHILDREN,
        CW_USEDEFAULT,CW_USEDEFAULT,1100,800,nullptr,nullptr,instance,g.get());
    if (!window) throw std::runtime_error("Cannot create GUI window");
    g->window=window;
    ShowWindow(window,SW_SHOW); UpdateWindow(window);
    auto worker=new std::shared_ptr<GuiData>(g);
    HANDLE thread=CreateThread(nullptr,0,gui_worker,worker,0,nullptr);
    if (!thread) { delete worker; DestroyWindow(window); throw std::runtime_error("Cannot start OCR thread"); }
    CloseHandle(thread);
    MSG msg;
    while (GetMessageW(&msg,nullptr,0,0)>0) {
        if (msg.message==WM_KEYDOWN && msg.wParam==VK_ESCAPE) { PostMessageW(window,WM_CLOSE,0,0); continue; }
        if (!IsDialogMessageW(window,&msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    FreeLibrary(rich_edit);
    return 0;
}
