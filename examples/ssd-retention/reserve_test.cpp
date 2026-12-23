#ifdef NDEBUG
#error Assertions must remain enabled
#endif
#include <filesystem>
#include "strata/core/conversation_spill.hpp"
#include <cassert>
using namespace strata::core;
int main(int argc, char** argv) {
    assert(argc == 2);
    if (!std::filesystem::create_directory(argv[1])) return 2;
    ConversationSpill tier;
    std::string error;
    constexpr uint64_t M = 1ull << 20;
    const SessionFileIdentity id{31,41};
    assert(tier.open(argv[1], 12*M, error, nullptr, &id));
    tier.reserve_handoff(6*M, 4096*M);
    auto save = [&](int token, bool stage, size_t size = 2) {
        SavedConversation s;
        s.live.ids = {token, token+1};
        s.live.gdn.assign(size*M, 7);
        uint64_t serial = 0;
        const auto ok = tier.put(s, id, error, &serial, stage);
        assert(ok == (serial != 0));
        return serial;
    };
    auto a = save(10,false), b = save(20,false);
    assert(a && b && !save(50,false,6));
    auto c = save(30,true), d = save(40,true);
    assert(c && d && !save(60,true,4));
    assert(!tier.prepare_handoff(999) && tier.size()==4);
    assert(tier.prepare_handoff(a));
    assert(tier.find(a) && !tier.find(b) && !tier.find(c) && tier.find(d));
    SavedConversation restored;
    assert(tier.take_serial(a,id,{},restored,error) && restored.live.ids.front()==10);
    auto e = save(70,false);
    assert(e && tier.find(a) && !tier.find(d));
    tier.reserve_handoff(6*M, 1ull << 60);
    assert(!save(80,true) && tier.find(e) && tier.find(a));
}
