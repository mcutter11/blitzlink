#pragma once
#include "session.hpp"
#include "upnp.hpp"
#include <commctrl.h>
#include <future>
#include <winhttp.h>

namespace dip {
inline std::string publicAddress(){
    struct Http {HINTERNET h; ~Http(){if(h) WinHttpCloseHandle(h);}};
    Http session{WinHttpOpen(L"HOI4-DirectIP/1",WINHTTP_ACCESS_TYPE_NO_PROXY,nullptr,nullptr,0)};
    if(!session.h || !WinHttpSetTimeouts(session.h,4000,4000,4000,4000)) return {};
    Http host{WinHttpConnect(session.h,L"api.ipify.org",INTERNET_DEFAULT_HTTPS_PORT,0)};
    if(!host.h) return {};
    Http request{WinHttpOpenRequest(host.h,L"GET",L"/",nullptr,nullptr,nullptr,WINHTTP_FLAG_SECURE)};
    DWORD flags=WINHTTP_DISABLE_REDIRECTS|WINHTTP_DISABLE_COOKIES|WINHTTP_DISABLE_AUTHENTICATION;
    DWORD code{},size=sizeof(code);
    if(!request.h || !WinHttpSetOption(request.h,WINHTTP_OPTION_DISABLE_FEATURE,&flags,sizeof(flags))
       || !WinHttpSendRequest(request.h,nullptr,0,nullptr,0,0,0)
       || !WinHttpReceiveResponse(request.h,nullptr)
       || !WinHttpQueryHeaders(request.h,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
                               nullptr,&code,&size,nullptr) || code!=200) return {};
    char s[32]{};DWORD used{},n{};
    do{
        if(used==sizeof(s) || !WinHttpReadData(request.h,s+used,sizeof(s)-used,&n)) return {};
        used+=n;
    }while(n);
    std::string ip(s,used);
    return publicIPv4(ip)?ip:std::string{};
}
struct Panel {
    Session& s;
    HWND window{},game{},tooltip{};
    AutoPort port;
    bool automatic=true;
    std::string routerStatus;
    DWORD thread{};
    bool expanded{},armed{},joining{},held{},lastHost{},lastActive{};
    Id candidate{},retry{},refresh{};
    int dpi=96;
    std::future<std::string> lookup;
    std::string address,lastStatus;
    Key hostingKey{};
    InviteKeys keys{};
    std::string cachedInvite;
    HCURSOR panelCursor{};
    bool reveal{},copyEnabled{};
    Id retryLookup{};
    bool staleLookup{};
    std::string (*fetchAddress)()=publicAddress;
    HFONT regular{},bold{},small{};
    HBRUSH field{};
    static constexpr COLORREF background=RGB(27,34,37),ink=RGB(16,22,25),
        cream=RGB(241,239,226),muted=RGB(178,192,194),gold=RGB(234,199,131),
        green=RGB(130,221,173),edge=RGB(64,78,81);
    enum {HostTab=501,JoinTab,Input,Action,Password,Copy,Stop,Hide,Upnp,HostPassword,ShowPassword};
    explicit Panel(Session& session):s(session){}
    ~Panel(){
        if(window && IsWindow(window)) DestroyWindow(window);
        for(auto f:{regular,bold,small}) if(f) DeleteObject(f);
        if(field) DeleteObject(field);
    }
    int px(int n)const{return MulDiv(n,dpi,96);}
    std::string value(int id){
        if(id==Password || id==HostPassword){
            wchar_t buf[256]{};
            int n=GetDlgItemTextW(window,id,buf,256);
            if(!n) return {};
            char utf8[1024]{};
            int len=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,buf,n,utf8,sizeof(utf8),nullptr,nullptr);
            SecureZeroMemory(buf,sizeof(buf));
            if(!len) throw std::runtime_error("Invalid password");
            std::string result(utf8,len);SecureZeroMemory(utf8,sizeof(utf8));return result;
        }
        char buf[256]{};GetDlgItemTextA(window,id,buf,sizeof(buf));return buf;
    }
    void set(int id,const std::string& text){
        if(value(id)!=text) SetDlgItemTextA(window,id,text.c_str());
    }
    bool copy(const std::string& text){
        if(text.empty() || !OpenClipboard(window)) return false;
        auto mem=GlobalAlloc(GMEM_MOVEABLE,text.size()+1);
        bool ok=false;
        if(auto p=GlobalLock(mem)){
            memcpy(p,text.c_str(),text.size()+1);GlobalUnlock(mem);
            ok=EmptyClipboard() && SetClipboardData(CF_TEXT,mem);
        }
        if(!ok && mem) GlobalFree(mem);
        CloseClipboard();return ok;
    }
    bool active()const{return s.hosting || s.me!=0;}
    void routerUpdate(){
        port.update(automatic && s.hosting && s.wire.port()==defaultPort,GetTickCount64());
        if(routerStatus!=port.message){
            routerStatus=port.message;
            if(window) InvalidateRect(window,nullptr,FALSE);
        }
    }
    bool prepareHost(){
        auto pass=value(HostPassword);
        if(!InviteKeys::validPassword(pass)){
            s.status="Use up to 24 characters or leave the password blank.";
            SetFocus(GetDlgItem(window,HostPassword));return false;
        }
        bool ok=keys.prepare(randomKey(),pass);
        SecureZeroMemory(pass.data(),pass.size());
        if(!ok){s.status="Could not prepare the invite. Try again.";return false;}
        cachedInvite.clear();set(HostPassword,"");reveal=false;
        armed=true;retry=0;s.status="Waiting for your HOI4 lobby. Use Multiplayer > Host.";
        return true;
    }
    void maskPasswords(){
        for(int id:{HostPassword,Password}){
            auto edit=GetDlgItem(window,id);
            SendMessageW(edit,EM_SETPASSWORDCHAR,reveal?0:0x25CF,0);
            InvalidateRect(edit,nullptr,TRUE);
        }
        set(ShowPassword,reveal?"Hide":"Show");
    }
    void sync(bool force=false){
        bool hosting=s.hosting && !joining;
        bool changed=force || lastHost!=hosting || lastActive!=active();
        if(changed){
            lastHost=hosting;lastActive=active();
            auto show=[&](int id,bool visible){
                ShowWindow(GetDlgItem(window,id),visible?SW_SHOWNA:SW_HIDE);
            };
            show(Copy,hosting);show(Action,joining || (!hosting && !armed));
            show(Password,joining);show(HostPassword,!joining && !hosting && !armed);
            show(ShowPassword,joining || (!hosting && !armed));show(Upnp,!joining);
            show(Input,joining);
            maskPasswords();
            MoveWindow(GetDlgItem(window,ShowPassword),px(358),px(joining?215:159),px(114),px(32),TRUE);
            MoveWindow(GetDlgItem(window,Action),px(joining?358:20),px(joining?159:210),
                       px(joining?114:452),px(32),TRUE);
            set(Action,joining?"Join":"Host");
            set(Upnp,automatic?"UPnP   ON":"UPnP   OFF");
            for(int id:{HostTab,JoinTab,Action,Upnp}) InvalidateRect(GetDlgItem(window,id),nullptr,FALSE);
        }
        // The invite can arrive asynchronously without a layout change.
        bool canCopy=hosting && hostingKey==s.key && !cachedInvite.empty();
        if(force || canCopy!=copyEnabled){
            copyEnabled=canCopy;
            EnableWindow(GetDlgItem(window,Copy),canCopy);
        }
        if(!changed && !active() && lastStatus==s.status) return;

        auto status=s.status;
        if(active()){
            auto ready=std::count_if(s.peers.begin(),s.peers.end(),[](auto& pair){return pair.second.ready;});
            auto ms=[](Id us)->std::string{
                if(!us) return "-";
                return us<1000?"<1 ms":std::to_string((us+500)/1000)+" ms";
            };
            status+="\nDirect TCP   Peers "+std::to_string(ready)+(ready>1?"   Max RTT ":"   RTT ")+
                ms(s.wire.worstRttUs())+"   Read wait "+ms(s.readWaitUs());
            status+="\nSent "+std::to_string(s.sent)+"   Received "+std::to_string(s.received)+
                "   Queued "+std::to_string(s.packetCount)+"   Peak "+std::to_string(s.peakPackets);
        }
        if(changed || lastStatus!=status){
            lastStatus=std::move(status);InvalidateRect(window,nullptr,FALSE);
        }
    }
    void toggle(){
        expanded=!expanded;
        if(expanded){
            panelCursor=GetForegroundWindow()==game?GetCursor():nullptr;
            if(!panelCursor) panelCursor=LoadCursorA(nullptr,IDC_ARROW);
            sync(true);ShowWindow(window,SW_SHOWNORMAL);SetForegroundWindow(window);
            SetFocus(GetDlgItem(window,joining?Input:s.hosting?Copy:armed?Hide:HostPassword));
        } else {
            reveal=false;maskPasswords();
            bool focus=GetForegroundWindow()==window;
            ShowWindow(window,SW_HIDE);
            if(focus) SetForegroundWindow(game);
        }
    }
    bool pressed(bool focused,bool down){
        bool rising=focused && down && !held;
        held=down;
        return rising;
    }
    void updateLookup(Id now){
        if(!s.hosting || hostingKey!=s.key){
            staleLookup=lookup.valid();
            hostingKey=s.hosting?s.key:Key{};
            address.clear();cachedInvite.clear();retryLookup=0;
            if(!s.hosting && !armed) keys=InviteKeys{};
        }
        if(lookup.valid()){
            if(lookup.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
            std::string result;
            try{result=lookup.get();}catch(...){}
            if(!staleLookup && s.hosting){
                if(publicIPv4(result) && keys.traffic==s.key){
                    address=std::move(result);
                    cachedInvite=Invite::compact(address,keys);
                    if(cachedInvite.empty()) s.status="Invite failed. Disconnect and host again.";
                }
                else retryLookup=now+15000;
                if(window) InvalidateRect(window,nullptr,FALSE);
            }
        }
        if(!s.hosting || !address.empty() || now<retryLookup) return;
        staleLookup=false;retryLookup=0;
        try{lookup=std::async(std::launch::async,fetchAddress);}
        catch(...){retryLookup=now+15000;}
        if(window) InvalidateRect(window,nullptr,FALSE);
    }
    void command(int id){
        switch(id){
        case HostTab:joining=false;reveal=false;break;
        case JoinTab:joining=true;reveal=false;break;
        case ShowPassword:reveal=!reveal;maskPasswords();return;
        case Upnp:
            automatic=!automatic;routerUpdate();break;
        case Action:
            if(joining){
                if(s.hosting){s.status="Disconnect before joining another host.";break;}
                if(armed){s.status="Disconnect before joining another host.";break;}
                auto code=value(Input);
                if(Invite::trim(code).size()==12 && !InviteKeys::validPassword(value(Password))){
                    s.status="Use up to 24 characters or leave the password blank.";SetFocus(GetDlgItem(window,Password));break;
                }
                if(s.join(code,value(Password))){
                    reveal=false;set(Password,"");if(expanded){toggle();return;}
                }
            } else if(!s.hosting){
                if(s.me){s.status="Disconnect before hosting.";break;}
                if(!armed) prepareHost();
            }
            break;
        case Copy:
            if(!s.hosting || hostingKey!=s.key || cachedInvite.empty()) break;
            s.status=copy(cachedInvite)?
                (keys.hasPassword?"Invite copied. Send the password separately.":"Invite copied. Share it privately."):
                "Unable to copy invite. Check the clipboard.";break;
        case Stop:armed=reveal=false;candidate=0;s.stop();routerUpdate();updateLookup(GetTickCount64());
            set(Input,"");set(Password,"");set(HostPassword,"");break;
        case Hide:if(expanded) toggle();return;
        }
        sync(true);
    }
    static void fill(HDC dc,RECT r,COLORREF color){
        SetDCBrushColor(dc,color);FillRect(dc,&r,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    }
    void draw(const DRAWITEMSTRUCT& d){
        auto dc=d.hDC;auto r=d.rcItem;int id=int(d.CtlID);
        bool chosen=(id==HostTab && !joining) || (id==JoinTab && joining) || (id==Upnp && automatic);
        bool accent=!(d.itemState&ODS_DISABLED) && (id==Copy || (id==Action && (joining || !s.hosting)));
        bool pressed=d.itemState&ODS_SELECTED;
        fill(dc,r,accent?(pressed?RGB(209,169,107):gold):pressed?RGB(76,94,101):
            chosen?RGB(68,88,86):RGB(49,61,65));
        if(chosen){auto line=r;line.bottom=px(2);fill(dc,line,gold);}
        SetBkMode(dc,TRANSPARENT);
        SetTextColor(dc,accent?ink:(d.itemState&ODS_DISABLED)?muted:cream);
        auto previous=SelectObject(dc,bold);
        char label[80]{};GetWindowTextA(d.hwndItem,label,sizeof(label));
        DrawTextA(dc,label,-1,&r,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
        SelectObject(dc,previous);
        if(d.itemState&ODS_FOCUS){InflateRect(&r,-3,-3);DrawFocusRect(dc,&r);}
    }
    void paint(HDC dc){
        RECT r{};GetClientRect(window,&r);fill(dc,r,background);SetBkMode(dc,TRANSPARENT);
        auto label=[&](int top,int bottom,const char* text,COLORREF color,HFONT font,
                       UINT flags=DT_WORDBREAK,int left=20,int right=472){
            RECT box{px(left),px(top),px(right),px(bottom)};
            auto previous=SelectObject(dc,font);SetTextColor(dc,color);
            DrawTextA(dc,text,-1,&box,flags|DT_NOPREFIX);SelectObject(dc,previous);
        };
        label(14,46,active()?(s.hosting?"HOST":"CLIENT"):"TCP 27042",active()?green:muted,
            bold,DT_RIGHT|DT_SINGLELINE|DT_VCENTER,238);
        if(joining){
            label(60,132,"Open Multiplayer and enter the code. Only enter a password if your host gave you one. Click Join.",cream,regular);
            label(137,156,"Invite code (12 characters)",muted,small);
            label(194,213,"Invite password (optional)",muted,small);
            label(255,304,"The panel hides when connecting. Press F1 to check progress or see any error.",muted,regular);
        } else if(s.hosting){
            bool ready=hostingKey==s.key && !cachedInvite.empty();
            label(60,145,ready?cachedInvite.c_str():retryLookup?
                "Could not prepare invite. Retrying automatically...":"Preparing your invite...",
                ready?green:gold,bold,DT_SINGLELINE|DT_VCENTER|DT_CENTER);
            label(150,195,keys.hasPassword?"Share this code privately. Send the password separately.":"Share this code privately. No invite password is needed.",muted,regular);
        } else if(armed){
            label(60,146,"Press F1 to hide this panel, then choose Multiplayer > Host in HOI4. Open F1 again once the lobby is ready.",cream,regular);
            label(155,240,keys.hasPassword?"Invite password set. Disconnect to change it.":"No invite password. Disconnect to set one.",muted,regular);
        } else {
            label(60,120,"Leave the password blank to let players join with just the code, or set a password and share it separately.",cream,regular);
            label(132,155,"Invite password (optional, 1-24 characters)",muted,small);
        }
        if(!joining) label(253,304,routerStatus.empty()?
            (automatic?"Automatic TCP 27042 forwarding while hosting":"Manual TCP 27042 forwarding"):routerStatus.c_str(),
            muted,small,DT_WORDBREAK,160);
        fill(dc,{px(20),px(310),px(472),px(311)},edge);
        label(320,373,lastStatus.empty()?"Ready.":lastStatus.c_str(),gold,small);
    }

    static LRESULT CALLBACK proc(HWND w,UINT m,WPARAM wp,LPARAM lp){
        auto self=reinterpret_cast<Panel*>(GetWindowLongPtrA(w,GWLP_USERDATA));
        if(self) try{
            switch(m){
            case WM_SETCURSOR:
                if(self->expanded && LOWORD(lp)==HTCLIENT && self->panelCursor){
                    SetCursor(self->panelCursor);return TRUE;
                }
                break;
            case WM_COMMAND:
                if(LOWORD(wp)==Input && HIWORD(wp)==EN_CHANGE) InvalidateRect(w,nullptr,FALSE);
                if(HIWORD(wp)==BN_CLICKED){self->command(LOWORD(wp));return 0;}
                break;
            case WM_ERASEBKGND:return 1;
            case WM_PAINT:{
                PAINTSTRUCT ps{};auto dc=BeginPaint(w,&ps);self->paint(dc);EndPaint(w,&ps);return 0;
            }
            case WM_DRAWITEM:self->draw(*reinterpret_cast<DRAWITEMSTRUCT*>(lp));return TRUE;
            case WM_CTLCOLORSTATIC:
            case WM_CTLCOLOREDIT:{
                auto dc=reinterpret_cast<HDC>(wp);
                SetTextColor(dc,cream);SetBkColor(dc,ink);return reinterpret_cast<LRESULT>(self->field);
            }
            case WM_CLOSE:if(self->expanded) self->toggle();return 0;
            case WM_NCDESTROY:self->window=nullptr;self->expanded=false;break;
            }
        }catch(...){self->s.stop("Local error. Try again.");}
        return DefWindowProcA(w,m,wp,lp);
    }
    static BOOL CALLBACK locate(HWND w,LPARAM data){
        DWORD pid{};GetWindowThreadProcessId(w,&pid);
        RECT r{};
        if(pid==GetCurrentProcessId() && IsWindowVisible(w) && !GetWindow(w,GW_OWNER)
           && GetClientRect(w,&r) && r.right>=640 && r.bottom>=400){
            *reinterpret_cast<HWND*>(data)=w;return FALSE;
        }
        return TRUE;
    }
    void create(){
        game=nullptr;EnumWindows(locate,reinterpret_cast<LPARAM>(&game));
        if(game) build(game);
    }
    static LRESULT CALLBACK controlCursor(HWND w,UINT m,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data){
        auto self=reinterpret_cast<Panel*>(data);
        if(m==WM_SETCURSOR && self->expanded && self->panelCursor){
            SetCursor(self->panelCursor);return TRUE;
        }
        return DefSubclassProc(w,m,wp,lp);
    }
    void build(HWND owner){
        game=owner;
        WNDCLASSA wc{};wc.lpfnWndProc=proc;wc.hInstance=GetModuleHandleW(nullptr);
        wc.hCursor=nullptr;wc.lpszClassName="HOI4.DirectIP.ControlPanel.1";
        if(!RegisterClassA(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return;
        RECT area{};GetClientRect(game,&area);
        POINT p{0,0};ClientToScreen(game,&p);
        auto font=[&](int size,int weight){
            return CreateFontA(-px(size),0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
                OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,"Segoe UI");
        };
        if(!regular){
            dpi=std::max(72,std::min({int(GetDpiForWindow(game)),int(area.bottom-48)*96/432,int(area.right-16)*96/492}));
            regular=font(15,400);bold=font(15,600);small=font(14,400);
            field=CreateSolidBrush(ink);
        }
        constexpr DWORD style=WS_POPUP|WS_CAPTION|WS_SYSMENU|WS_CLIPCHILDREN;
        constexpr DWORD ex=WS_EX_TOOLWINDOW|WS_EX_CONTROLPARENT;
        RECT box{0,0,px(492),px(432)};AdjustWindowRectEx(&box,style,FALSE,ex);
        int width=box.right-box.left,height=box.bottom-box.top;
        window=CreateWindowExA(ex,wc.lpszClassName,"Blitzlink  |  Hearts of Iron IV  |  By McUtter11",style,
            p.x+(area.right-width)/2,p.y+(area.bottom-height)/2,width,height,game,nullptr,wc.hInstance,nullptr);
        if(!window) return;
        thread=GetCurrentThreadId();
        SetWindowLongPtrA(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(this));
        auto control=[&](int id,const char* label,int x,int y,int width){
            bool edit=id==HostPassword || id==Password || id==Input;
            DWORD flags=edit?WS_BORDER|ES_AUTOHSCROLL|(id==Input?0:ES_PASSWORD):BS_OWNERDRAW;
            HWND child=edit?CreateWindowExW(0,L"EDIT",L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|flags,
                px(x),px(y),px(width),px(32),window,reinterpret_cast<HMENU>(INT_PTR(id)),wc.hInstance,nullptr):
                CreateWindowExA(0,"BUTTON",label,WS_CHILD|WS_VISIBLE|WS_TABSTOP|flags,
                px(x),px(y),px(width),px(32),window,reinterpret_cast<HMENU>(INT_PTR(id)),wc.hInstance,nullptr);
            SetWindowSubclass(child,controlCursor,1,reinterpret_cast<DWORD_PTR>(this));
            SendMessageA(child,WM_SETFONT,WPARAM(edit?regular:bold),TRUE);
            if(edit){
                SendMessageA(child,EM_SETLIMITTEXT,200,0);
                SendMessageA(child,EM_SETMARGINS,EC_LEFTMARGIN|EC_RIGHTMARGIN,MAKELPARAM(px(6),px(6)));
            }
        };
        control(HostTab,"Host",20,14,100);control(JoinTab,"Join",124,14,100);
        control(Input,"",20,159,330);
        control(Action,"Host",358,159,114);
        control(HostPassword,"",20,159,330);control(Password,"",20,215,330);
        control(Copy,"Copy invite",20,210,452);
        control(ShowPassword,"Show",358,159,114);
        control(Upnp,"UPnP   ON",20,255,125);
        INITCOMMONCONTROLSEX init{sizeof(init),ICC_WIN95_CLASSES};
        InitCommonControlsEx(&init);
        tooltip=CreateWindowExA(WS_EX_TOPMOST,TOOLTIPS_CLASSA,nullptr,WS_POPUP|TTS_ALWAYSTIP|TTS_NOPREFIX,
            CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,window,nullptr,wc.hInstance,nullptr);
        if(tooltip){
            static char hint[]="Ask a compatible router to forward TCP 27042 to this PC while hosting. "
                "This exposes the game port to the internet. Disconnect requests removal. "
                "Turn off before hosting for manual forwarding. Cannot bypass CGNAT.";
            TOOLINFOA tool{};tool.cbSize=sizeof(tool);tool.hwnd=window;
            tool.uFlags=TTF_IDISHWND|TTF_SUBCLASS;tool.uId=UINT_PTR(GetDlgItem(window,Upnp));
            tool.lpszText=hint;
            SendMessageA(tooltip,TTM_SETMAXTIPWIDTH,0,px(320));
            SendMessageA(tooltip,TTM_ADDTOOLA,0,reinterpret_cast<LPARAM>(&tool));
        }
        control(Stop,"Disconnect",20,382,125);control(Hide,"Hide  (F1)",330,382,142);
        sync(true);
    }
    void tick(){
        auto now=GetTickCount64();
        if(window && thread==GetCurrentThreadId()){
            auto focused=GetForegroundWindow();
            if(pressed((focused==game || focused==window) && !IsIconic(game),
                       (GetAsyncKeyState(VK_F1)&0x8000)!=0)) toggle();
        }
        if(armed && candidate && now>=retry){
            retry=now+500;
            if(s.host(candidate,defaultPort,false,&keys.traffic) || (s.me==0 && s.status.starts_with("Cannot listen"))){
                armed=false;
                if(window && expanded) sync(true);
            }
        }
        if(now<refresh) return;
        refresh=now+200;
        routerUpdate();
        updateLookup(now);
        if(!window) create();
        if(!window || thread!=GetCurrentThreadId()) return;
        if(expanded) sync();
    }
};
}
