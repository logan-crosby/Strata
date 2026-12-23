// Test a save-first rotation under real file pressure without an inference owner.
#ifdef NDEBUG
#error Assertions must remain enabled
#endif
#include "strata/core/conversation_spill.hpp"
#include <cassert>
#include <iostream>
using namespace strata::core;
namespace fs = std::filesystem;
constexpr uint64_t M = 1ull<<20;
constexpr SessionFileIdentity id{31,41};
int main(int argc, char** argv) {
    assert(argc==2);
    const fs::path root=argv[1];
    assert(fs::create_directory(root));
    for (int variant : {1,2}) {
        const Retention p = variant==1 ? Retention{8192,2*M,16*M,0,true} : Retention{32768,0,16*M,0,true};
        ConversationSpill t;
        std::string why;
        auto open=[&]{assert(t.open(root/std::to_string(variant),32*M,why,nullptr,&id,nullptr,p));};
        open();
        auto sample=[](int k,int step){
            SavedConversation s;
            s.cvec=false;
            s.live.ids.assign((k==1 ? 290000 : 600000)+step*16,k);
            s.live.gdn.assign(M,uint8_t(50*k+step));
            return s;
        };
        auto save=[&](const SavedConversation& s,bool protect){
            uint64_t serial=0;
            assert(t.put(s,id,why,&serial,protect));
            assert(serial && t.bytes()<=(protect?32:16)*M);
            return serial;
        };
        auto verify=[&](uint64_t serial,int k,int step){
            SavedConversation s;
            SessionStatus st;
            const auto expected=sample(k,step);
            assert(t.read_serial(serial,id,{},s,why,st));
            assert(s.live.ids==expected.live.ids && s.live.gdn==expected.live.gdn);
        };
        for(int i=3;i<=6;i++) save(sample(i,0),false);
        auto donor=save(sample(1,0),false);
        for(int i=0;i<30;i++) {
            int key=1+i%2;
            auto ids=sample(key,i).live.ids;
            ids.push_back(999);
            auto best=t.best(ids,{},false);
            assert(best.serial==donor && best.tokens==int64_t(ids.size()-1));
            assert(t.prepare_handoff(donor));
            assert(t.bytes()<=16*M);
            auto next=save(sample(3-key,i+1),true);
            assert(next!=donor);
            if(i%10==9) { t.close(); open(); }
            verify(donor,key,i);
            verify(next,3-key,i+1);
            assert(t.drop_serial(donor));
            assert(!t.find(donor) && t.find(next));
            donor=next;
        }
        std::cout<<"PASS variant="<<variant<<" 30 alternating large protected saves and 3 restarts\n";
    }
}
