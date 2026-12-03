#include <windows.h>
#include <shellapi.h>
#include <objidl.h>
#include <gdiplus.h>
#include <uiautomation.h>
#include <wrl/client.h>
#include <windowsx.h>
#include <algorithm>
#include <thread>
#include <memory>
#include <optional>
#include <cmath>
#include <cstring>
#include "firebase.hpp"
#include "qrcodegen.hpp"
using namespace Gdiplus;
using Microsoft::WRL::ComPtr;
using namespace std::chrono;

namespace {
constexpr UINT TRAY=WM_APP+1,DONE=WM_APP+2,REPOSITION=WM_APP+3,TIMESYNC=WM_APP+4;
constexpr UINT REFRESH=1,LAYOUT=2,EXPIRY=3,ANIMATE=4;

HWND host{},widget{},popup{}; 
HICON trayIcon{}; 
UINT taskbarCreated{}; 
HWINEVENTHOOK hook{}; 
Config config; 
Result state; 
TimeSync timeSync{}; 
std::jthread worker; 
bool busy=false,closing=false,hover=false;
unsigned animationFrame=0; 
unsigned failures=0; 
ULONG_PTR gdip{}; 
int dpi=96; 
RECT anchor{}; 
bool timeSynced=false;

// Cache for QR Code
std::optional<qrcodegen::QrCode> cachedQR;
std::string cachedQRUrl;

// Last rendered state to prevent flickering
std::wstring lastRenderedPin;
std::wstring lastRenderedStatus;
bool lastRenderedUsable = false;

int px(int n){return MulDiv(n,dpi,96);}
std::wstring wpin(){return state.pin.empty()?L"----":std::wstring(state.pin.begin(),state.pin.end());}
sys_seconds synced_now(){return timeSync.time + hours{3} + duration_cast<seconds>(steady_clock::now()-timeSync.anchor);}
bool usable(){return timeSynced && valid_pin(state.pin)&&synced_now()<state.expires;}
std::string url(){return "https://fisk.limosin.com.br/#/?pin="+state.pin;}

bool light(bool system){
    DWORD v=1,n=sizeof v;
    RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 system?L"SystemUsesLightTheme":L"AppsUseLightTheme",RRF_RT_REG_DWORD,nullptr,&v,&n);
    return v!=0;
}

Color color(DWORD rgb){return Color(255,GetRValue(rgb),GetGValue(rgb),GetBValue(rgb));}

struct Palette{Color fg,muted,bg,border,hover;};

Palette palette(bool system){
    HIGHCONTRASTW hc{sizeof hc};
    if(SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof hc,&hc,0)&&(hc.dwFlags&HCF_HIGHCONTRASTON))
        return {color(GetSysColor(COLOR_WINDOWTEXT)),color(GetSysColor(COLOR_WINDOWTEXT)),
                color(GetSysColor(COLOR_WINDOW)),color(GetSysColor(COLOR_WINDOWTEXT)),
                color(GetSysColor(COLOR_HIGHLIGHT))};
    
    if(light(system))
        return {Color(255,28,25,23),Color(255,120,113,108),Color(255,255,255,255),
                Color(255,231,229,228),Color(30,0,0,0)};
    
    return {Color(255,250,250,249),Color(255,186,180,176),Color(255,28,25,23),
            Color(255,68,64,60),Color(45,255,255,255)};
}

void text(Graphics& g,const std::wstring& s,float x,float y,float w,float h,float size,Color c,bool bold=false,bool center=false){
    Font f(L"Segoe UI",size,bold?FontStyleBold:FontStyleRegular,UnitPixel);
    SolidBrush b(c);
    StringFormat fmt;
    fmt.SetAlignment(center?StringAlignmentCenter:StringAlignmentNear);
    fmt.SetLineAlignment(StringAlignmentCenter);
    fmt.SetFormatFlags(StringFormatFlagsNoWrap);
    g.DrawString(s.c_str(),-1,&f,RectF(x,y,w,h),&fmt,&b);
}

void roundrect(Graphics& g,Color c,float x,float y,float w,float h,float r){
    GraphicsPath p;
    float d=2*r;
    p.AddArc(x,y,d,d,180,90);
    p.AddArc(x+w-d,y,d,d,270,90);
    p.AddArc(x+w-d,y+h-d,d,d,0,90);
    p.AddArc(x,y+h-d,d,d,90,90);
    p.CloseFigure();
    SolidBrush b(c);
    g.FillPath(&b,&p);
}

