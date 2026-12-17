#pragma once
#include "session.hpp"
#include <future>
#include <miniupnpc.h>
#include <upnpcommands.h>

namespace dip {
struct Router {
    UPNPUrls urls{};
    IGDdatas data{};
    std::string local;
    bool initialized{};
    Router()=default;
    Router(const Router&)=delete;
    ~Router(){
        FreeUPNPUrls(&urls);
        if(initialized) WSACleanup();
    }
    bool discover(){
        if(!initialized){
            WSADATA wsa{};
            initialized=WSAStartup(MAKEWORD(2,2),&wsa)==0;
            if(!initialized) return false;
        }
        FreeUPNPUrls(&urls);urls={};data={};
        int error=0;
        auto list=upnpDiscover(1800,nullptr,nullptr,0,0,1,&error);
        if(!list) return false;
        char client[64]{};
        int result=UPNP_GetValidIGD(list,&urls,&data,client,sizeof(client),nullptr,0);
        freeUPNPDevlist(list);
        if(result!=UPNP_CONNECTED_IGD || !urls.controlURL || !ipv4(client)) return false;
        local=client;return true;
    }
    enum Entry {Missing,Ours,Other,Unknown};
    Entry inspect(const std::string& tag){
        char client[128]{},port[32]{},description[128]{},on[16]{},lease[32]{};
        int r=UPNP_GetSpecificPortMappingEntry(urls.controlURL,data.first.servicetype,
            "27042","TCP",nullptr,client,port,description,on,lease);
        if(r==714) return Missing;
        if(r!=0) return Unknown;
        return tag==description && local==client && !strcmp(port,"27042")?Ours:Other;
    }
    bool request(const std::string& tag){
        return UPNP_AddPortMapping(urls.controlURL,data.first.servicetype,
            "27042","27042",local.c_str(),tag.c_str(),"TCP",nullptr,"600")==0;
    }
    bool remove(){
        return UPNP_DeletePortMapping(urls.controlURL,data.first.servicetype,"27042","TCP",nullptr)==0;
    }
};

// Router calls run serially on a worker. Only touch our own temporary rule.
template<class Gateway> struct Lease {
    Gateway gateway;
    std::string tag,failure;
    bool owned{};
    bool acquire(){
        if(!owned){
            tag="HOI4-"+hex(randomKey()).substr(0,16);
            if(!gateway.discover()){failure="No gateway found. Check port forwarding.";return false;}
        }
        auto state=gateway.inspect(tag);
        if(state!=Router::Missing && !(owned && state==Router::Ours)){
            failure=state==Router::Other?"Existing rule left alone. Check TCP 27042.":"Could not verify TCP 27042.";
            return false;
        }
        failure="Router refused or could not confirm a temporary rule.";
        if(!gateway.request(tag)) return false;
        owned=true;
        return gateway.inspect(tag)==Router::Ours;
    }
    bool release(){
        if(!owned) return true;
        auto entry=gateway.inspect(tag);
        if(entry==Router::Unknown || (entry==Router::Ours && !gateway.remove())) return false;
        owned=false;return true;
    }
};
struct AutoPort {
    Lease<Router> lease;
    std::future<bool> job;
    bool opening{},mapped{},cleanup{};
    Id next{};
    std::string message;
    ~AutoPort(){
        try{if(job.valid()) job.wait();lease.release();}catch(...){}
    }
    void update(bool wanted,Id now){
        if(job.valid()){
            if(job.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
            bool ok=false;
            try{ok=job.get();}catch(...){}
            mapped=opening && ok;
            if(mapped){
                message="TCP 27042 mapped";
                next=now+300000;
            }else if(opening){
                message=lease.failure.empty()?"Unavailable - check router":lease.failure;next=now+60000;
            }else{
                message=ok?"":"Cleanup pending";next=ok?0:now+15000;
            }
            cleanup=!opening && !ok;
        }
        if(!wanted && !lease.owned){mapped=false;message.clear();next=0;return;}
        if(now<next && (wanted || cleanup)) return;
        opening=wanted;
        message=opening?"Checking router...":"Removing mapping...";
        if(!wanted){mapped=false;}
        job=std::async(std::launch::async,[this,wanted]{
            return wanted?lease.acquire():lease.release();
        });
    }
};
}
