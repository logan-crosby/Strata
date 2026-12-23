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
    assert(tier.open(argv[1], 5ull << 20, error));
    const SessionFileIdentity identity{31, 41};
    auto save = [&](int32_t token, size_t bytes) {
        SavedConversation snapshot;
        snapshot.live.ids = {token, token + 1};
        snapshot.live.gdn.assign(bytes, 42);
        uint64_t serial = 0;
        const bool stored = tier.put(snapshot, identity, error, &serial, true);
        assert(stored == (serial != 0));
        return serial;
    };
    const auto parent = save(100, 2 << 20);
    const auto child = save(200, 1 << 20);
    assert(parent && child);
    assert(!save(300, 2 << 20)); // Cannot make room by deleting the parent's file.
    assert(tier.find(parent) && tier.find(child));
    SessionStatus status;
    SessionReadLimits limits;
    limits.admit = [](uint64_t, std::string& reason) {
        reason = "test memory floor";
        return false;
    };
    SavedConversation restored;
    assert(!tier.read_serial(parent, identity, limits, restored, error, status));
    assert(status.error == SessionError::memory && restored.live.ids.empty());
    assert(tier.find(parent) && tier.find(child));
    assert(tier.read_serial(parent, identity, {}, restored, error, status));
    assert(restored.live.ids[0] == 100 && tier.find(parent));
    tier.drop_serial(parent); // Commit after successful device restore.
    assert(!tier.find(parent) && tier.find(child));
    assert(tier.take_serial(child, identity, {}, restored, error));
    assert(restored.live.ids[0] == 200 && !tier.find(child));


    // Save-first staging order: oldest first, never a pinned shared prefix or the guarded donor.
    ConversationCache cache(64ull << 20, 4);
    auto park = [&](int32_t token, bool pin) {
        SavedConversation snapshot;
        snapshot.live.ids = {token, token + 1};
        snapshot.live.gdn.assign(1 << 20, 7);
        if (pin) {
            ConversationCheckpoint c;
            c.ids = {token};
            c.pinned = true;
            snapshot.checkpoints.push_back(c);
        }
        assert(cache.put(std::move(snapshot)));
    };
    park(500, false);
    park(600, true);
    park(700, false);
    assert((cache.evictable_serials() == std::vector<uint64_t>{1, 3}));
    cache.guard(3);
    assert((cache.evictable_serials() == std::vector<uint64_t>{1}));
    cache.unguard();
    // A full tier refuses the staging write without deleting a file, so the entry stays parked.
    const auto filler = save(800, 3 << 20);
    assert(filler);
    const SavedConversation* oldest = cache.find(cache.evictable_serials().front());
    assert(oldest && !tier.put(*oldest, identity, error, nullptr, true));
    assert(cache.size() == 3 && tier.find(filler));
}
