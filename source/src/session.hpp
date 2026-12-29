#pragma once
#include "transport.hpp"
#include <charconv>
#include <set>
#include <string_view>

namespace dip {
#ifdef BLITZLINK_LOOPBACK_TEST
inline uint16_t defaultPort=27042; // Selected by the loopback test only.
#else
constexpr uint16_t defaultPort=27042;
#endif
constexpr size_t maxGame=1<<20;
inline std::string hex(const auto& bytes){
    std::string result;
    constexpr char digits[]="0123456789abcdef";
    for(auto b:bytes){result+=digits[b>>4];result+=digits[b&15];}
    return result;
}
inline bool ipv4(const std::string& ip){
    IN_ADDR a{};
    return ip.find('\0')==ip.npos && InetPtonA(AF_INET,ip.c_str(),&a)==1 &&
        (ntohl(a.s_addr)>>24)>0 && ntohl(a.s_addr)<0xe0000000UL;
}
inline bool publicIPv4(const std::string& ip){
    if(!ipv4(ip)) return false;
    IN_ADDR a{};InetPtonA(AF_INET,ip.c_str(),&a);
    auto v=ntohl(a.s_addr);
    return !(v>>24==10 || v>>24==127 || v>>22==0x191 || v>>16==0xa9fe ||
        v>>20==0xac1 || v>>16==0xc0a8 || v>>8==0xc00000 || v>>8==0xc00002 ||
        v>>8==0xc05863 || v>>17==0x6309 || v>>8==0xc63364 || v>>8==0xcb0071);
}
inline bool inviteAddress(const std::string& ip){
#ifdef BLITZLINK_LOOPBACK_TEST
    if(ip=="127.0.0.1") return true;
#endif
    return publicIPv4(ip);
}
// A short invite is a public locator, not a secret. The normal encrypted
// handshake checks the invite key before sending the lobby offer.
struct InviteKeys {
    std::array<uint8_t,5> seed{};
    Key traffic{};
    bool ready{},hasPassword{};
    ~InviteKeys(){SecureZeroMemory(traffic.data(),traffic.size());}
    static bool validPassword(std::string_view password){
        if(password.empty()) return true;
        if(password.size()>96 || password.find('\0')!=password.npos) return false;
        if(!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,password.data(),int(password.size()),nullptr,0)) return false;
        return std::count_if(password.begin(),password.end(),[](unsigned char c){return (c&0xc0)!=0x80;})<=24;
    }
    bool prepare(Key fresh,std::string_view password){
        ready=false; SecureZeroMemory(traffic.data(),traffic.size());
        if(!validPassword(password)) return false;
        std::copy_n(fresh.begin(),seed.size(),seed.begin());
        uint8_t salt[]={'B','l','i','t','z','l','i','n','k','3',0,0,0,0,0};
        memcpy(salt+10,seed.data(),seed.size());
        wire::Algorithms alg;
        hasPassword=!password.empty();
        // Keep code-only keys separate from existing protected invites.
        uint8_t empty=0;
        if(!hasPassword) salt[9]='0';
        ready=BCryptDeriveKeyPBKDF2(alg.hmac,
            hasPassword?reinterpret_cast<PUCHAR>(const_cast<char*>(password.data())):&empty,
            ULONG(password.size()),
            salt,sizeof(salt),600000,traffic.data(),ULONG(traffic.size()),0)>=0;
        return ready;
    }
};
struct Invite {
    std::string ip;
    uint16_t port{};
    Key key{};
    static constexpr std::string_view digits="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    static std::string encode(const Bytes& bytes){
        std::string s;unsigned bits=0,value=0;
        for(uint8_t c:bytes){
            value=(value<<8)|c;bits+=8;
            while(bits>=6){bits-=6;s+=digits[(value>>bits)&63];}
        }
        if(bits) s+=digits[(value<<(6-bits))&63];
        return s;
    }
    static std::string_view trim(std::string_view text){
        auto start=text.find_first_not_of(" \t\r\n");
        if(start==text.npos) return {};
        return text.substr(start,text.find_last_not_of(" \t\r\n")-start+1);
    }
    // Nine bytes encoded as twelve URL-safe characters. TCP port is fixed.
    static std::string compact(const std::string& address,const InviteKeys& keys){
        IN_ADDR a{};
        if(!keys.ready || !inviteAddress(address) || InetPtonA(AF_INET,address.c_str(),&a)!=1) return {};
        Bytes data(9);
        memcpy(data.data(),keys.seed.data(),5);memcpy(data.data()+5,&a,4);
        return encode(data);
    }
    bool parse(std::string_view text,std::string_view password={}){
        text=trim(text);
        if(text.size()==12){
            if(!InviteKeys::validPassword(password)) return false;
            Bytes data;unsigned bits=0,value=0;
            for(char ch:text){
                auto n=digits.find(ch);if(n==digits.npos) return false;
                value=(value<<6)|unsigned(n);bits+=6;
                if(bits>=8){bits-=8;data.push_back(uint8_t(value>>bits));}
            }
            IN_ADDR a{};memcpy(&a,data.data()+5,4);char address[16]{};
            if(!InetNtopA(AF_INET,&a,address,sizeof(address)) || !inviteAddress(address)) return false;
            Key seed{};std::copy_n(data.begin(),5,seed.begin());
            InviteKeys keys;
            if(!keys.prepare(seed,password)) return false;
            ip=address;port=defaultPort;key=keys.traffic;return true;
        }
        return false;
    }
};
inline void put(Bytes& v,Id x,unsigned count=8){
    for(unsigned i=0;i<count;++i) v.push_back(uint8_t(x>>(8*i)));
}
inline Id get(const Bytes& v,size_t pos,unsigned count=8){
    Id x{};
    for(unsigned i=0;i<count;++i) x|=Id(v.at(pos+i))<<(8*i);
    return x;
}
struct Lobby {
    virtual Id self()=0;
    virtual Id owner(Id)=0;
    virtual Id server(Id)=0;
    virtual bool member(Id,Id)=0;
    virtual std::string proof(Id,Id)=0;
    virtual void publish(Id,const std::string&)=0;
protected:
    ~Lobby()=default;
};
struct PeerState {
    uint8_t connected{},connecting{},error{},relayed{};
    int32_t bytes{},packets{};
    uint32_t ip{};
    uint16_t port{};
};
static_assert(sizeof(PeerState)==20);
struct Notice {int type; bool server; Id peer,lobby;};
struct Session {
    Lobby& api;
    Transport wire;
    Id lobby{},owner{},server{},me{},nextCheck{},sent{},received{};
    bool hosting{},verified{};
    Key key{},nonce{};
    std::string status="Host a multiplayer lobby or paste a private invite.";
    std::deque<Notice> notices;
    using Endpoint=std::pair<bool,Id>;
    struct Peer {
        Id id{},deadline{};
        Key challenge{};
        std::string proof;
        bool ready{};
        std::deque<Bytes> pending;
        size_t bytes{};
    };
    using Clock=std::chrono::steady_clock;
    struct Packet {
        Endpoint source;int channel;Bytes data;
        Clock::time_point arrived;
        size_t offset;
        size_t size()const{return data.size()-offset;}
    };
    // A rolling window of actual inbound packet waits. Exclude local host
    // loopback, size queries and failed reads. No change to game timestamps.
    std::array<Id,64> waits{};
    size_t waitIndex{};
    Id waitSum{};
    Clock::time_point lastRead{};
    Id readWaitUs()const{
        if(!waitIndex || Clock::now()-lastRead>std::chrono::seconds(5)) return 0;
        return std::max<Id>(1,waitSum/std::min(waitIndex,waits.size()));
    }
    std::map<Id,Peer> peers;
    // Pending peers cannot block reads for accepted peers on either channel.
    using Lane=std::pair<bool,int>;
    std::map<Lane,std::deque<Packet>> inbox;
    std::map<Endpoint,std::deque<Packet>> held;
    size_t packetCount{},peakPackets{};
    std::set<Endpoint> accepted;
    std::map<Endpoint,Id> requests;
    size_t queued{};
    std::string modSet;
    bool mismatch{};
    explicit Session(Lobby& a):api(a){
        char value[65]{};
        if(GetEnvironmentVariableA("BLITZLINK_MODSET_V1",value,sizeof(value))==64)
            modSet.assign(value,64);
    }
    bool compatible(const Bytes& b,size_t offset) const {
        return b.size()==offset+modSet.size() && std::equal(modSet.begin(),modSet.end(),b.begin()+offset);
    }
    void stop(std::string reason="Blitzlink stopped."){
        waits.fill(0);waitIndex=waitSum=0;lastRead={};
        wire.stop(); peers.clear(); inbox.clear(); held.clear(); packetCount=peakPackets=0; accepted.clear(); requests.clear(); notices.clear();
        lobby=owner=server=me=nextCheck=sent=received=queued=0;
        mismatch=hosting=verified=false; key={}; nonce={}; status=std::move(reason);
    }
    bool valid(){
        return lobby && me && api.self()==me && api.owner(lobby)==owner &&
            api.server(lobby)==server && api.member(lobby,me) && api.member(lobby,owner);
    }
    bool host(Id id,uint16_t port=defaultPort,bool local=false,const Key* sessionKey=nullptr){
        auto user=api.self();
        if(!id || !user || api.owner(id)!=user || !api.member(id,user) || !api.server(id))
            return false;
        stop(); me=owner=user; lobby=id; server=api.server(id); key=sessionKey?*sessionKey:randomKey();
        if(!wire.listen(port,key,local)){stop("Cannot listen. Check the TCP port.");return false;}
        hosting=verified=true; status="Listening. Share the invite privately.";return true;
    }
    bool join(const std::string& text,std::string_view password={}){
        if(Invite::trim(text).size()!=12){
            status="Enter a 12-character invite code.";return false;
        }
        if(!InviteKeys::validPassword(password)){
            status="Use up to 24 characters or leave the password blank.";return false;
        }
        Invite info;
        if(!info.parse(text,password) || !inviteAddress(info.ip)){
            status="Invalid invite. Check the 12-character code.";return false;
        }
        stop(); me=api.self();
        if(!me || !wire.connect(info.ip,info.port,info.key)){stop("Cannot connect to host.");return false;}
        status="Connecting directly...";return true;
    }
    std::string digest(Id client,const Key& challenge,const Key& secret){
        Bytes v{'H','4','I','P',1};
        put(v,lobby);put(v,owner);put(v,client);
        v.insert(v.end(),challenge.begin(),challenge.end());
        v.insert(v.end(),secret.begin(),secret.end());
        std::array<uint8_t,32> hash{};
        BCRYPT_ALG_HANDLE alg{};
        if(BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)
            throw std::runtime_error("SHA256 unavailable");
        auto r=BCryptHash(alg,nullptr,0,v.data(),ULONG(v.size()),hash.data(),32);
        BCryptCloseAlgorithmProvider(alg,0);
        if(r<0) throw std::runtime_error("Cannot compute lobby proof");
        return hex(hash);
    }
    bool enqueue(Endpoint from,int channel,Bytes data,Clock::time_point arrived={},size_t offset=0){
        if(offset>data.size() || packetCount>=8192 || queued+data.size()-offset>32*1024*1024) return false;
        bool ready=accepted.contains(from);
        if(!ready) requests.try_emplace(from,0);
        auto& q=ready?inbox[{from.first,channel}]:held[from];
        queued+=data.size()-offset;q.push_back({from,channel,std::move(data),arrived,offset});
        ++packetCount;peakPackets=std::max(peakPackets,packetCount);++received;
        return true;
    }
    bool read(bool srv,int channel,uint32_t* size,void* dst=nullptr,uint32_t cap=0,Id* from=nullptr){
        if(!size) return false;
        *size=0;
        Lane lane{srv,channel};
        auto it=inbox.find(lane);
        // Only pump on a miss. A size query followed by a read must not
        // repeatedly pull a whole save transfer onto the game thread.
        if(it==inbox.end()){
            Event e;
            size_t bytes=0;
            for(int i=0;i<16 && bytes<262144 && wire.poll(e,true);++i){
                bytes+=e.data.size();
                auto peer=peers.find(e.conn);
                if(peer!=peers.end() && !frame(e.conn,peer->second,e)) drop(e.conn);
                it=inbox.find(lane);
                if(it!=inbox.end()) break;
            }
            if(it==inbox.end()) return false;
        }
        auto& q=it->second;
        auto& packet=q.front();
        *size=uint32_t(packet.size());
        if(!from) return true;
        if(!dst || cap<*size) return false;
        if(packet.arrived!=Clock::time_point{}){
            lastRead=Clock::now();
            auto& sample=waits[waitIndex++%waits.size()];
            waitSum-=sample;
            sample=std::chrono::duration_cast<std::chrono::microseconds>(lastRead-packet.arrived).count();
            waitSum+=sample;
        }
        memcpy(dst,packet.data.data()+packet.offset,*size);*from=packet.source.second;
        queued-=*size;--packetCount;q.pop_front();
        if(q.empty()) inbox.erase(it);
        return true;
    }
    bool known(Endpoint e)const{
        if(!e.second || !lobby) return false;
        if(!hosting) return !e.first && (e.second==owner || e.second==server) && !peers.empty();
        if(e.first?e.second==me:e.second==server) return true;
        for(auto& [_,p]:peers) if(p.ready && p.id==e.second) return true;
        return false;
    }
    bool accept(Endpoint e){
        if(!known(e)) return false;
        if(!accepted.insert(e).second) return true;
        requests.erase(e);
        if(auto it=held.find(e);it!=held.end()){
            for(auto& packet:it->second)
                inbox[{e.first,packet.channel}].push_back(std::move(packet));
            held.erase(it);
        }
        return true;
    }
    bool close(Endpoint e,const int* channel=nullptr){
        auto remove=[&](const Packet& p){
            if(p.source!=e || (channel && p.channel!=*channel)) return false;
            queued-=p.size();--packetCount;return true;
        };
        if(auto it=held.find(e);it!=held.end()){
            std::erase_if(it->second,remove);
            if(it->second.empty()){held.erase(it);requests.erase(e);}
        }
        for(auto it=inbox.begin();it!=inbox.end();){
            if(it->first.first==e.first && (!channel || it->first.second==*channel))
                std::erase_if(it->second,remove);
            if(it->second.empty()) it=inbox.erase(it);else ++it;
        }
        if(!channel){accepted.erase(e);requests.erase(e);}
        return true;
    }
    bool send(Endpoint to,const void* data,uint32_t n,int channel){
        if(!data || !n || n>maxGame || !accept(to)) return false;
        auto bytes=static_cast<const uint8_t*>(data);
        if(hosting && (to.first?to.second==me:to.second==server)){
            if(!enqueue({!to.first,to.first?server:me},channel,Bytes(bytes,bytes+n))) return false;
            ++sent; return true;
        }
        for(auto& [conn,p]:peers){
            if(hosting && (!p.ready || p.id!=to.second)) continue;
            Bytes msg;msg.reserve(6+n);
            msg.push_back(4);msg.push_back(uint8_t(hosting?to.first:to.second!=owner));
            put(msg,uint32_t(channel),4);msg.insert(msg.end(),bytes,bytes+n);
            if(!p.ready){
                if(p.pending.size()>=1024 || p.bytes+msg.size()>4194304) return false;
                p.bytes+=msg.size();p.pending.push_back(std::move(msg));
            } else if(!wire.send(conn,std::move(msg))) return false;
            ++sent;return true;
        }
        return false;
    }
    void drop(Id conn){
        if(!hosting){
            auto a=owner,b=server;
            stop(mismatch ? "Mod mismatch. Use the same BlitzLink ZIPs in the same order and restart." : "Disconnected. Check the host and invite.");
            if(a) notices.push_back({1203,false,a,0});
            if(b && a!=b) notices.push_back({1203,false,b,0});
            return;
        }
        auto it=peers.find(conn);
        if(it==peers.end()) return;
        if(it->second.ready) for(bool srv:{true,false}){
            close({srv,it->second.id});notices.push_back({1203,srv,it->second.id,0});
        }
        peers.erase(it);wire.close(conn);
    }
    bool frame(Id conn,Peer& p,Event& event){
        auto& b=event.data;
        if(b.empty()) return false;
        if(!hosting && !lobby && b[0]==1){
            if(!compatible(b,41)){ mismatch=true; return false; }
            lobby=get(b,1);owner=get(b,9);server=get(b,17);
            if(!lobby || !owner || !server || owner==me) return false;
            std::copy_n(b.begin()+25,16,nonce.begin());p.id=owner;
            nextCheck=0; // Check admission immediately when the offer arrives.
            notices.push_back({333,false,owner,lobby});
            status="Connected to the host. Waiting for HOI4 to join the lobby...";return true;
        }
        if(hosting && !p.id && b[0]==2 && compatible(b,25)){
            p.id=get(b,1);
            if(!p.id || p.id==me || p.id==server) return false;
            Key secret{};std::copy_n(b.begin()+9,16,secret.begin());
            p.proof=digest(p.id,p.challenge,secret);nextCheck=0;return true;
        }
        if(!hosting && verified && !p.ready && b[0]==3 && b.size()==1){
            p.ready=true;wire.enableProbes(conn);status="Connected directly.";
            for(auto& m:p.pending) if(!wire.send(conn,std::move(m))) return false;
            p.pending.clear();p.bytes=0;return true;
        }
        if(!p.ready) return false;
        if(b[0]==4 && b.size()>6 && b.size()<=maxGame+6 && b[1]<=1){
            const Endpoint from{hosting && b[1],hosting?p.id:(b[1]?server:owner)};
            const int channel=int(uint32_t(get(b,2,4)));
            return enqueue(from,channel,std::move(b),event.arrived,6);
        }
        if(b.size()!=9) return false;
        if(b[0]==5){auto reply=b;reply[0]=6;return wire.send(conn,reply);}
        if(b[0]==6) return true;
        return false;
    }
    bool check(Id conn,Peer& p,Id now){
        if(!p.ready && now>=p.deadline) return false;
        if(hosting && p.id){
            if(p.ready) return api.member(lobby,p.id);
            if(!api.member(lobby,p.id) || api.proof(lobby,p.id)!=p.proof) return true;
            for(auto& [_,other]:peers) if(other.ready && other.id==p.id) return false;
            if(!wire.send(conn,{3})) return false;
            p.ready=true;wire.enableProbes(conn);
        } else if(!hosting && lobby && !verified && valid()){
            auto secret=randomKey();api.publish(lobby,digest(me,nonce,secret));
            Bytes proof{2};put(proof,me);proof.insert(proof.end(),secret.begin(),secret.end());
            proof.insert(proof.end(),modSet.begin(),modSet.end());
            if(!wire.send(conn,proof)) return false;
            verified=true;status="Checking lobby membership...";
        }
        return true;
    }
    void tick(){
        auto now=GetTickCount64();
        Event e;
        size_t pumped=0;
        for(int i=0;i<128 && pumped<1048576 && wire.poll(e);++i){
            pumped+=e.data.size();
            if(e.type==Event::Error){stop(e.message);return;}
            if(e.type==Event::Open){
                auto& p=peers[e.conn];p.deadline=now+180000;
                if(hosting){
                    p.challenge=randomKey();
                    Bytes msg{1};put(msg,lobby);put(msg,owner);put(msg,server);
                    msg.insert(msg.end(),p.challenge.begin(),p.challenge.end());
                    msg.insert(msg.end(),modSet.begin(),modSet.end());
                    if(!wire.send(e.conn,msg)) drop(e.conn);
                }
            } else if(auto it=peers.find(e.conn);it!=peers.end()){
                if(e.type!=Event::Data || !frame(e.conn,it->second,e)) drop(e.conn);
            }
        }
        if(now>=nextCheck){
            nextCheck=now+250;
            if(verified && !valid()){stop("Lobby closed or changed.");return;}
            for(auto it=peers.begin();it!=peers.end();){
                auto& [conn,p]=*it++;
                if(!check(conn,p,now)){drop(conn);if(!hosting) return;}
            }
        }
        for(auto& [e,next]:requests) if(now>=next){
            next=now+1500; notices.push_back({1202,e.first,e.second,0});
        }
    }
};
}
