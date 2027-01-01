// effect_seed.hpp — build the linear effect table for a seed's `effect.*` events.
#pragma once
#include "effect_handle.hpp"
#include "seed.hpp"
#include <cstdint>
#include <vector>

namespace wb {

inline std::vector<std::uint64_t> seed_effect_table(const Seed& s) {
    std::vector<std::uint64_t> t;
    for (const auto& e : s.events) {
        if (starts_with(e.op, "effect.")) {
            std::uint64_t v = static_cast<std::uint64_t>(seed_num(e.value));
            t.push_back(v);
        }
    }
    return t;
}

}  // namespace wb
