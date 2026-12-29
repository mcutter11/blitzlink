#define BLITZLINK_LOOPBACK_TEST
#include "session.hpp"
#include "game_path.hpp"
#include <iostream>
using namespace dip;
#define CHECK(expr) do {if(!(expr)) throw std::runtime_error(#expr);} while(false)
struct Mock final:Lobby {
    Id user;
    bool joined=true;
    std::map<Id,std::string>& proofs;
    Mock(Id id,std::map<Id,std::string>& data):user(id),proofs(data){}
    Id self()override{return user;}
    Id owner(Id id)override{return id==100?1:0;}
    Id server(Id id)override{return id==100?10:0;}
    bool member(Id id,Id who)override{return id==100 && (who==1 || (joined && who==2));}
    std::string proof(Id,Id who)override{return proofs[who];}
    void publish(Id,const std::string& s)override{proofs[user]=s;}
};
int main()try{
    Invite inv;
    CHECK(!inv.parse("127.0.0.1:65536#00000000000000000000000000000000"));
    CHECK(!inv.parse("127.0.0.1:1234#bad"));
    CHECK(!inv.parse("example.org:1234#00000000000000000000000000000000"));
    wire::Algorithms alg;wire::Cipher tx,rx;Key k=randomKey();
    CHECK(tx.derive(alg,k,{},{},1) && rx.derive(alg,k,{},{},1));
    Bytes out,plain;
    CHECK(tx.append(out,2,{42}));
    auto bad=out;bad.back()^=1;
    CHECK(!rx.unpack(bad.data(),bad.size(),plain));
    CHECK(rx.unpack(out.data(),out.size(),plain) && plain==Bytes({2,42}));
    CHECK(!rx.unpack(out.data(),out.size(),plain));
    std::map<Id,std::string> proofs;
    Mock a(1,proofs),b(2,proofs);
    Session h(a),c(b);
    CHECK(!c.host(100,0,true));
    InviteKeys keys;
    CHECK(keys.prepare(randomKey(),"") && !keys.hasPassword);
    CHECK(!keys.prepare(randomKey(),std::string(25,'x')));
    CHECK(InviteKeys::validPassword(" "));
    std::string unicode;
    for(int i=0;i<24;++i) unicode+="\xf0\x9f\x98\x80";
    CHECK(InviteKeys::validPassword(unicode) && !InviteKeys::validPassword(unicode+"x"));
    std::string pass(24,'z');
    CHECK(keys.prepare(randomKey(),pass));
    auto invite=Invite::compact("127.0.0.1",keys);
    CHECK(invite.size()==12 && Invite::compact("127.0.0.1",keys)==invite);
    CHECK(inv.parse(invite) && inv.key!=keys.traffic && !inv.parse(invite,pass+"x"));
    CHECK(!inv.parse(invite+"A",pass) && !inv.parse(invite.substr(1),pass));
    CHECK(inv.parse(" \r\n"+invite+"  ",pass));
    CHECK(inv.key==keys.traffic && inv.port==defaultPort && inv.ip=="127.0.0.1");
    auto wait=[&](auto done){
        auto deadline=GetTickCount64()+6000;
        while(!done()){
            h.tick();c.tick();Sleep(2);
            if(GetTickCount64()>deadline) throw std::runtime_error("timeout: "+h.status+" / "+c.status);
        }
    };
    InviteKeys openKeys;
    CHECK(openKeys.prepare(randomKey(),""));
    auto openInvite=Invite::compact("127.0.0.1",openKeys);
    CHECK(openInvite.size()==12 && inv.parse(openInvite) && inv.key==openKeys.traffic);
    CHECK(h.host(100,0,true,&openKeys.traffic));defaultPort=h.wire.port();
    CHECK(c.join(openInvite));wait([&]{return c.verified;});
    c.stop();h.stop();
    h.modSet=std::string(64,'a');
    CHECK(h.host(100,0,true,&openKeys.traffic));defaultPort=h.wire.port();
    for(auto other:{std::string{},std::string(64,'b')}){
        c.modSet=other;
        CHECK(c.join(openInvite));wait([&]{return !c.me;});
        CHECK(!c.lobby && !c.verified && c.status.starts_with("Mod mismatch"));
        wait([&]{return h.peers.empty();});
    }
    c.modSet=h.modSet;
    CHECK(c.join(openInvite));wait([&]{return c.verified;});
    c.stop();h.stop();
    CHECK(h.host(100,0,true,&keys.traffic));defaultPort=h.wire.port();
    CHECK(c.join(invite));wait([&]{return !c.me;});
    CHECK(!c.verified && !c.lobby && h.peers.empty());
    CHECK(!c.join(invite,pass+"x"));
    auto wrong=invite;wrong[0]='!';CHECK(!c.join(wrong,pass));
    CHECK(c.join(invite,"bad password"));wait([&]{return !c.me;});
    CHECK(h.peers.empty() && !c.lobby && !c.verified);
    wrong[0]=invite[0]=='A'?'B':'A';
    CHECK(c.join(wrong,pass));wait([&]{return !c.me;});CHECK(h.peers.empty());
    b.joined=false;CHECK(c.join(invite,pass));wait([&]{return c.lobby==100;});
    CHECK(!c.verified && c.notices.front().type==333);
    CHECK(c.send({false,10},"hello",5,7));
    CHECK(!h.packetCount);b.joined=true;
    wait([&]{return h.packetCount!=0;});
    uint32_t n{};Id peer{};Bytes buf(maxGame);
    CHECK(!h.read(true,7,&n));CHECK(h.accept({true,2}));
    CHECK(!h.read(false,7,&n) && !h.read(true,6,&n));
    CHECK(!h.read(true,7,&n,buf.data(),4,&peer) && n==5);
    CHECK(h.read(true,7,&n,buf.data(),5,&peer) && peer==2 && !memcmp(buf.data(),"hello",5));
    // Hold both game callback loops still. Packet reads and RTT must advance.
    CHECK(h.send({true,2},"x",1,9));
    auto until=std::chrono::steady_clock::now()+std::chrono::seconds(2);
    while(!c.read(false,9,&n)){
        CHECK(std::chrono::steady_clock::now()<until);std::this_thread::yield();
    }
    CHECK(!c.readWaitUs());
    Sleep(50); // Simulate the game waiting before consuming an available packet.
    CHECK(c.read(false,9,&n,buf.data(),1,&peer) && peer==10 && buf[0]=='x');
    CHECK(c.readWaitUs()>=45000 && !c.queued);
    std::cout<<"Simulated delayed game read: "<<c.readWaitUs()<<" us\n";
    Sleep(50);Sleep(50);
    auto deadline=GetTickCount64()+3000;
    while(!h.wire.worstRttUs() || !c.wire.worstRttUs()){
        CHECK(GetTickCount64()<deadline);Sleep(1);
    }
    std::cout<<"PASS: packet available before next callback. Worker RTT with callbacks paused: host "
             <<h.wire.worstRttUs()<<" us, client "<<c.wire.worstRttUs()<<" us\n";
    // Measure actual channel payloads, independently of the UI's probes.
    // Neither endpoint calls Session::tick during these round trips.
    using Clock=std::chrono::steady_clock;
    std::array<int64_t,100> times{};
    for(uint32_t i=0;i<times.size();++i){
        auto start=Clock::now();
        auto receive=[&](Session& dst,bool serverSide,Id expected){
            uint32_t sequence{};
            while(!dst.read(serverSide,11,&n,&sequence,sizeof(sequence),&peer)){
                CHECK(Clock::now()-start<std::chrono::seconds(2));
                std::this_thread::yield();
            }
            CHECK(n==sizeof(sequence) && sequence==i && peer==expected);
        };
        CHECK(c.send({false,10},&i,sizeof(i),11));
        receive(h,true,2);
        CHECK(h.send({true,2},&i,sizeof(i),11));
        receive(c,false,10);
        times[i]=std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-start).count();
    }
    std::sort(times.begin(),times.end());
    std::cout<<"100 direct payload round trips with callbacks paused, median "<<times[49]
             <<" us, p95 "<<times[94]<<" us, maximum "<<times.back()<<" us\n";
    CHECK(times[94]<100000);
    std::cout<<"Immediate game reads, mean queue wait: "<<c.readWaitUs()<<" us\n";
    CHECK(c.readWaitUs()>0 && c.readWaitUs()<50000);
    // Simulate a client receiving a burst while one peer is still pending.
    for(int i=0;i<7168;++i) CHECK(c.enqueue({false,1},0,{7}));
    for(int i=0;i<1024;++i) CHECK(c.enqueue({false,10},1,{uint8_t(i)}));
    CHECK(!c.enqueue({false,10},1,{0}));
    auto burst=Clock::now();
    for(int i=0;i<1024;++i){
        CHECK(!c.read(false,0,&n));
        CHECK(c.read(false,1,&n) && n==1);
        CHECK(c.read(false,1,&n,buf.data(),1,&peer) && peer==10 && buf[0]==uint8_t(i));
    }
    std::cout<<"Backlog poll and drain: "<<std::chrono::duration<double,std::milli>(Clock::now()-burst).count()<<" ms\n";
    CHECK(c.packetCount==7168 && c.queued==7168);
    CHECK(c.accept({false,1}) && c.read(false,0,&n,buf.data(),1,&peer) && peer==1);
    int channel=0;
    CHECK(c.close({false,1},&channel) && !c.packetCount && !c.queued && c.inbox.empty());
    Bytes large(maxGame,77);CHECK(h.send({true,2},large.data(),maxGame,3));
    wait([&]{return c.read(false,3,&n);});
    CHECK(c.read(false,3,&n,buf.data(),maxGame,&peer) && peer==10 && buf==large);
    CHECK(!c.send({false,99},"x",1,0));
    CHECK(h.send({false,10},"x",1,0) && h.accept({true,1}) && h.read(true,0,&n));
    a.joined=false;wait([&]{return h.peers.empty() && !c.me;});
    CHECK(!c.readWaitUs());
    CHECK(!c.send({false,10},"x",1,11) && !h.send({true,2},"x",1,11));
    h.stop();
    auto file=std::filesystem::path("build")/("test-"+hex(randomKey())+".tmp");
    {package::RuntimeFile f(file);CHECK(f.stage(large));}
    CHECK(!std::filesystem::exists(file));
    auto root=std::filesystem::current_path().parent_path();
    if(package::gameFolder(root)){
        CHECK(package::localGame(root)==root);
        if(root.filename()==L"Hearts of Iron IV") CHECK(package::localGame(root.parent_path())==root);
    }
    CHECK(package::localGame(std::filesystem::current_path()/"build").empty());
    std::cout<<"PASS: portable folder discovery, 12-character codes, password limits, rejected incorrect credentials\n";
    std::cout<<"PASS: invites, tampering, replay, wrong key, lobby proof, early packets, channels, 1 MiB, local host, disconnect and file cleanup\n";
}catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
