// Build with assertions enabled. The root must be new and outside live storage.
#ifdef NDEBUG
#error The retention suite requires assertions
#endif
#include "strata/core/conversation_spill.hpp"
#include <cassert>
#include <chrono>
#include <fstream>
#include <future>
#include <iostream>
#include <stdexcept>
using namespace strata::core;
namespace fs = std::filesystem;
constexpr uint64_t M = 1ull << 20;
const SessionFileIdentity id{31,41};
std::string err;
using Tier = ConversationSpill;

SavedConversation sample(int key, size_t n, size_t data = 0) {
    SavedConversation s;
    s.cvec=false;
    s.live.ids.assign(n,key);
    s.live.gdn.assign(data, uint8_t(key));
    return s;
}
uint64_t put(Tier& t, int key, size_t n, size_t data = 0, bool stage = false) {
    uint64_t serial = 777;
    err.clear();
    const bool ok = t.put(sample(key,n,data),id,err,&serial,stage);
    assert(ok == (serial != 0));
    return serial;
}
void check(Tier& t, uint64_t serial, int key, size_t n, size_t data = 0) {
    SavedConversation out;
    SessionStatus st;
    assert(t.read_serial(serial,id,{},out,err,st));
    assert(out.live.ids.size()==n && std::all_of(out.live.ids.begin(),out.live.ids.end(),
           [key](int i){return i==key;}));
    assert(out.live.gdn.size()==data && std::all_of(out.live.gdn.begin(),out.live.gdn.end(),
           [key](uint8_t v){return v==uint8_t(key);}));
}
void audit(Tier& t) {
    uint64_t bytes = 0, count = 0;
    for (const auto& f : fs::directory_iterator(t.dir())) {
        if (f.path().filename()==".lock") continue;
        assert(f.path().extension()==".session" || f.path().extension()==".meta");
        bytes += f.file_size();
        ++count;
    }
    assert(count == t.size()*2 && bytes == t.bytes() && !t.budget().reserved && !t.budget().over());
}
void boundaries() {
    using P=Retention;
    assert(P::valid(140789,28672,14336,8192,8192,1,true,true));
    assert(P::valid(77824,28672,14336,0,0,0,true,true));
    assert(P::valid(140789,32768,14336,32768,0,1,true,true));
    assert(P::valid(100000,32768,14336,8192,4096,1,true,true));
    for (int64_t reserve : {0,28671,140789,140790})
        assert(!P::valid(140789,reserve,14336,8192,8192,1,true,true));
    assert(!P::valid(INT64_MAX,28672,14336,8192,8192,1,true,true));
    assert(!P::valid(140789,28672,14337,8192,8192,1,true,true));
    assert(!P::valid(140789,28672,14336,8192,8192,1,false,true));
    assert(!P::valid(140789,28672,14336,8192,8192,1,true,false));
    P p{8192,100,100,0,true};
    std::vector<uint64_t> v;
    assert(p.plan({},100,8191,1,false,v)==P::Decision::minimum_skip);
    assert(p.plan({},100,8192,100,false,v)==P::Decision::accept);
    assert(p.plan({},100,8193,101,false,v)==P::Decision::oversize);
    int c = 1;
    for (auto n : {32768,131072,524288}) {
        assert(P::group(n-1)==c-1 && P::group(n)==c && P::group(n+1)==c);
        c++;
    }
    std::vector<P::Item> list{{1,800000,40,0},{3,10000,35,1},{2,10000,25,1}};
    assert(p.plan(list,100,9000,25,false,v)==P::Decision::accept && v==std::vector<uint64_t>{2});
    assert(p.plan(list,100,9000,61,false,v)==P::Decision::no_victims && v.empty());
    list[2].pinned = true;
    assert(p.plan(list,70,0,0,true,v)==P::Decision::accept && v==std::vector<uint64_t>{3});
    std::vector<P::Item> mix{{1,800000,60,0},{2,65000,40,1}};
    assert(p.plan(mix,100,65000,10,false,v)==P::Decision::accept && v==std::vector<uint64_t>{1});
    assert(p.plan(mix,100,65000,11,false,v)==P::Decision::accept && v==std::vector<uint64_t>{2});
    mix[1].pinned=true;
    assert(p.plan(mix,100,65000,11,false,v)==P::Decision::no_victims && v.empty());
    assert(p.plan(mix,100,65000,10,false,v)==P::Decision::accept && v==std::vector<uint64_t>{1});
    std::cout << "PASS thresholds and capacity\n";
}
void pressure(const fs::path& root, int arm) {
    Tier t;
    Retention p{8192,M,16*M,0,true};
    if (arm==2) {p.minimum=32768;p.small=0;}
    if (arm==0) p={};
    assert(t.open(root,40*M,err,nullptr,&id,nullptr,p));
    if (!arm) t.reserve_handoff(16*M,0);
    std::vector<size_t> sizes{150000,290000,524288,995000};
    std::vector<uint64_t> saved;
    for (int k=0;k<4;k++) {
        saved.push_back(put(t,100+k,sizes[k]));
        assert(saved.back());
    }
    size_t admitted=0;
    for (int i=0;i<1000;i++) {
        auto key=1000+i;
        size_t n=8192+(i*137)%15809;
        auto serial=put(t,key,n,32768);
        if (serial) {
            ++admitted;
            if (i%40==0) check(t,serial,key,n,32768);
        }
        assert((serial!=0)==(arm!=2));
    }
    if (arm) audit(t);
    t.close();
    for(int r=0;r<2;r++) {
        assert(t.open(root,40*M,err,nullptr,&id,nullptr,p));
        for(int k=0;k<4;k++){
            const auto match=t.best(std::vector<int32_t>(sizes[k]+1,100+k),{},false);
            if (arm) {
                std::cerr << "return " << k << " expect " << saved[k] << " got " << match.serial << " tokens " << match.tokens << " entries " << t.size() << "\n";
                assert(match.serial==saved[k]);
                check(t,match.serial,100+k,sizes[k]);
            } else assert(!match.tokens);
        }
        assert(!t.best(std::vector<int32_t>{-33,100}, {},false).tokens);
        if (arm) audit(t);
        t.close();
    }
    std::cout << "PASS native flood arm=" << arm << " accepted=" << admitted
              << " large_retained=" << (arm?4:0) << " restarts=2\n";
}
void faults(const fs::path& root) {
    Tier t;
    Retention p{8192,2*M,8*M,0,true};
    assert(t.open(root,12*M,err,nullptr,&id,nullptr,p));
    auto a=put(t,11,135000,500000), b=put(t,12,135000,500000);
    assert(a && b);
    check(t,a,11,135000,500000);
    auto c=put(t,13,135000,500000);
    assert(c && t.find(a) && !t.find(b));
    assert(!put(t,77,9000,1500000) && err=="no-eligible-victim");
    // Native write injection fires on a full 16 MiB block. Smaller files
    // use the final partial block, so exercise this separately.
    {
        Tier large;
        assert(large.open(root/"block",48*M,err,nullptr,&id,nullptr,p));
        auto prev=put(large,44,135000);
        SessionWriteOptions opt;
        opt.fault=[](const char* step){return std::string(step)=="write" ? ENOSPC : 0;};
        assert(!large.put(sample(44,135001,17*M),id,err,nullptr,false,opt));
        assert(err.find("writing")!=std::string::npos);
        check(large,prev,44,135000);
        audit(large);
    }
    for(auto fault : {"file_flush","rename"}) {
        SessionWriteOptions opt;
        opt.fault=[&](const char* step){ return std::string(step)==fault ? EIO : 0; };
        uint64_t serial=123;
        assert(!t.put(sample(11,135001,500000),id,err,&serial,false,opt) && !serial);
        check(t,a,11,135000,500000);
        assert(t.find(c)); audit(t);
    }
    {
        // Pause an actual write after it has opened its temporary file.
        std::promise<void> entered, release;
        auto done=release.get_future();
        SessionWriteOptions opt;
        opt.progress=[&](uint64_t bytes, uint64_t) {
            if (bytes==0) { entered.set_value(); done.wait(); }
        };
        opt.fault=[](const char* step){return std::string(step)=="rename" ? EIO : 0;};
        auto paused=std::async(std::launch::async,[&]{
            return t.put(sample(11,135001,500000),id,err,nullptr,false,opt);
        });
        assert(entered.get_future().wait_for(std::chrono::seconds(20))==std::future_status::ready);
        assert(!t.prepare_handoff(a));
        release.set_value();
        assert(!paused.get() && t.prepare_handoff(a));
        check(t,a,11,135000,500000);
    }
    // An unreadable second victim must not remove the covered first one.
    const auto index=fs::path(t.find(c)->file).replace_extension(".meta");
    auto hidden=index;
    hidden += ".hidden";
    fs::rename(index,hidden);
    assert(!put(t,11,135001,2200000) && err=="retire-io");
    fs::rename(hidden,index);
    check(t,a,11,135000,500000);
    check(t,c,13,135000,500000);
    audit(t);
    auto d=put(t,11,135001,500000);
    assert(d && !t.find(a) && t.find(c));
    check(t,d,11,135001,500000);
    assert(!t.prepare_handoff(9999));
    const auto small=put(t,23,128,3*M,true);
    assert(small && !put(t,24,128,4*M,true));
    assert(!put(t,25,136000,5*M));
    auto other=put(t,24,128,3*M,true);
    assert(other && !put(t,88,128,3*M,true));
    SessionReadLimits limits;
    limits.admit=[](uint64_t,std::string& why){why="RAM pressure";return false;};
    SessionStatus st;
    SavedConversation tmp;
    assert(!t.read_serial(small,id,limits,tmp,err,st) && st.error==SessionError::memory);
    check(t,small,23,128,3*M);
    assert(t.prepare_handoff(small) && t.find(small));
    check(t,small,23,128,3*M);
    assert(!put(t,89,12000) && err=="no-eligible-victim" && t.find(small));
    t.reserve_handoff(8*M,UINT64_MAX);
    assert(!put(t,89,40000,1100000) && err=="physical-floor" && t.find(small));
    t.reserve_handoff(8*M,0);
    assert(put(t,89,40000,1100000) && !t.find(small));
    audit(t);
    auto dir=t.dir();
    t.close();
    std::ofstream(dir/"conv-81230.meta") << "orphan";
    std::ofstream(dir/"conv-81231.session") << "orphan";
    std::ofstream(dir/"conv-81232.session") << "partial";
    std::ofstream(dir/"conv-81232.meta") << "SP";
    std::ofstream(dir/"unpublished.tmp") << "partial";
    assert(t.open(root,12*M,err,nullptr,&id,nullptr,p));
    assert(!fs::exists(dir/"conv-81230.meta"));
    assert(!t.find(81231) && !t.find(81232));
    assert(fs::exists(dir/"conv-81232.meta") && fs::exists(dir/"conv-81232.session"));
    assert(!fs::exists(dir/"conv-81231.session") && !fs::exists(dir/"unpublished.tmp"));
    const auto before=t.bytes();
    t.close();
    fs::remove(dir/"conv-81232.meta");
    fs::remove(dir/"conv-81232.session");
    assert(t.open(root,12*M,err,nullptr,&id,nullptr,p));
    assert(before==t.bytes()+9);
    audit(t);
    Tier foreign;
    SessionFileIdentity different{34,41};
    assert(foreign.open(root,12*M,err,nullptr,&different,nullptr,p));
    assert(!foreign.size());
    auto old=t.size();
    foreign.close();
    t.close();
    assert(t.open(root,12*M,err,nullptr,&id,nullptr,p));
    assert(t.size()==old);audit(t);
    assert(fs::is_directory(root/"fp-0000000000000022"));
    t.close();
    // Reject a reduced total without deleting legacy entries.
    assert(!t.open(root,4096,err,nullptr,&id,nullptr,Retention{8192,1024,1024,0,true}));
    assert(t.open(root,12*M,err,nullptr,&id,nullptr,p));
    assert(t.size()==old);audit(t);
    std::cout << "PASS native rollback on write, flush and rename failure, donor, RAM and disk refusal, orphan and fingerprint\n";
}
int main(int argc,char** argv) {
    assert(argc==2);
    fs::path root=argv[1];
    assert(fs::create_directory(root));
    boundaries();
    for (int arm=0;arm<3;arm++) pressure(root/std::to_string(arm),arm);
    faults(root/"faults");
}