void logo(Graphics& g,float x,float y,float size){
    float hs[]={.25f,.55f,.85f,.48f,.24f};
    for(int i=0;i<5;++i){
        float h=hs[i]*size;
        roundrect(g,Color(255,200,16,46),x+i*size/5,y+(size-h)/2,size*.11f,h,size*.055f);
    }
}

void loading_dots(Graphics& g,float x,float y,float size){
    static constexpr float wave[]={0.0f,-1.0f,-2.0f,-1.0f,0.0f,1.0f};
    SolidBrush brush(Color(255,255,255,255));
    for(unsigned i=0;i<3;++i){
        float offset=wave[(animationFrame+6-i*2)%6]*size*0.55f;
        g.FillEllipse(&brush,x+i*size*2.1f,y+offset,size,size);
    }
}

void paint_layer(HWND hwnd,bool pop){
    RECT r{};
    GetWindowRect(hwnd,&r);
    int width=r.right-r.left,height=r.bottom-r.top;
    if(width<=0||height<=0)return;
    
    BITMAPINFO bi{};
    bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth=width;
    bi.bmiHeader.biHeight=-height;
    bi.bmiHeader.biPlanes=1;
    bi.bmiHeader.biBitCount=32;
    bi.bmiHeader.biCompression=BI_RGB;
    
    void* bits=nullptr;
    HDC dc=CreateCompatibleDC(nullptr);
    if(!dc)return;
    
    HBITMAP bmp=CreateDIBSection(dc,&bi,DIB_RGB_COLORS,&bits,nullptr,0);
    if(!bmp){DeleteDC(dc);return;}
    
    auto old=SelectObject(dc,bmp);
    
    {
        Bitmap image(width,height,width*4,PixelFormat32bppPARGB,static_cast<BYTE*>(bits));
        Graphics g(&image);
        g.Clear(Color(0,0,0,0));
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        g.ScaleTransform(float(dpi)/96,float(dpi)/96);
        
        float W=float(width)*96/dpi,H=float(height)*96/dpi;
        auto p=palette(!pop);
        
        if(!pop){
            // Widget refinements: smaller logo (18 DIP), larger domain (12 DIP), better spacing
            if(hover)roundrect(g,p.hover,1,1,W-2,H-2,5);
            
            float logoSize=18;
            float logoY=(H-logoSize)/2;
            logo(g,6,logoY,logoSize);
            
            float textX=6+logoSize+8; // 8 DIP spacing
            float pinSize=17;
            float domainSize=12;
            
            // Calculate text block height
            float textBlockHeight=pinSize+domainSize+2;
            float textBlockY=(H-textBlockHeight)/2;
            
            // PIN - keep size, bold
            if(busy&&!usable()) loading_dots(g,textX,textBlockY+7,4);
            else text(g,L"PIN "+(usable()?wpin():L"----"),textX,textBlockY,W-textX-6,pinSize,pinSize,p.fg,true);
            
            // Domain - increased size and improved contrast
            text(g,L"fisk.limosin.com.br",textX,textBlockY+pinSize+2,W-textX-6,domainSize,domainSize,p.muted);
        }
        else{
            roundrect(g,p.border,0,0,W,H,12);
            roundrect(g,p.bg,1,1,W-2,H-2,11);
            logo(g,16,15,25);
            text(g,L"Fisk Media",50,12,W-65,32,17,p.fg,true);
            text(g,L"PIN de acesso",12,50,W-24,20,12,p.muted,false,true);
            if(busy&&!usable()) loading_dots(g,(W-31)/2,87,6);
            else text(g,usable()?wpin():L"----",12,72,W-24,36,28,p.fg,true,true);
            
            if(usable()){
                // Use cached QR if available and URL hasn't changed
                auto currentUrl=url();
                if(!cachedQR.has_value() || cachedQRUrl!=currentUrl){
                    cachedQR=qrcodegen::QrCode::encodeText(currentUrl.c_str(),qrcodegen::QrCode::Ecc::MEDIUM);
                    cachedQRUrl=currentUrl;
                }
                
                auto& qr=cachedQR.value();
                int n=qr.getSize(),scale=std::max(1,px(188)/(n+8)),side=(n+8)*scale;
                g.ResetTransform();
                g.SetSmoothingMode(SmoothingModeNone);
                SolidBrush white(Color(255,255,255,255)),black(Color(255,0,0,0));
                int x=(width-side)/2,y=px(108);
                g.FillRectangle(&white,x,y,side,side);
                for(int j=0;j<n;++j)
                    for(int i=0;i<n;++i)
                        if(qr.getModule(i,j))
                            g.FillRectangle(&black,x+(i+4)*scale,y+(j+4)*scale,scale,scale);
                g.ScaleTransform(float(dpi)/96,float(dpi)/96);
                g.SetSmoothingMode(SmoothingModeAntiAlias);
            }else{
                text(g,L"PIN indisponível",12,160,W-24,40,14,p.muted,false,true);
            }
            
            text(g,L"Escaneie para acessar a biblioteca",8,296,W-16,23,12,p.muted,false,true);
            roundrect(g,usable()?Color(255,200,16,46):p.border,16,327,W-32,36,7);
            text(g,L"Acessar Fisk Media",16,327,W-32,36,13,usable()?Color(255,255,255,255):p.muted,true,true);
            text(g,state.status,8,373,W-16,22,11,p.muted,false,true);
        }
    }
    
    POINT dest{r.left,r.top},src{};
    SIZE size{width,height};
    BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
    UpdateLayeredWindow(hwnd,nullptr,&dest,&size,dc,&src,0,&blend,ULW_ALPHA);
    SelectObject(dc,old);
    DeleteObject(bmp);
    DeleteDC(dc);
}

