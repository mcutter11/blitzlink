#pragma once
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX 1
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#include <mstcpip.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <list>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace dip {
using Id=uint64_t;
using Bytes=std::vector<uint8_t>;
using Key=std::array<uint8_t,16>;
inline Key randomKey(){
    Key k{};
    if(BCryptGenRandom(nullptr,k.data(),ULONG(k.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)
        throw std::runtime_error("Secure random unavailable");
    return k;
}
struct Event {
    enum Type{Open,Data,Closed,Error} type{};
    Id conn{};
    Bytes data;
    std::string message;
    std::chrono::steady_clock::time_point arrived{};
};
namespace wire {
using Hello=std::array<uint8_t,36>;
constexpr size_t maxPayload=1024*1024+64;
inline uint32_t length(const uint8_t* p){
    return uint32_t(p[0])<<24|uint32_t(p[1])<<16|uint32_t(p[2])<<8|p[3];
}
struct Algorithms {
    BCRYPT_ALG_HANDLE aes{},hmac{};
    Algorithms(){
        wchar_t mode[]=BCRYPT_CHAIN_MODE_GCM;
        if(BCryptOpenAlgorithmProvider(&aes,BCRYPT_AES_ALGORITHM,nullptr,0)<0 ||
           BCryptSetProperty(aes,BCRYPT_CHAINING_MODE,reinterpret_cast<PUCHAR>(mode),sizeof(mode),0)<0 ||
           BCryptOpenAlgorithmProvider(&hmac,BCRYPT_SHA256_ALGORITHM,nullptr,BCRYPT_ALG_HANDLE_HMAC_FLAG)<0){
            if(aes) BCryptCloseAlgorithmProvider(aes,0);
            throw std::runtime_error("Windows crypto unavailable");
        }
    }
    ~Algorithms(){ BCryptCloseAlgorithmProvider(aes,0); BCryptCloseAlgorithmProvider(hmac,0); }
};

// Wire v1: directional keys derived from both fresh challenges and the invite.
// Authenticate the length and enforce a strictly increasing record nonce.
class Cipher {
    BCRYPT_KEY_HANDLE key{};
    Id sequence{};
    bool crypt(bool encrypt,uint8_t* record,ULONG n,uint8_t* dst){
        if(!key || sequence==UINT64_MAX) return false;
        uint8_t nonce[12]{};
        for(unsigned i=0;i<8;++i) nonce[11-i]=uint8_t(sequence>>(8*i));
        BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
        BCRYPT_INIT_AUTH_MODE_INFO(info);
        info.pbNonce=nonce; info.cbNonce=sizeof(nonce);
        info.pbAuthData=record; info.cbAuthData=4;
        info.pbTag=record+4+n; info.cbTag=16;
        ULONG written{};
        auto op=encrypt?BCryptEncrypt:BCryptDecrypt;
        if(op(key,record+4,n,&info,nullptr,0,dst,n,&written,0)<0 || written!=n) return false;
        ++sequence;
        return true;
    }
public:
    Cipher()=default;
    Cipher(const Cipher&)=delete;
    ~Cipher(){if(key) BCryptDestroyKey(key);}
    bool derive(const Algorithms& a,const Key& k,const Hello& client,const Hello& server,uint8_t role){
        uint8_t material[73],derived[32]{};
        memcpy(material,client.data(),36);
        memcpy(material+36,server.data(),36);
        material[72]=role;
        bool ok=!key && BCryptHash(a.hmac,const_cast<PUCHAR>(k.data()),16,material,73,derived,32)>=0 &&
            BCryptGenerateSymmetricKey(a.aes,&key,nullptr,0,derived,32,0)>=0;
        SecureZeroMemory(derived,sizeof(derived));
        return ok;
    }
    bool append(Bytes& out,uint8_t type,const Bytes& data){
        if(data.size()>maxPayload) return false;
        ULONG n=ULONG(data.size()+1);
        auto start=out.size();
        out.resize(start+n+20);
        auto p=out.data()+start;
        for(unsigned i=0;i<4;++i) p[3-i]=uint8_t(n>>(8*i));
        p[4]=type;
        if(!data.empty()) memcpy(p+5,data.data(),data.size());
        return crypt(true,p,n,p+4);
    }
    bool unpack(uint8_t* p,size_t size,Bytes& plain){
        if(size<21 || size>maxPayload+21 || length(p)!=size-20) return false;
        plain.resize(size-20);
        if(crypt(false,p,ULONG(size-20),plain.data())) return true;
        plain.clear();
        return false;
    }
};

struct Socket {
    SOCKET fd=INVALID_SOCKET;
    WSAEVENT event{};
    bool attach(SOCKET s,long mask){
        fd=s;
        return s!=INVALID_SOCKET && (event=WSACreateEvent()) && !WSAEventSelect(fd,event,mask);
    }
    void reset(){
        if(fd!=INVALID_SOCKET) closesocket(fd);
        if(event) WSACloseEvent(event);
        fd=INVALID_SOCKET; event=nullptr;
    }
    ~Socket(){reset();}
};
} // wire

// One event-driven Winsock worker. Only bounded queues cross the game thread.
class Transport {
    struct Peer {
        wire::Socket socket;
        wire::Hello local{};
        wire::Cipher tx,rx;
        Id id{},expires{},partial{},closing{};
        Bytes input,output;
        size_t sent{},charge{};
        bool client{},connecting{},established{},derived{},blocked{},eof{};
    };
    using Clock=std::chrono::steady_clock;
    struct Queue {
        std::deque<Bytes> items;
        size_t bytes{};
        bool close{},ready{};
        Id token{},rttUs{};
        Clock::time_point sentAt{},nextProbe{},lastReply{},measured{};
    };
    wire::Algorithms algorithms;
    wire::Socket listener;
    std::list<Peer> peers;
    std::map<Id,Queue> outgoing;
    std::deque<Event> incoming;
    std::mutex guard;
    size_t rxBytes{},txBytes{};
    WSAEVENT wake{};
    std::thread worker;
    std::atomic<bool> stopping{true};
    bool initialized{};
    Id nextId=1;
    uint16_t bound{};
    Key invite{};

    bool attach(SOCKET s,bool client){
        auto& p=peers.emplace_back();
        p.client=p.connecting=client;
        p.id=nextId++;
        p.local={'D','I',1,uint8_t(client?'C':'S')};
        p.expires=GetTickCount64()+8000;
        BOOL yes=TRUE;
        if(!p.socket.attach(s,FD_CONNECT|FD_READ|FD_WRITE|FD_CLOSE) ||
           setsockopt(s,IPPROTO_TCP,TCP_NODELAY,reinterpret_cast<char*>(&yes),sizeof(yes)) ||
           BCryptGenRandom(nullptr,p.local.data()+4,32,BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0){
            peers.pop_back(); return false;
        }
        tcp_keepalive keep{1,60000,3000};
        DWORD count{};
        WSAIoctl(s,SIO_KEEPALIVE_VALS,&keep,sizeof(keep),nullptr,0,&count,nullptr,nullptr);
        p.output.assign(p.local.begin(),p.local.end());
        return true;
    }

    bool parse(Peer& p){
        size_t pos=0;
        if(!p.derived){
            if(p.input.size()<36) return true;
            wire::Hello remote;
            memcpy(remote.data(),p.input.data(),36);
            if(memcmp(remote.data(),p.local.data(),3) || remote[3]!=(p.client?'S':'C')) return false;
            const auto& c=p.client?p.local:remote;
            const auto& s=p.client?remote:p.local;
            if(!p.tx.derive(algorithms,invite,c,s,p.local[3]) ||
               !p.rx.derive(algorithms,invite,c,s,remote[3]) || !p.tx.append(p.output,1,{})) return false;
            pos=36; p.derived=true;
        }
        while(p.input.size()-pos>=4){
            auto rec=p.input.data()+pos;
            size_t len=wire::length(rec);
            if(!len || len>wire::maxPayload+1 || (!p.established && len!=1)) return false;
            if(p.input.size()-pos<len+20) break;
            Bytes plain;
            if(!p.rx.unpack(rec,len+20,plain)) return false;
            std::lock_guard lock(guard);
            if(incoming.size()>=8140 || rxBytes+plain.size()>64*1024*1024) return false;
            if(!p.established){
                if(plain[0]!=1) return false;
                p.established=true;
                outgoing.try_emplace(p.id);
                incoming.push_back({Event::Open,p.id,{},{}});
            } else {
                if(plain[0]!=2) return false;
                plain.erase(plain.begin());
                auto& q=outgoing.at(p.id);
                if(q.ready && plain.size()==9 && (plain[0]==5 || plain[0]==6)){
                    // Echo only admitted peers. Keep a single clock on the
                    // originating machine and never wait for game callbacks.
                    auto now=Clock::now();
                    if(plain[0]==5){
                        if(now-q.lastReply>=std::chrono::milliseconds(100)){
                            q.lastReply=now;plain[0]=6;
                            if(!enqueueLocked(q,std::move(plain))) return false;
                        }
                    } else {
                        Id token{};memcpy(&token,plain.data()+1,8);
                        if(q.token && token==q.token){
                            auto us=std::chrono::duration_cast<std::chrono::microseconds>(now-q.sentAt).count();
                            q.rttUs=std::max<Id>(1,Id(us));q.measured=now;q.token=0;
                        }
                    }
                } else {
                    rxBytes+=plain.size();
                    incoming.push_back({Event::Data,p.id,std::move(plain),{},Clock::now()});
                }
            }
            pos+=len+20;
        }
        if(pos) p.input.erase(p.input.begin(),p.input.begin()+pos);
        if(p.input.empty()) p.partial=0;
        else if(pos || !p.partial) p.partial=GetTickCount64()+15000;
        return true;
    }

    bool flush(Peer& p){
        size_t budget=262144;
        while(budget && !p.blocked){
            if(p.sent==p.output.size()){
                p.output.clear(); p.sent=0;
                if(!p.established) return true;
                Bytes next;
                {
                    std::lock_guard lock(guard);
                    auto& q=outgoing.at(p.id);
                    txBytes-=p.charge; q.bytes-=p.charge; p.charge=0;
                    if(q.items.empty()){
                        auto now=Clock::now();
                        if(q.close || !q.ready || now<q.nextProbe) return !q.close;
                        q.nextProbe=now+std::chrono::seconds(5);
                        q.sentAt=now;q.token=Id(now.time_since_epoch().count());
                        next.resize(9);next[0]=5;memcpy(next.data()+1,&q.token,8);
                    } else {
                        next=std::move(q.items.front()); q.items.pop_front();
                        p.charge=next.size()+21;
                    }
                }
                if(!p.tx.append(p.output,2,next)) return false;
            }
            int n=::send(p.socket.fd,reinterpret_cast<char*>(p.output.data()+p.sent),
                         int(std::min(budget,p.output.size()-p.sent)),0);
            if(n==SOCKET_ERROR && WSAGetLastError()==WSAEWOULDBLOCK){p.blocked=true;return true;}
            if(n<=0) return false;
            budget-=n; p.sent+=n;
        }
        if(!budget) WSASetEvent(wake);
        return true;
    }
    bool service(Peer& p,Id now){
        if((!p.established && now>=p.expires) || (p.partial && now>=p.partial) ||
           (p.closing && now>=p.closing)) return false;
        if(p.established && !p.closing){
            std::lock_guard lock(guard);
            if(outgoing.at(p.id).close) p.closing=now+2000;
        }
        WSANETWORKEVENTS events{};
        if(WSAEnumNetworkEvents(p.socket.fd,p.socket.event,&events)) return false;
        if(p.connecting){
            if(events.iErrorCode[FD_CONNECT_BIT] || (events.lNetworkEvents&FD_CLOSE)) return false;
            if(!(events.lNetworkEvents&FD_CONNECT)) return true;
            p.connecting=false;
        }
        if(events.lNetworkEvents&FD_WRITE) p.blocked=false;
        if(events.lNetworkEvents&FD_CLOSE) p.eof=true;
        if(p.eof || (events.lNetworkEvents&FD_READ)){
            for(int i=0;i<8;++i){
                uint8_t buffer[32768];
                int n=recv(p.socket.fd,reinterpret_cast<char*>(buffer),sizeof(buffer),0);
                if(n==SOCKET_ERROR && WSAGetLastError()==WSAEWOULDBLOCK) break;
                if(n<=0) return false;
                p.input.insert(p.input.end(),buffer,buffer+n);
                if(!parse(p)) return false;
            }
            if(p.eof) WSASetEvent(wake);
        }
        return flush(p);
    }
    void run(){
        while(!stopping){
            WSAEVENT handles[50]{wake}; DWORD count=1;
            if(listener.event) handles[count++]=listener.event;
            for(auto& p:peers) handles[count++]=p.socket.event;
            auto result=WSAWaitForMultipleEvents(count,handles,FALSE,250,FALSE);
            if(stopping) return;
            if(result==WSA_WAIT_FAILED) break;
            if(result==WSA_WAIT_EVENT_0) WSAResetEvent(wake);
            if(listener.event){
                WSANETWORKEVENTS e{};
                if(WSAEnumNetworkEvents(listener.fd,listener.event,&e) || (e.lNetworkEvents&FD_CLOSE)) break;
                if(e.lNetworkEvents&FD_ACCEPT) for(int i=0;i<16;++i){
                    SOCKET s=::accept(listener.fd,nullptr,nullptr);
                    if(s==INVALID_SOCKET) break;
                    if(peers.size()>=48 || std::count_if(peers.begin(),peers.end(),
                        [](auto& p){return !p.established;})>=16) closesocket(s);
                    else attach(s,false);
                }
            }
            auto now=GetTickCount64();
            for(auto it=peers.begin();it!=peers.end();){
                if(service(*it,now)){++it;continue;}
                std::lock_guard lock(guard);
                if(it->established || it->client)
                    incoming.push_back({it->established?Event::Closed:Event::Error,it->id,{},"Check the code, password and host connection."});
                if(auto q=outgoing.find(it->id);q!=outgoing.end()){
                    txBytes-=q->second.bytes; outgoing.erase(q);
                }
                it=peers.erase(it);
            }
            if(!listener.event && peers.empty()) return;
        }
        if(!stopping){
            std::lock_guard lock(guard);
            incoming.push_back({Event::Error,0,{},"Socket error"});
        }
    }
    bool setup(const char* ip,uint16_t port,const Key& key,bool local){
        WSADATA wsa{};
        if(WSAStartup(MAKEWORD(2,2),&wsa)) return false;
        initialized=true;
        sockaddr_in address{};
        address.sin_family=AF_INET; address.sin_port=htons(port);
        address.sin_addr.s_addr=htonl(local?INADDR_LOOPBACK:INADDR_ANY);
        if(ip && (!port || InetPtonA(AF_INET,ip,&address.sin_addr)!=1 ||
            !address.sin_addr.s_addr || ntohl(address.sin_addr.s_addr)>=0xe0000000UL)) return false;
        invite=key;
        if(!(wake=WSACreateEvent())) return false;
        SOCKET s=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
        if(s==INVALID_SOCKET) return false;
        auto sa=reinterpret_cast<sockaddr*>(&address);
        int len=sizeof(address);
        if(ip){
            if(!attach(s,true)) return false;
            if(!::connect(s,sa,len)) peers.back().connecting=false;
            else if(WSAGetLastError()!=WSAEWOULDBLOCK) return false;
        } else {
            BOOL yes=TRUE;
            if(!listener.attach(s,FD_ACCEPT|FD_CLOSE) ||
               setsockopt(s,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<char*>(&yes),sizeof(yes)) ||
               ::bind(s,sa,len) || ::listen(s,SOMAXCONN) || getsockname(s,sa,&len)) return false;
            bound=ntohs(address.sin_port);
        }
        stopping=false;
        WSASetEvent(wake);
        worker=std::thread([this]{run();});
        return true;
    }
    bool start(const char* ip,uint16_t port,const Key& key,bool local){
        stop();
        try {if(setup(ip,port,key,local)) return true;} catch(...){}
        stop(); return false;
    }
public:
    ~Transport(){stop();}
    bool listen(uint16_t port,const Key& k,bool local=false){return start(nullptr,port,k,local);}
    uint16_t port()const{return bound;}
    bool connect(const std::string& ip,uint16_t port,const Key& k){
        return ip.find('\0')==ip.npos && start(ip.c_str(),port,k,false);
    }
private:
    bool enqueueLocked(Queue& q,Bytes&& data){
        size_t cost=data.size()+21;
        if(q.close || q.items.size()>=4096 || q.bytes+cost>8388608 || txBytes+cost>67108864) return false;
        q.items.push_back(std::move(data)); q.bytes+=cost; txBytes+=cost;
        WSASetEvent(wake); return true;
    }
public:
    bool send(Id id,Bytes data){
        std::lock_guard lock(guard);
        auto it=outgoing.find(id);
        if(stopping || it==outgoing.end() || data.size()>wire::maxPayload) return false;
        return enqueueLocked(it->second,std::move(data));
    }
    void enableProbes(Id id){
        std::lock_guard lock(guard);
        if(auto it=outgoing.find(id);it!=outgoing.end()){
            it->second.ready=true;
            it->second.nextProbe=Clock::now()+std::chrono::milliseconds(250);
            WSASetEvent(wake);
        }
    }
    Id worstRttUs(){
        std::lock_guard lock(guard);
        Id result{};
        for(auto& [_,q]:outgoing)
            if(q.ready && !q.close && Clock::now()-q.measured<std::chrono::seconds(15))
                result=std::max(result,q.rttUs);
        return result;
    }
    void close(Id id){
        std::lock_guard lock(guard);
        if(auto q=outgoing.find(id);q!=outgoing.end()){ q->second.close=true; WSASetEvent(wake); }
    }
    bool poll(Event& e,bool gameOnly=false){
        std::lock_guard lock(guard);
        if(incoming.empty()) return false;
        if(gameOnly){
            const auto& head=incoming.front();
            if(head.type!=Event::Data || head.data.empty() || head.data[0]!=4) return false;
        }
        e=std::move(incoming.front()); incoming.pop_front(); rxBytes-=e.data.size();
        return true;
    }
    void stop(){
        stopping=true;
        if(wake) WSASetEvent(wake);
        if(worker.joinable()) worker.join();
        std::lock_guard lock(guard);
        listener.reset(); peers.clear();
        if(wake) WSACloseEvent(wake);
        wake=nullptr;
        if(initialized) WSACleanup();
        initialized=false;
        incoming.clear(); outgoing.clear(); txBytes=rxBytes=bound=0;
        SecureZeroMemory(invite.data(),invite.size());
    }
};
}
