#define DIP_MOCK
#include "session.hpp"
#include <cassert>
#include <iostream>
using dip::Id;
static int mock,serverMock,clientOptOut,serverOptOut;
static std::map<int,void*> observers;
bool SteamAPI_Init(){return true;}
void SteamAPI_Shutdown(){}
void SteamAPI_RunCallbacks(){}
void SteamAPI_RegisterCallback(void* p,int type){observers[type]=p;}
void SteamAPI_UnregisterCallback(void* p){std::erase_if(observers,[&](auto& item){return item.second==p;});}
int SteamAPI_GetHSteamUser(){return 1;}
void* SteamInternal_FindOrCreateUserInterface(int,const char*){return &mock;}
void* SteamInternal_FindOrCreateGameServerInterface(int,const char*){return &serverMock;}
bool SteamAPI_ISteamNetworking_AllowP2PPacketRelay(void* iface,bool enabled){
    assert(!enabled);
    if(iface==&mock){++clientOptOut;return true;}
    assert(iface==&serverMock);++serverOptOut;
    return false; // Even a failed SDK opt-out must never expose native P2P.
}
Id SteamAPI_ISteamUser_GetSteamID(void*){return 1;}
Id SteamAPI_ISteamMatchmaking_GetLobbyOwner(void*,Id){return 1;}
bool SteamAPI_ISteamMatchmaking_GetLobbyGameServer(void*,Id,uint32_t*,uint16_t*,Id* id){*id=3;return true;}
int SteamAPI_ISteamMatchmaking_GetNumLobbyMembers(void*,Id){return 1;}
Id SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex(void*,Id,int){return 1;}
const char* SteamAPI_ISteamMatchmaking_GetLobbyMemberData(void*,Id,Id,const char*){return "";}
void SteamAPI_ISteamMatchmaking_SetLobbyMemberData(void*,Id,const char*,const char*){}
#include "bridge.cpp"
#include "mods.hpp"
struct FakeGateway {
    Router::Entry entry=Router::Missing;
    int added{},removed{};
    bool discover(){return true;}
    Router::Entry inspect(const std::string&){return entry;}
    bool request(const std::string&){++added;entry=Router::Ours;return true;}
    bool remove(){++removed;entry=Router::Missing;return true;}
};