void tray_update(bool add=false){
    NOTIFYICONDATAW n{sizeof n};
    n.hWnd=host;
    n.uID=1;
    n.uFlags=NIF_ICON|NIF_MESSAGE|NIF_TIP;
    n.hIcon=trayIcon;
    n.uCallbackMessage=TRAY;
    auto s=L"Fisk Media | "+(usable()?wpin():L"----")+L" | "+state.status;
    wcsncpy_s(n.szTip,s.c_str(),_TRUNCATE);
    Shell_NotifyIconW(add?NIM_ADD:NIM_MODIFY,&n);
}

void repaint(){
    // Anti-flickering: only repaint if content actually changed
    bool currentUsable=usable();
    auto currentPin=wpin();
    auto currentStatus=state.status;
    
    bool needsRepaint=(currentPin!=lastRenderedPin)||
                      (currentStatus!=lastRenderedStatus)||
                      (currentUsable!=lastRenderedUsable);
    
    tray_update();
    
    if(needsRepaint){
        lastRenderedPin=currentPin;
        lastRenderedStatus=currentStatus;
        lastRenderedUsable=currentUsable;
        
        if(IsWindowVisible(widget))paint_layer(widget,false);
        if(IsWindowVisible(popup))paint_layer(popup,true);
    }
}

struct RefreshResult { Result result; TimeSync time{}; bool synced=false; };

void refresh(){
    if(busy||closing)return;
    busy=true;
    animationFrame=0;
    if(!usable()) SetTimer(host,ANIMATE,130,nullptr);
    
    // Don't update status to "Sincronizando..." if we already have a valid PIN
    if(!usable()){
        state.status=L"Sincronizando...";
        repaint();
    }
    
    const auto previousTime=timeSync;
    const bool havePreviousTime=timeSynced;
    worker=std::jthread([previousTime,havePreviousTime]{
        auto p=std::make_unique<RefreshResult>();
        try{
            auto timeFuture=std::async(std::launch::async,[previousTime,havePreviousTime]{
                try { return sync_external_time(); }
                catch(...) {
                    if(havePreviousTime && steady_clock::now()-previousTime.anchor < hours{6}) {
                        log_diagnostic(L"Using previous synchronized time after time service failure");
                        return previousTime;
                    }
                    throw;
                }
            }).share();
            p->result=fetch_pin(config,timeFuture);
            p->time=timeFuture.get();
            p->synced=true;
        }catch(const std::exception& e){
            p->result.status=L"Falha de horário ou rede";
            std::string msg(e.what());
            log_diagnostic(L"Refresh: "+std::wstring(msg.begin(),msg.end()));
        }catch(...){
            p->result.status=L"Falha de sincronização";
        }
        if(PostMessageW(host,DONE,0,reinterpret_cast<LPARAM>(p.get()))) p.release();
    });
}

