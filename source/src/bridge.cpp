#include "panel.hpp"
#include "plugin_host.hpp"
#include <memory>

// The game supplies callback implementations outside this translation unit.
// Internal linkage lets GCC assume Observer is the only possible receiver.
namespace dip {
// Windows x64 callback slot order. Keep the two Run overloads in MSVC order.
struct Callback {
    virtual void result(void*,bool,dip::Id)=0;
    virtual void run(void*)=0;
    virtual int size()=0;
    uint8_t flags{};
    int type{};
};
static_assert(sizeof(Callback)==16);
}

namespace {
using namespace dip;
#ifndef DIP_MOCK
extern "C" {
__declspec(dllimport) bool SteamAPI_Init();
__declspec(dllimport) void SteamAPI_Shutdown();
__declspec(dllimport) void SteamAPI_RunCallbacks();
__declspec(dllimport) void SteamAPI_RegisterCallback(void*,int);
__declspec(dllimport) void SteamAPI_UnregisterCallback(void*);
__declspec(dllimport) int SteamAPI_GetHSteamUser();
__declspec(dllimport) void* SteamInternal_FindOrCreateUserInterface(int,const char*);
__declspec(dllimport) void* SteamInternal_FindOrCreateGameServerInterface(int,const char*);
__declspec(dllimport) bool SteamAPI_ISteamNetworking_AllowP2PPacketRelay(void*,bool);
__declspec(dllimport) Id SteamAPI_ISteamUser_GetSteamID(void*);
__declspec(dllimport) Id SteamAPI_ISteamMatchmaking_GetLobbyOwner(void*,Id);
__declspec(dllimport) bool SteamAPI_ISteamMatchmaking_GetLobbyGameServer(void*,Id,uint32_t*,uint16_t*,Id*);
__declspec(dllimport) int SteamAPI_ISteamMatchmaking_GetNumLobbyMembers(void*,Id);
__declspec(dllimport) Id SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex(void*,Id,int);
__declspec(dllimport) const char* SteamAPI_ISteamMatchmaking_GetLobbyMemberData(void*,Id,Id,const char*);
__declspec(dllimport) void SteamAPI_ISteamMatchmaking_SetLobbyMemberData(void*,Id,const char*,const char*);
}
#endif
constexpr char field[]="hoi4_direct_v1";
struct Steam final:Lobby {
    int handle=SteamAPI_GetHSteamUser();
    void* user=SteamInternal_FindOrCreateUserInterface(handle,"SteamUser020");
    void* mm=SteamInternal_FindOrCreateUserInterface(handle,"SteamMatchMaking009");
    Id self()override{return user?SteamAPI_ISteamUser_GetSteamID(user):0;}
    Id owner(Id id)override{return mm?SteamAPI_ISteamMatchmaking_GetLobbyOwner(mm,id):0;}
    Id server(Id id)override{
        uint32_t ip{};uint16_t port{};Id value{};
        return mm && SteamAPI_ISteamMatchmaking_GetLobbyGameServer(mm,id,&ip,&port,&value)?value:0;
    }
    bool member(Id id,Id who)override{
        if(!mm || !who) return false;
        int count=SteamAPI_ISteamMatchmaking_GetNumLobbyMembers(mm,id);
        for(int i=0;i<count;++i)
            if(SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex(mm,id,i)==who) return true;
        return false;
    }
    std::string proof(Id id,Id who)override{
        auto p=SteamAPI_ISteamMatchmaking_GetLobbyMemberData(mm,id,who,field);
        return p?p:"";
    }
    void publish(Id id,const std::string& data)override{
        SteamAPI_ISteamMatchmaking_SetLobbyMemberData(mm,id,field,data.c_str());
    }
};
struct Enter {Id lobby;uint32_t permissions;uint8_t locked,pad[3];uint32_t response;};
struct Update {Id lobby,member;uint8_t success;};
struct JoinRequest {Id lobby,friendId;};
struct Failure {Id peer;uint8_t error;};
static_assert(sizeof(Enter)==24 && sizeof(Update)==24 && sizeof(Failure)==16);
std::recursive_mutex guard;
std::map<Callback*,int> handlers;
struct Observer final:Callback {
    Panel& panel;
    int event;
    Observer(Panel& p,int id):panel(p),event(id){}
    void result(void* data,bool failed,Id)override{if(!failed) run(data);}
    void run(void* data)override{
        std::lock_guard lock(guard);
        if(!data) return;
        Id id{};
        if(event==504){
            auto& e=*static_cast<Enter*>(data);
            if(e.response==1) id=e.lobby;
        } else {
            auto& e=*static_cast<Update*>(data);
            if(e.success && e.lobby==e.member) id=e.lobby;
        }
        if(id && panel.s.api.owner(id)==panel.s.api.self()) panel.candidate=id;
    }
    int size()override{return event==504?sizeof(Enter):sizeof(Update);}
};
struct Runtime {
    Steam api;
    Session session{api};
    Panel panel{session};
    Observer enter{panel,504},update{panel,505};
    DWORD thread=GetCurrentThreadId();
    native_mods::Host plugins;
};
Runtime* app{};
template<class T> void dispatch(Notice notice,T data){
    auto snapshot=handlers;
    for(auto [cb,event]:snapshot){
        if(event!=notice.type || !handlers.contains(cb) || handlers.at(cb)!=event) continue;
        if(bool(cb->flags&2)==notice.server && cb->size()==int(sizeof(T))) cb->run(&data);
    }
}
template<class F> bool network(F f)noexcept{
    try{
        std::lock_guard lock(guard);
        return app && f(app->session);
    }catch(...){return false;}
}
// Legacy SteamNetworking005 uses a separate user and server interface.
// Only the packet API is implemented. Unsupported socket calls fail closed.
struct Network final {
    bool srv;
    explicit Network(bool server):srv(server){}
    virtual bool send(Id to,const void* data,uint32_t n,int,int channel){
        return network([&](Session& s){return s.send({srv,to},data,n,channel);});
    }
    virtual bool available(uint32_t* n,int channel){
        return network([&](Session& s){return s.read(srv,channel,n);});
    }
    virtual bool read(void* dst,uint32_t cap,uint32_t* n,Id* from,int channel){
        return dst && from && network([&](Session& s){return s.read(srv,channel,n,dst,cap,from);});
    }
    virtual bool accept(Id peer){return network([&](Session& s){return s.accept({srv,peer});});}
    virtual bool close(Id peer){return network([&](Session& s){return s.close({srv,peer});});}
    virtual bool closeChannel(Id peer,int channel){
        return network([&](Session& s){return s.close({srv,peer},&channel);});
    }
    virtual bool state(Id peer,PeerState* out){
        if(!out) return false;
        *out={};
        return network([&](Session& s){
            if(!s.known({srv,peer})) return false;
            out->connected=s.hosting || s.peers.begin()->second.ready;
            out->connecting=!out->connected;return true;
        });
    }
    virtual bool allowRelay(bool enable){return !enable;}
    using U=uint32_t;
    virtual U listen(int,U,uint16_t,bool){return 0;}
    virtual U p2p(Id,int,int,bool){return 0;}
    virtual U connect(U,uint16_t,int){return 0;}
    virtual bool destroy(U,bool){return false;}
    virtual bool destroyListener(U,bool){return false;}
    virtual bool sendSocket(U,void*,U,bool){return false;}
    virtual bool pending(U,U*){return false;}
    virtual bool receive(U,void*,U,U*){return false;}
    virtual bool pendingAny(U,U*,U*){return false;}
    virtual bool receiveAny(U,void*,U,U*,U*){return false;}
    virtual bool info(U,Id*,int*,U*,uint16_t*){return false;}
    virtual bool listenerInfo(U,U*,uint16_t*){return false;}
    virtual int connectionType(U){return 0;}
    virtual int maxSize(U){return 0;}
};
Network client(false),server(true);
void* adapt(void* original,const char* name,Network& direct){
    if(!original || !name) return original;
    std::string_view version(name);
    if(version=="SteamNetworking005"){
        // Opt out on the underlying interface too. Regardless of the SDK
        // result, never give the game a native P2P fallback for this API.
        SteamAPI_ISteamNetworking_AllowP2PPacketRelay(original,false);
        return &direct;
    }
    if(version.starts_with("SteamNetworking")) return nullptr;
    return original;
}
}
extern "C" {
bool DirectInit(){
    if(!SteamAPI_Init()) return false;
    try{
        std::lock_guard lock(guard);
        if(app) return true;
        auto rt=std::make_unique<Runtime>();
        if(rt->api.user && rt->api.mm){
            rt->plugins.fromLauncher();
            app=rt.release();
            SteamAPI_RegisterCallback(&app->enter,504);
            SteamAPI_RegisterCallback(&app->update,505);
            return true;
        }
    }catch(const std::wstring& message){
        MessageBoxW(nullptr,message.c_str(),L"BlitzLink native plugin error",MB_OK|MB_ICONERROR);
    }catch(...){}
    SteamAPI_Shutdown();return false;
}
void DirectShutdown(){
    {
        std::lock_guard lock(guard);
        if(app){
            SteamAPI_UnregisterCallback(&app->enter);
            SteamAPI_UnregisterCallback(&app->update);
            auto old=app;app=nullptr;delete old;
        }
        handlers.clear();
    }
    SteamAPI_Shutdown();
}
void DirectRegister(Callback* cb,int type){
    SteamAPI_RegisterCallback(cb,type);
    std::lock_guard lock(guard);
    if(cb && (type==333 || type==1202 || type==1203)) handlers[cb]=type;
}
void DirectUnregister(Callback* cb){
    {std::lock_guard lock(guard);handlers.erase(cb);}
    SteamAPI_UnregisterCallback(cb);
}
void DirectRun(){
    SteamAPI_RunCallbacks();
    std::lock_guard lock(guard);
    if(!app || app->thread!=GetCurrentThreadId()) return;
    try{
        app->panel.tick();app->session.tick();
        app->plugins.update(app->panel.game,app->panel.window);
        auto notices=std::move(app->session.notices);
        app->session.notices.clear();
        for(auto n:notices){
            if(!app) break;
            if(n.type==333) dispatch(n,JoinRequest{n.lobby,n.peer});
            else if(n.type==1202) dispatch(n,n.peer);
            else if(n.type==1203) dispatch(n,Failure{n.peer,4});
        }
    }catch(...){if(app) app->session.stop("Blitzlink stopped after a local error.");}
}
void* DirectUserInterface(int user,const char* version){
    return adapt(SteamInternal_FindOrCreateUserInterface(user,version),version,client);
}
void* DirectServerInterface(int user,const char* version){
    return adapt(SteamInternal_FindOrCreateGameServerInterface(user,version),version,server);
}
}
