// CPU-only exercise for Strata's file-backed ConversationSpill.
// Use an absent scratch directory. Never point this at an existing tier.
#include "strata/core/conversation_spill.hpp"
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <vector>

using namespace strata::core;
namespace fs = std::filesystem;
constexpr uint64_t MiB = 1ull << 20;

int main(int argc, char** argv) try {
    if (argc != 2 || !fs::create_directory(argv[1]))
        throw std::runtime_error("supply a new scratch directory");
    const SessionFileIdentity identity{31, 41};
    ConversationSpill tier;
    std::string error;
    auto open = [&](const char* name, uint64_t cap) {
        const auto path = fs::path(argv[1]) / name;
#ifdef LOCAL_PRIORITY
        // This policy requires a nonzero handoff reserve. Ordinary space stays equal.
        Retention policy{8192, 2 * MiB, 16 * MiB, 0, true};
        if (!tier.open(path, cap + policy.reserve, error, nullptr, &identity, nullptr, policy))
#else
        if (!tier.open(path, cap, error, nullptr, &identity))
#endif
            throw std::runtime_error(error);
    };
    auto write = [&](int key, size_t count, size_t payload) {
        SavedConversation image;
        image.cvec = false;
        image.live.ids.assign(count, key);
        image.live.gdn.assign(payload, uint8_t(key));
        if (!tier.put(image, identity, error)) throw std::runtime_error(error);
    };
    auto recovered = [&](int key, size_t count, size_t payload) {
        auto match = tier.best(std::vector<int32_t>(count + 1, key), {}, false);
        if (!match.serial) return 0;
        SavedConversation back;
        if (!tier.take_serial(match.serial, identity, {}, back, error))
            throw std::runtime_error(error);
        if (back.live.ids != std::vector<int32_t>(count, key) ||
            back.live.gdn != std::vector<uint8_t>(payload, uint8_t(key)))
            throw std::runtime_error("unexpected restored content");
        return 1;
    };

    // Preserve the same four keys through a stream of unrelated short sessions.
    const size_t sizes[] = {150000, 290000, 524288, 995000};
    open("pressure", 24 * MiB);
    for (int k = 0; k < 4; ++k) write(100 + k, sizes[k], 0);
    tier.close();
    open("pressure", 24 * MiB);
    int initial = 0;
    for (int k = 0; k < 4; ++k) initial += recovered(100 + k, sizes[k], 0);
    if (initial != 4) throw std::runtime_error("invalid initial state");
    for (int i = 0; i < 1000; ++i) write(1000 + i, 8192 + (i * 137) % 15809, 32768);
    tier.close();
    open("pressure", 24 * MiB);
    int kept = 0;
    for (int k = 0; k < 4; ++k) kept += recovered(100 + k, sizes[k], 0);
    std::cout << "large before=" << initial << "/4 after=" << kept << "/4\n";
    tier.close();

    // A policy that pins every long history can starve these active sessions.
    open("stale", 40 * MiB);
    for (int k = 0; k < 16; ++k) write(100 + k, 600000, 300000);
    tier.close();
    open("stale", 40 * MiB);
    int hits = 0;
    for (int i = 0; i < 90; ++i) {
        const int key = 200 + i % 9;
        if (i >= 9) hits += recovered(key, 65000 + i - 9, MiB);
        write(key, 65000 + i, MiB);
        if (i == 44) {
            tier.close();
            open("stale", 40 * MiB);
        }
    }
    tier.close();
    std::cout << "medium returns=" << hits << "/81\n";
    return 0;
} catch (const std::exception& ex) {
    std::cerr << ex.what() << '\n';
    return 1;
}