void expire_timer(){
    KillTimer(host,EXPIRY);
    if(usable()){
        auto ms=duration_cast<milliseconds>(state.expires-synced_now()).count();
        SetTimer(host,EXPIRY,UINT(std::clamp<long long>(ms,100LL,86400000LL)),nullptr);
    }
}

void hide_pop(){ShowWindow(popup,SW_HIDE);}

void open_site(){
    if(usable()){
        auto u=url();
        std::wstring s(u.begin(),u.end());
        ShellExecuteW(nullptr,L"open",s.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
    }
}

void copy_pin(){
    if(!usable()||!OpenClipboard(host))return;
    auto s=wpin();
    auto h=GlobalAlloc(GMEM_MOVEABLE,(s.size()+1)*sizeof(wchar_t));
    if(h){
        auto p=GlobalLock(h);
        if(p){
            memcpy(p,s.c_str(),(s.size()+1)*sizeof(wchar_t));
            GlobalUnlock(h);
            EmptyClipboard();
            if(SetClipboardData(CF_UNICODETEXT,h))h=nullptr;
        }
        if(h)GlobalFree(h);
    }
    CloseClipboard();
}

struct OccupiedArea { RECT area; HWND tray; bool occupied=false; bool checked=false; };
bool is_task_list_window(HWND window){
    wchar_t name[128]{};
    if(!GetClassNameW(window,name,128))return false;
    return wcscmp(name,L"MSTaskListWClass")==0 || wcscmp(name,L"MSTaskSwWClass")==0;
}
BOOL CALLBACK check_child(HWND child, LPARAM value){
    auto& data=*reinterpret_cast<OccupiedArea*>(value);
    if(child==widget || child==data.tray || (data.tray&&IsChild(data.tray,child))) return TRUE;
    wchar_t name[128]{}; GetClassNameW(child,name,128);
    const bool taskList=is_task_list_window(child);
    if(!taskList&&!IsWindowVisible(child))return TRUE;
    if(!taskList && wcscmp(name,L"Start")!=0 && wcscmp(name,L"Button")!=0) return TRUE;
    if(!taskList){
        RECT bounds{}, overlap{};
        if(IsWindowEnabled(child) && GetWindowRect(child,&bounds) && IntersectRect(&overlap,&data.area,&bounds)) data.occupied=true;
        return data.occupied?FALSE:TRUE;
    }
    data.checked=true;
    ComPtr<IUIAutomation> automation;
    ComPtr<IUIAutomationElement> root;
    ComPtr<IUIAutomationCondition> buttons;
    ComPtr<IUIAutomationCacheRequest> cache;
    ComPtr<IUIAutomationElementArray> elements;
    VARIANT type{}; type.vt=VT_I4; type.lVal=UIA_ButtonControlTypeId;
    if(FAILED(CoCreateInstance(CLSID_CUIAutomation,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&automation))) ||
       FAILED(automation->ElementFromHandle(child,&root)) || !root ||
       FAILED(automation->CreatePropertyCondition(UIA_ControlTypePropertyId,type,&buttons)) ||
       FAILED(automation->CreateCacheRequest(&cache)) ||
       FAILED(cache->AddProperty(UIA_BoundingRectanglePropertyId)) ||
       FAILED(cache->AddProperty(UIA_IsOffscreenPropertyId)) ||
       FAILED(root->FindAllBuildCache(TreeScope_Descendants,buttons.Get(),cache.Get(),&elements)) || !elements){
        log_diagnostic(L"Widget geometry: cannot inspect taskbar buttons");
        log_diagnostic(L"Widget geometry: UI Automation unavailable; using taskbar geometry fallback");
        return TRUE;
    }
    int count=0; elements->get_Length(&count);
    for(int i=0;i<count;++i){
        ComPtr<IUIAutomationElement> e; RECT bounds{}, overlap{}; BOOL offscreen=TRUE;
        if(FAILED(elements->GetElement(i,&e)) || !e ||
           FAILED(e->get_CachedIsOffscreen(&offscreen)) ||
           FAILED(e->get_CachedBoundingRectangle(&bounds))){
            log_diagnostic(L"Widget geometry: incomplete taskbar button data; using taskbar geometry fallback");
            return TRUE;
        }
        if(!offscreen && IntersectRect(&overlap,&data.area,&bounds)){
            log_diagnostic(L"Widget geometry: taskbar button overlaps target");
            data.occupied=true; return FALSE;
        }
    }
    return TRUE;
}
HWND find_taskbar_descendant(HWND parent,const wchar_t* name);
bool free_region(HWND bar,RECT r){
    OccupiedArea data{r,find_taskbar_descendant(bar,L"TrayNotifyWnd")};
    EnumChildWindows(bar,check_child,reinterpret_cast<LPARAM>(&data));
    if(!data.checked)log_diagnostic(L"Widget geometry: taskbar button list unavailable; using taskbar geometry fallback");
    return !data.occupied;
}