// Use independent game-side virtual layouts. Deriving a mock from Callback
// here changes GCC's set of visible implementations and can hide lost events.
struct GameCallback {
    virtual void result(void*,bool,Id)=0;
    virtual void run(void*)=0;
    virtual int size()=0;
    uint8_t flags{};
    int type{};
    Callback* handle(){return reinterpret_cast<Callback*>(this);}
};
static_assert(sizeof(GameCallback)==sizeof(Callback));
struct GameJoin final:GameCallback {
    JoinRequest received{};
    int calls{};
    void result(void*,bool,Id)override{assert(false);}
    void run(void* data)override{received=*static_cast<JoinRequest*>(data);++calls;}
    int size()override{return sizeof(JoinRequest);}
};
struct Request final:GameCallback {
    Id peer{};
    void result(void*,bool,Id)override{assert(false);}
    void run(void* data)override{peer=*static_cast<Id*>(data);}
    int size()override{return sizeof(Id);}
};
int main(){
    Lease<FakeGateway> lease;
    lease.gateway.entry=Router::Other;
    assert(!lease.acquire() && !lease.gateway.added);
    lease.gateway.entry=Router::Missing;
    assert(lease.acquire() && lease.acquire() && lease.gateway.added==2);
    lease.gateway.entry=Router::Other;
    assert(lease.release() && !lease.gateway.removed);
    lease.gateway.entry=Router::Missing;
    assert(lease.acquire() && lease.release() && lease.gateway.removed==1);
    std::cout<<"PASS: simulated UPnP conflict, renewal, ownership and removal\n";
    namespace fs=std::filesystem;
    auto base=fs::absolute(fs::path("build")/("plugin test "+std::to_string(GetCurrentProcessId())));
    assert(fs::create_directory(base));
    fs::create_directory(base/"mods");
    fs::copy_file("build/NativeExample.zip",base/"mods"/"demo.zip");
    {
    package::mods::Session native;
    assert(native.prepare(base,base/"unused").empty());
    assert(!fs::exists(base/"unused") && native.fingerprint.size()==64);
    assert(SetEnvironmentVariableW(L"BLITZLINK_NATIVE_V1",native.nativePaths.c_str()));
    assert(DirectInit());
    assert(GetModuleHandleW(L"NativeExample.dll"));
    app->panel.refresh=UINT64_MAX; // No UI or game in this standalone test.
    assert(DirectUserInterface(1,"SteamUser020")==&mock);
    auto user=static_cast<Network*>(DirectUserInterface(1,"SteamNetworking005"));
    auto host=static_cast<Network*>(DirectServerInterface(1,"SteamNetworking005"));
    assert(user==&client && host==&server && clientOptOut==1 && serverOptOut==1);
    assert(!user->allowRelay(true) && !host->allowRelay(true));
    assert(user->allowRelay(false) && host->allowRelay(false));
    assert(!DirectUserInterface(1,"SteamNetworking006"));
    std::cout<<"PASS: both native relay opt-outs requested, adapter rejects relay and fallback\n";
    GameJoin join;
    DirectRegister(join.handle(),333);
    app->session.notices.push_back({333,false,7,99});
    DirectRun();
    assert(join.calls==1 && join.received.lobby==99 && join.received.friendId==7);
    DirectUnregister(join.handle());
    app->session.notices.push_back({333,false,7,99});
    DirectRun();
    assert(join.calls==1);
    std::cout<<"PASS: external lobby join callback delivered once with lobby and owner\n";
    Enter enter{99,0,0,{},1};
    static_cast<Callback*>(observers.at(504))->run(&enter);
    assert(app->panel.candidate==99);
    assert(app->panel.keys.prepare(randomKey(),"x"));
    assert(app->session.host(99,0,true,&app->panel.keys.traffic));
    Request request,other;
    request.flags=2;
    DirectRegister(request.handle(),1202);DirectRegister(other.handle(),1202);
    assert(user->send(3,"test",4,2,9)); DirectRun();
    assert(request.peer==1 && !other.peer);
    uint32_t size{};Id from{};char buf[4]{};
    assert(!host->available(&size,9) && host->accept(1));
    assert(host->read(buf,4,&size,&from,9) && from==1 && size==4 && !memcmp(buf,"test",4));
    assert(host->send(1,"pong",4,2,9));
    assert(user->read(buf,4,&size,&from,9) && from==3 && !memcmp(buf,"pong",4));
    DirectUnregister(request.handle());DirectUnregister(other.handle());
    auto& panel=app->panel;
    HWND dummy=CreateWindowExA(0,"STATIC","Test owner",WS_POPUP,0,0,1280,720,
                               nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    assert(dummy);
    panel.build(dummy);
    assert(panel.window && !IsWindowVisible(panel.window));
    char title[128]{};GetWindowTextA(panel.window,title,sizeof(title));
    assert(std::string(title)=="Blitzlink  |  Hearts of Iron IV  |  By McUtter11");
    assert(!panel.pressed(false,true) && !panel.pressed(true,true));
    assert(!panel.pressed(true,false) && panel.pressed(true,true));
    assert(!panel.pressed(true,true) && !panel.pressed(true,false) && panel.pressed(true,true));
    auto visible=[&](int id){return (GetWindowLongPtrA(GetDlgItem(panel.window,id),GWL_STYLE)&WS_VISIBLE)!=0;};
    assert(!visible(Panel::Action) && visible(Panel::Copy) && !visible(Panel::Input));
    assert(visible(Panel::Upnp) && panel.automatic && panel.tooltip);
    assert(!visible(Panel::HostPassword) && !visible(Panel::Password));
    assert(SendMessageA(panel.tooltip,TTM_GETTOOLCOUNT,0,0)==1);
    assert(SendDlgItemMessageA(panel.window,Panel::Password,EM_GETPASSWORDCHAR,0,0));
    auto copyButton=GetDlgItem(panel.window,Panel::Copy);
    assert(!IsWindowEnabled(copyButton));
    for(auto ip:{"127.0.0.1","192.168.1.2","172.31.255.1","10.0.0.1","100.64.0.1",
                 "169.254.1.2","198.18.0.1","203.0.113.7","224.0.0.1","invalid"}){
        assert(!publicIPv4(ip) && Invite::compact(ip,panel.keys).empty());
        IN_ADDR bad{};InetPtonA(AF_INET,ip,&bad);
        Bytes raw(9);memcpy(raw.data()+5,&bad,4);
        assert(!panel.s.join(Invite::encode(raw),"x"));
        assert(!panel.s.join(std::string(ip)+":27042#"+hex(panel.s.key)));
    }
    panel.fetchAddress=[](){return std::string("192.168.1.2");};
    panel.updateLookup(1);panel.lookup.wait();panel.updateLookup(2);panel.sync();
    assert(panel.address.empty() && !IsWindowEnabled(copyButton) && !panel.lookup.valid());
    panel.fetchAddress=[](){return std::string("8.8.8.8");};
    panel.updateLookup(15001);assert(!panel.lookup.valid());
    panel.updateLookup(15002);panel.lookup.wait();panel.updateLookup(15003);panel.sync();
    assert(panel.address=="8.8.8.8" && IsWindowEnabled(copyButton));
    Invite decoded;
    assert(panel.cachedInvite.size()==12 && decoded.parse(panel.cachedInvite,"x"));
    assert(decoded.ip==panel.address && decoded.key==panel.s.key);
    assert(panel.lastStatus.find(panel.address)==std::string::npos);
    std::cout<<"PASS: automatic lookup, private invite rejection, retry and masked input\n";
    panel.command(Panel::Upnp);assert(!panel.automatic);
    panel.command(Panel::Upnp);assert(panel.automatic && !panel.port.job.valid());
    panel.command(Panel::JoinTab);
    assert(!visible(Panel::HostPassword));
    assert(visible(Panel::Action) && visible(Panel::Input) && visible(Panel::Password) && !visible(Panel::Upnp));
    assert(panel.value(Panel::Action)=="Join");
    panel.command(Panel::Stop);assert(panel.address.empty());
    panel.set(Panel::Input,"invalid");
    SendDlgItemMessageA(panel.window,Panel::Action,BM_CLICK,0,0);
    assert(panel.lastStatus=="Enter a 12-character invite code.");
    panel.command(Panel::HostTab);
    assert(!visible(Panel::Input) && !visible(Panel::Password) && panel.value(Panel::Action)=="Host");
    RECT action{};GetWindowRect(GetDlgItem(panel.window,Panel::Action),&action);
    assert(action.right-action.left==panel.px(452));
    assert(visible(Panel::HostPassword) && visible(Panel::ShowPassword));
    panel.expanded=true;panel.panelCursor=LoadCursorA(nullptr,IDC_ARROW);
    for(int id:{Panel::Action,Panel::HostPassword,Panel::ShowPassword,Panel::HostTab}){
        auto child=GetDlgItem(panel.window,id);
        assert(SendMessageA(child,WM_SETCURSOR,WPARAM(child),MAKELPARAM(HTCLIENT,WM_MOUSEMOVE))==TRUE);
        assert(GetCursor()==panel.panelCursor);
    }
    panel.expanded=false;
    panel.set(Panel::HostPassword,std::string(25,'x'));panel.command(Panel::Action);assert(!panel.armed);
    panel.command(Panel::ShowPassword);
    assert(!SendDlgItemMessageA(panel.window,Panel::HostPassword,EM_GETPASSWORDCHAR,0,0));
    SetDlgItemTextW(panel.window,Panel::HostPassword,L"my long \u00e9xample");
    panel.command(Panel::Action);
    assert(panel.keys.ready && !visible(Panel::HostPassword) && !visible(Panel::Action));
    assert(panel.value(Panel::HostPassword).empty());
    auto protectedInvite=Invite::compact("8.8.8.8",panel.keys);
    assert(protectedInvite.size()==12 && decoded.parse(protectedInvite) && decoded.key!=panel.keys.traffic);
    assert(decoded.parse(protectedInvite,"wrong password") && decoded.key!=panel.keys.traffic);
    assert(decoded.parse(protectedInvite,"my long \xc3\xa9xample") && decoded.key==panel.keys.traffic);
    panel.command(Panel::Stop);panel.command(Panel::JoinTab);
    panel.set(Panel::Input,protectedInvite);panel.set(Panel::Password,std::string(25,'x'));
    panel.command(Panel::Action);
    assert(panel.lastStatus=="Use up to 24 characters or leave the password blank.");
    panel.command(Panel::HostTab);panel.command(Panel::Action);
    assert(panel.armed && panel.keys.ready && !panel.keys.hasPassword);
    panel.command(Panel::Stop);
    panel.set(Panel::HostPassword,"1");panel.command(Panel::Action);
    assert(panel.keys.ready);
    std::cout<<"PASS: stable control cursor, host password and compact invite\n";
    assert(panel.armed && panel.value(Panel::Action)=="Host");
    RECT rect{};GetClientRect(panel.window,&rect);
    assert(rect.right==panel.px(492) && rect.bottom==panel.px(432));
    std::cout<<"PASS: F1 focus and repeat handling, hidden panel, Host and Join layouts\n";
    DirectRun();
    wchar_t pluginTitle[128]{};
    GetWindowTextW(panel.window,pluginTitle,128);
    assert(std::wstring(pluginTitle)==L"BlitzLink | Native example active");
    DirectShutdown();assert(!app && observers.empty());DestroyWindow(dummy);
    assert(!GetModuleHandleW(L"NativeExample.dll"));
    }
    assert(std::distance(fs::directory_iterator(base),fs::directory_iterator{})==1);
    fs::remove_all(base);
    std::cout<<"PASS: native ZIP, adapter init, plugin callback, unload and cleanup\n";
    std::cout<<"PASS: mock lobby events, callback routing, server and user packet interfaces\n";
}

