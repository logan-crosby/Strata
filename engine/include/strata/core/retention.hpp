#pragma once
#include <algorithm>
#include <cstdint>
#include <limits>
#include <tuple>
#include <vector>

namespace strata::core {
struct Retention {
    uint64_t minimum = 0, small = 0, reserve = 0, floor = 0;
    bool priority = false;

    static int group(uint64_t n) {
        return n < 32768 ? 0 : n < 131072 ? 1 : n < 524288 ? 2 : 3;
    }
    // Units are MiB here only. Convert after checking all numeric bounds.
    static bool valid(int64_t cap, int64_t staging, int64_t ram, int64_t min_tokens,
                      int64_t small_mib, int64_t mode, bool synchronous, bool persistent) {
        return synchronous && persistent && cap > 0 && cap <= (INT64_MAX >> 20) &&
               ram > 0 && staging >= 28672 && staging / 2 >= ram && staging < cap &&
               min_tokens >= 0 && min_tokens <= 1048576 &&
               small_mib >= 0 && small_mib <= cap - staging &&
               ((mode == 0 && min_tokens == 0 && small_mib == 0) ||
                (mode == 1 && (min_tokens >= 32768 || small_mib > 0)));
    }
    struct Item {
        uint64_t serial, tokens, bytes, used;
        bool covered = false, pinned = false;
    };
    enum class Decision { accept, minimum_skip, oversize, no_victims };
    // Plan against a stable snapshot. Nothing is removed during selection.
    Decision plan(std::vector<Item> items, uint64_t limit, uint64_t n, uint64_t bytes,
                  bool trim, std::vector<uint64_t>& victims) const {
        victims.clear();
        if (!trim && n < minimum) return Decision::minimum_skip;
        const bool bounded = !trim && priority && group(n) == 0;
        if (bytes > limit || (bounded && bytes > small)) return Decision::oversize;
        uint64_t used = 0, low = 0, medium = 0;
        for (const auto& e : items) {
            if (e.bytes > UINT64_MAX - used) return Decision::oversize;
            used += e.bytes;
            if (group(e.tokens) == 0) low += e.bytes;
            if (group(e.tokens)==1 && !e.covered) medium += e.bytes;
        }
        // Legacy files and required transfers can put the small class over
        // its new ceiling. A single tiny arrival must not purge that backlog.
        // Allow larger arrivals to reclaim it under ordinary pressure.
        if (bounded && low > small) return Decision::no_victims;
        auto rank = [&](const Item& e) {
            return std::make_tuple(!e.covered, priority && group(e.tokens) > 0, e.used, e.serial);
        };
        std::sort(items.begin(), items.end(), [&](const Item& a, const Item& b) {
            return rank(a) < rank(b);
        });
        for (const auto& e : items) {
            if (e.pinned || (bounded && group(e.tokens) > 0)) continue;
            // Compare the incoming medium footprint before taking any unrelated victims.
            // The half-tier rule limits displacement, not use of otherwise free space.
            if (!trim && priority && group(n)==1 && group(e.tokens)>=2 &&
                (bytes > limit/2 || medium > limit/2 - bytes)) continue;
            if (!e.covered && used <= limit - bytes && (!bounded || low <= small - bytes)) break;
            victims.push_back(e.serial);
            used -= e.bytes;
            if (!group(e.tokens)) low -= e.bytes;
        }
        if (used <= limit - bytes && (!bounded || low <= small - bytes)) return Decision::accept;
        victims.clear();
        return Decision::no_victims;
    }
};
}  // namespace strata::core