struct FindClassData { const wchar_t* name; HWND found; };
BOOL CALLBACK find_descendant_class(HWND child,LPARAM value){
    auto& data=*reinterpret_cast<FindClassData*>(value);
    wchar_t name[128]{};
    if(GetClassNameW(child,name,128)&&wcscmp(name,data.name)==0){data.found=child;return FALSE;}
    return TRUE;
}
HWND find_taskbar_descendant(HWND parent,const wchar_t* name){
    HWND direct=FindWindowExW(parent,nullptr,name,nullptr);
    if(direct)return direct;
    FindClassData data{name,nullptr};
    EnumChildWindows(parent,find_descendant_class,reinterpret_cast<LPARAM>(&data));
    return data.found;
}

void visibility(bool show,const wchar_t* reason){
    static std::wstring lastReason;
    if(lastReason!=reason){log_diagnostic(std::wstring(L"Widget visibility: ")+(show?L"show: ":L"hide: ")+reason); lastReason=reason;}
    if(IsWindowVisible(widget)!=show) ShowWindow(widget,show?SW_SHOWNOACTIVATE:SW_HIDE);
}

bool taskbar_above_widget(HWND bar){
    for(HWND current=GetWindow(widget,GW_HWNDPREV);current;current=GetWindow(current,GW_HWNDPREV))
        if(current==bar) return true;
    return false;
}

void position(){
    if(!config.overlay){visibility(false,L"overlay disabled in config"); return;}
    
    HWND bar=FindWindowW(L"Shell_TrayWnd",nullptr);
    if(!bar||!IsWindowVisible(bar)){
        visibility(false,L"taskbar unavailable");
        return;
    }
    
    APPBARDATA abd{sizeof abd};
    if(SHAppBarMessage(ABM_GETSTATE,&abd)&ABS_AUTOHIDE){
        visibility(false,L"taskbar autohide");
        return;
    }
    
    RECT b{},t{};
    APPBARDATA taskbarPosition{sizeof taskbarPosition};
    if(!SHAppBarMessage(ABM_GETTASKBARPOS,&taskbarPosition)||
       IsRectEmpty(&taskbarPosition.rc))GetWindowRect(bar,&b);
    else b=taskbarPosition.rc;
    auto notify=find_taskbar_descendant(bar,L"TrayNotifyWnd");
    if(!notify||IsRectEmpty(&b)||!GetWindowRect(notify,&t)){
        visibility(false,L"tray geometry unavailable");
        return;
    }
    
    dpi=GetDpiForWindow(bar);
    if(b.right-b.left<b.bottom-b.top||b.bottom-b.top<px(34)){
        visibility(false,L"unsupported taskbar dimensions");
        return;
    }
    
    auto fg=GetForegroundWindow();
    if(fg&&fg!=popup&&fg!=widget&&fg!=bar){
        RECT f{};
        MONITORINFO mi{sizeof mi};
        if(GetWindowRect(fg,&f)&&
           GetMonitorInfoW(MonitorFromWindow(fg,MONITOR_DEFAULTTONEAREST),&mi)&&
           f.left<=mi.rcMonitor.left&&f.top<=mi.rcMonitor.top&&
           f.right>=mi.rcMonitor.right&&f.bottom>=mi.rcMonitor.bottom){
            visibility(false,L"fullscreen foreground");
            return;
        }
    }
    
    // Refined width calculation: logo(18) + spacing(8) + text(~90) + margin(12) = ~128
    HDC measureDC=GetDC(nullptr);
    Graphics measure(measureDC);
    Font domainFont(L"Segoe UI",float(px(12)),FontStyleRegular,UnitPixel);
    RectF bounds;
    measure.MeasureString(L"fisk.limosin.com.br",-1,&domainFont,PointF(0,0),&bounds);
    int widgetWidth=px(6+18+8+6)+int(std::ceil(bounds.Width));
    ReleaseDC(nullptr,measureDC);
    RECT r{t.left-widgetWidth-px(2),b.top,t.left-px(2),b.bottom};
    
    if(r.left<b.left||!free_region(bar,r)){
        visibility(false,L"taskbar area occupied or outside bounds");
        return;
    }
    
    // Anti-flickering: only reposition if actually needed
    if(anchor.left!=r.left||anchor.top!=r.top||
       anchor.right!=r.right||anchor.bottom!=r.bottom||
       !IsWindowVisible(widget)){
        
        anchor=r;
        SetWindowPos(widget,HWND_TOPMOST,r.left,r.top,r.right-r.left,r.bottom-r.top,
                     SWP_NOACTIVATE|SWP_NOREDRAW);
        paint_layer(widget,false);
        visibility(true,L"taskbar geometry available");
    }
    // ShowWindow can place an already-topmost taskbar ahead of the widget.
    // Reassert the ordering only when Explorer actually covers it.
    if(taskbar_above_widget(bar)){
        SetWindowPos(widget,HWND_TOPMOST,0,0,0,0,
                     SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
        log_diagnostic(L"Widget raised above taskbar");
    }
}

void toggle_pop(){
    if(IsWindowVisible(popup)){
        hide_pop();
        return;
    }
    
    // Pre-generate QR code if not cached
    if(usable()){
        auto currentUrl=url();
        if(!cachedQR.has_value()||cachedQRUrl!=currentUrl){
            cachedQR=qrcodegen::QrCode::encodeText(currentUrl.c_str(),qrcodegen::QrCode::Ecc::MEDIUM);
            cachedQRUrl=currentUrl;
        }
    }
    
    RECT r{};
    if(IsWindowVisible(widget))
        GetWindowRect(widget,&r);
    else{
        NOTIFYICONIDENTIFIER ni{sizeof ni};
        ni.hWnd=host;
        ni.uID=1;
        if(FAILED(Shell_NotifyIconGetRect(&ni,&r))){
            POINT p;
            GetCursorPos(&p);
            r={p.x,p.y,p.x,p.y};
        }
    }
    
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(MonitorFromRect(&r,MONITOR_DEFAULTTONEAREST),&mi);
    dpi=GetDpiForWindow(IsWindowVisible(widget)?widget:FindWindowW(L"Shell_TrayWnd",nullptr));
    if(!dpi)dpi=96;
    
    int w=px(280),h=px(406);
    int x=int(std::clamp<LONG>(r.right-w,mi.rcWork.left,std::max(mi.rcWork.left,mi.rcWork.right-w)));
    int y=r.top-h-px(8);
    if(y<mi.rcWork.top)y=r.bottom+px(8);
    y=int(std::clamp<LONG>(LONG(y),mi.rcWork.top,std::max(mi.rcWork.top,mi.rcWork.bottom-h)));
    
    SetWindowPos(popup,HWND_TOPMOST,x,y,w,h,0);
    paint_layer(popup,true);
    ShowWindow(popup,SW_SHOW);
    SetForegroundWindow(popup);
    SetFocus(popup);
}

void menu(){
    HMENU m=CreatePopupMenu();
    AppendMenuW(m,MF_STRING|(usable()?0:MF_GRAYED),1,L"Acessar Fisk Media");
    AppendMenuW(m,MF_STRING|(usable()?0:MF_GRAYED),2,L"Copiar PIN");
    AppendMenuW(m,MF_STRING,3,L"Atualizar PIN");
    AppendMenuW(m,MF_STRING,4,L"Mostrar QR Code");
    AppendMenuW(m,MF_SEPARATOR,0,nullptr);
    AppendMenuW(m,MF_STRING,5,L"Sair");
    POINT p;
    GetCursorPos(&p);
    SetForegroundWindow(host);
    int id=TrackPopupMenu(m,TPM_RETURNCMD|TPM_RIGHTBUTTON,p.x,p.y,0,host,nullptr);
    DestroyMenu(m);
    PostMessageW(host,WM_NULL,0,0);
    switch(id){
        case 1:open_site();break;
        case 2:copy_pin();break;
        case 3:refresh();break;
        case 4:toggle_pop();break;
        case 5:PostMessageW(host,WM_CLOSE,0,0);break;
    }
}

void CALLBACK event_hook(HWINEVENTHOOK,DWORD,HWND,LONG,LONG,DWORD,DWORD){
    PostMessageW(host,REPOSITION,0,0);
}

LRESULT CALLBACK proc(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==taskbarCreated&&taskbarCreated){
        tray_update(true);
        position();
        return 0;
    }
    
    switch(m){
        case DONE:{
            std::unique_ptr<RefreshResult> completed(reinterpret_cast<RefreshResult*>(l));
            if(completed->synced){timeSync=completed->time; timeSynced=true;}
            Result* r=&completed->result;
            busy=false;
            KillTimer(host,ANIMATE);
            
            if(valid_pin(r->pin)){
                state=std::move(*r);
                failures=0;
                
                // Pre-generate QR code
                auto currentUrl=url();
                if(!cachedQR.has_value()||cachedQRUrl!=currentUrl){
                    cachedQR=qrcodegen::QrCode::encodeText(currentUrl.c_str(),qrcodegen::QrCode::Ecc::MEDIUM);
                    cachedQRUrl=currentUrl;
                }
            }else{
                state.status=r->status;
                if(!usable())state.pin.clear();
                ++failures;
            }
            
            SetTimer(host,REFRESH,failures?std::min(300000u,15000u*(1u<<std::min(failures,4u))):300000u,nullptr);
            expire_timer();
            repaint();
            position();
            return 0;
        }
        
        case TRAY:
            if(l==WM_LBUTTONUP)toggle_pop();
            else if(l==WM_RBUTTONUP)menu();
            return 0;
        
        case REPOSITION:
            if(config.overlay){
                // Explorer may raise the taskbar on focus changes. Restore the
                // widget immediately; leave geometry checks debounced.
                HWND bar=FindWindowW(L"Shell_TrayWnd",nullptr);
                if(bar && IsWindowVisible(widget) && taskbar_above_widget(bar))
                    SetWindowPos(widget,HWND_TOPMOST,0,0,0,0,
                                 SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
                SetTimer(host,LAYOUT,250,nullptr);
            }
            return 0;
        
        case WM_TIMER:
            if(w==ANIMATE){
                if(!busy||usable()) KillTimer(host,ANIMATE);
                else {
                    ++animationFrame;
                    if(IsWindowVisible(widget)) paint_layer(widget,false);
                    if(IsWindowVisible(popup)) paint_layer(popup,true);
                }
            }else if(w==LAYOUT){
                KillTimer(host,LAYOUT);
                position();
            }else if(w==REFRESH){
                KillTimer(host,REFRESH);
                refresh();
            }else if(w==EXPIRY){
                KillTimer(host,EXPIRY);
                if(!usable()){
                    state.pin.clear();
                    state.status=L"PIN expirado";
                    repaint();
                    refresh();
                }else{
                    expire_timer();
                }
            }
            return 0;
        
        case WM_SETTINGCHANGE:
        case WM_DISPLAYCHANGE:
        case WM_THEMECHANGED:
            if(h==host){
                position();
                repaint();
            }
            return 0;
        
        case WM_POWERBROADCAST:
            if(w==PBT_APMRESUMEAUTOMATIC){
                refresh();
                position();
            }
            return TRUE;
        
        case WM_MOUSEACTIVATE:
            if(h==widget)return MA_NOACTIVATE;
            break;

        case WM_SETCURSOR:
            if(h==widget && LOWORD(l)==HTCLIENT){
                SetCursor(LoadCursorW(nullptr,IDC_HAND));
                return TRUE;
            }
            break;
        
        case WM_MOUSEMOVE:
            if(h==widget&&!hover){
                hover=true;
                TRACKMOUSEEVENT t{sizeof t,TME_LEAVE,h,0};
                TrackMouseEvent(&t);
                paint_layer(h,false);
            }
            return 0;
        
        case WM_MOUSELEAVE:
            hover=false;
            if(h==widget)paint_layer(h,false);
            return 0;
        
        case WM_LBUTTONUP:
            if(h==widget)
                toggle_pop();
            else if(h==popup&&GET_Y_LPARAM(l)>=px(327)&&GET_Y_LPARAM(l)<=px(363)){
                open_site();
                hide_pop();
            }
            return 0;
        
        case WM_RBUTTONUP:
            menu();
            return 0;
        
        case WM_ACTIVATE:
            if(h==popup&&LOWORD(w)==WA_INACTIVE)
                hide_pop();
            break;
        
        case WM_KEYDOWN:
            if(h==popup){
                if(w==VK_ESCAPE)hide_pop();
                if(w==VK_RETURN){open_site();hide_pop();}
            }
            return 0;
        
        case WM_CLOSE:
            if(h==host){
                closing=true;
                KillTimer(host,REFRESH);
                KillTimer(host,EXPIRY);
                KillTimer(host,LAYOUT);
                KillTimer(host,ANIMATE);
                if(worker.joinable())worker.join();
                MSG pending;
                while(PeekMessageW(&pending,host,DONE,DONE,PM_REMOVE))
                    delete reinterpret_cast<RefreshResult*>(pending.lParam);
                while(PeekMessageW(&pending,host,TIMESYNC,TIMESYNC,PM_REMOVE))
                    delete reinterpret_cast<TimeSync*>(pending.lParam);
                NOTIFYICONDATAW n{sizeof n};
                n.hWnd=host;
                n.uID=1;
                Shell_NotifyIconW(NIM_DELETE,&n);
                DestroyWindow(h);
            }
            break;
        
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    
    return DefWindowProcW(h,m,w,l);
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int){
    HANDLE mutex=CreateMutexW(nullptr,FALSE,L"Local\\FiskMediaWidget.Singleton");
    if(!mutex)return 1;
    if(GetLastError()==ERROR_ALREADY_EXISTS){
        CloseHandle(mutex);
        return 0;
    }
    
    CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    GdiplusStartupInput input;
    if(GdiplusStartup(&gdip,&input,nullptr)!=Ok)return 1;
    
    try{
        config=load_config();
    }catch(...){
        state.status=L"Configuração inválida";
    }
    
    WNDCLASSEXW wc{sizeof wc};
    wc.hInstance=instance;
    wc.lpfnWndProc=proc;
    wc.lpszClassName=L"FiskMediaWidget.Native";
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    RegisterClassExW(&wc);
    
    host=CreateWindowExW(WS_EX_TOOLWINDOW,wc.lpszClassName,L"Fisk Media",WS_POPUP,
                        0,0,1,1,nullptr,nullptr,instance,nullptr);
    widget=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_LAYERED|WS_EX_NOACTIVATE,
                          wc.lpszClassName,L"Fisk PIN",WS_POPUP,
                          0,0,128,40,nullptr,nullptr,instance,nullptr);
    popup=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_LAYERED,wc.lpszClassName,
                         L"Fisk Media QR",WS_POPUP,
                         0,0,280,406,nullptr,nullptr,instance,nullptr);
    
    if(!host||!widget||!popup)return 1;
    
    trayIcon=LoadIconW(instance,MAKEINTRESOURCEW(101));
    if(!trayIcon)trayIcon=LoadIconW(nullptr,IDI_APPLICATION);
    
    taskbarCreated=RegisterWindowMessageW(L"TaskbarCreated");
    tray_update(true);
    
    if(config.overlay)
        hook=SetWinEventHook(EVENT_SYSTEM_FOREGROUND,EVENT_SYSTEM_FOREGROUND,
                            nullptr,event_hook,0,0,
                            WINEVENT_OUTOFCONTEXT|WINEVENT_SKIPOWNPROCESS);
    
    position();
    refresh();
    
    MSG msg;
    while(GetMessageW(&msg,nullptr,0,0)>0){
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    
    if(hook)UnhookWinEvent(hook);
    DestroyWindow(popup);
    DestroyWindow(widget);
    DestroyWindow(host);
    GdiplusShutdown(gdip);
    CoUninitialize();
    CloseHandle(mutex);
    return 0;
}
