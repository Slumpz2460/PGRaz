// Self-contained C++17 cold-path test for pvp_candidate_guard.hpp.
// Build: c++ -std=c++17 -Wall -Wextra -Werror tools/test_pvp_candidate_guard.cpp -o /tmp/test_pvp_candidate_guard
#include "../pgrazor/native/smart_battle_gen/pvp_candidate_guard.hpp"

#include <cstdint>
#include <cstdio>

using namespace pgr_sbg;

static int failures = 0;
#define CHECK(x)                                                           \
    do {                                                                   \
        if (!(x)) {                                                        \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x);        \
            ++failures;                                                    \
        }                                                                  \
    } while (0)

constexpr CandidateSyncMeta make_meta(uint64_t generation, uint32_t moves, uint64_t epoch,
                                       int32_t cp) {
    CandidateSyncMeta meta;
    meta.roster_generation = generation;
    meta.moves_hash = moves;
    meta.snapshot_epoch_ms = epoch;
    meta.cp = cp;
    return meta;
}

// Compile-time checks: the guard is usable in constexpr cold-path code.
constexpr CandidateSyncMeta kConstMeta = make_meta(7, 0xF00D1234u, 5000, 1500);
static_assert(evaluate_candidate_freshness(kConstMeta, kConstMeta, 5000, 1200000ULL, true) ==
              CandidateFreshness::Fresh);
static_assert(evaluate_candidate_freshness(kConstMeta, kConstMeta, 5000, 1200000ULL, false) ==
              CandidateFreshness::Fresh);
static_assert(sizeof(CandidateFreshness) == 1);
static_assert(CandidatePickerPolicy{}.max_age_ms == 1200000ULL);
static_assert(CandidatePickerPolicy{}.allow_stale_fallback);
static_assert(CandidatePickerPolicy{}.ignore_second_move_lock_on_stale);

int main() {
    const CandidatePickerPolicy policy{};
    const uint64_t ttl = policy.max_age_ms;

    // 1. Matching generation, moves hash, CP, and age -> Fresh.
    {
        const uint32_t moves = compute_moves_hash_fnv1a(201, 55, 86, true);
        const uint32_t moves_repeat = compute_moves_hash_fnv1a(201, 55, 86, true);
        CHECK(moves == moves_repeat);
        CHECK(moves != compute_moves_hash_fnv1a(202, 55, 86, true));   // post-TM fast
        CHECK(moves != compute_moves_hash_fnv1a(201, 56, 86, true));   // post-TM charged 1
        CHECK(moves != compute_moves_hash_fnv1a(201, 55, 87, true));   // post-TM charged 2
        CHECK(moves != compute_moves_hash_fnv1a(201, 55, 86, false));  // second move locked
        // A locked second move ignores charged_move_2_id.
        CHECK(compute_moves_hash_fnv1a(201, 55, 86, false) ==
              compute_moves_hash_fnv1a(201, 55, 999, false));

        const CandidateSyncMeta entry = make_meta(42, moves, 100000, 1500);
        const CandidateSyncMeta latest = make_meta(42, moves, 100250, 1500);
        const CandidateFreshness fresh =
            evaluate_candidate_freshness(entry, latest, 100250, ttl, true);
        CHECK(fresh == CandidateFreshness::Fresh);
        CHECK(evaluate_candidate_freshness(entry, latest, 100000, ttl, false) ==
              CandidateFreshness::Fresh);
        CHECK(evaluate_candidate_freshness(entry, latest, 100000 + ttl, ttl, true) ==
              CandidateFreshness::Fresh);  // exact TTL boundary is fresh
        CHECK(should_enforce_second_move_unlock(fresh, true, policy));
        CHECK(!should_enforce_second_move_unlock(fresh, false, policy));
    }

    // 2. Post-TM moves_hash change with allow_stale_fallback = true -> StaleFallback;
    //    second-move lock enforcement is relaxed only when the policy allows it.
    {
        const uint32_t old_moves = compute_moves_hash_fnv1a(201, 55, 86, true);
        const uint32_t tm_moves = compute_moves_hash_fnv1a(201, 56, 86, true);
        const CandidateSyncMeta entry = make_meta(42, old_moves, 100000, 1500);
        const CandidateSyncMeta latest = make_meta(42, tm_moves, 100250, 1500);
        const CandidateFreshness stale =
            evaluate_candidate_freshness(entry, latest, 100250, ttl, true);
        CHECK(stale == CandidateFreshness::StaleFallback);
        CHECK(!should_enforce_second_move_unlock(stale, true, policy));  // relaxed
        CHECK(!should_enforce_second_move_unlock(stale, false, policy));

        CandidatePickerPolicy strict = policy;
        strict.ignore_second_move_lock_on_stale = false;
        CHECK(should_enforce_second_move_unlock(stale, true, strict));  // kept strict
        CHECK(!should_enforce_second_move_unlock(stale, false, strict));

        CandidatePickerPolicy picker_off;
        picker_off.max_age_ms = ttl;
        picker_off.allow_stale_fallback = false;
        picker_off.ignore_second_move_lock_on_stale = true;
        CHECK(evaluate_candidate_freshness(entry, latest, 100250, picker_off.max_age_ms,
                                           picker_off.allow_stale_fallback) ==
              CandidateFreshness::DeferredRefresh);
    }

    // 3. Post-TM moves_hash change with allow_stale_fallback = false -> DeferredRefresh.
    {
        const uint32_t old_moves = compute_moves_hash_fnv1a(201, 55, 86, true);
        const uint32_t tm_moves = compute_moves_hash_fnv1a(201, 57, 86, true);
        const CandidateSyncMeta entry = make_meta(42, old_moves, 100000, 1500);
        const CandidateSyncMeta latest = make_meta(42, tm_moves, 100250, 1500);
        const CandidateFreshness deferred =
            evaluate_candidate_freshness(entry, latest, 100250, ttl, false);
        CHECK(deferred == CandidateFreshness::DeferredRefresh);
        CHECK(should_enforce_second_move_unlock(deferred, true, policy));  // stays strict
        CHECK(!should_enforce_second_move_unlock(deferred, false, policy));
    }

    // 4. Expired TTL and clock-skew guard -> StaleFallback / DeferredRefresh.
    {
        const uint32_t moves = compute_moves_hash_fnv1a(201, 55, 86, true);
        const CandidateSyncMeta entry = make_meta(42, moves, 100000, 1500);
        const CandidateSyncMeta latest = make_meta(42, moves, 100250, 1500);
        const uint64_t expired = 100000 + ttl + 1;
        CHECK(evaluate_candidate_freshness(entry, latest, expired, ttl, true) ==
              CandidateFreshness::StaleFallback);
        CHECK(evaluate_candidate_freshness(entry, latest, expired, ttl, false) ==
              CandidateFreshness::DeferredRefresh);
        CHECK(should_enforce_second_move_unlock(
                  evaluate_candidate_freshness(entry, latest, expired, ttl, true), true, policy) ==
              false);
        CHECK(should_enforce_second_move_unlock(
                  evaluate_candidate_freshness(entry, latest, expired, ttl, false), true, policy) ==
              true);

        const uint64_t skewed_before = 99999;
        CHECK(evaluate_candidate_freshness(entry, latest, skewed_before, ttl, true) ==
              CandidateFreshness::StaleFallback);
        CHECK(evaluate_candidate_freshness(entry, latest, skewed_before, ttl, false) ==
              CandidateFreshness::DeferredRefresh);

        // unsigned underflow must never look like a fresh age.
        CHECK(evaluate_candidate_freshness(entry, latest, 0, ttl, true) ==
              CandidateFreshness::StaleFallback);
        CHECK(evaluate_candidate_freshness(entry, latest, 0, ttl, false) ==
              CandidateFreshness::DeferredRefresh);
        // zero max age: only the exact snapshot epoch is fresh.
        CHECK(evaluate_candidate_freshness(entry, latest, 100000, 0, true) ==
              CandidateFreshness::Fresh);
        CHECK(evaluate_candidate_freshness(entry, latest, 100001, 0, true) ==
              CandidateFreshness::StaleFallback);
    }

    // 5. CP mismatch (entry.cp != latest.cp) -> StaleFallback / DeferredRefresh.
    {
        const uint32_t moves = compute_moves_hash_fnv1a(201, 55, 86, true);
        const CandidateSyncMeta entry = make_meta(42, moves, 100000, 1499);
        const CandidateSyncMeta latest = make_meta(42, moves, 100250, 1500);
        CHECK(evaluate_candidate_freshness(entry, latest, 100250, ttl, true) ==
              CandidateFreshness::StaleFallback);
        CHECK(evaluate_candidate_freshness(entry, latest, 100250, ttl, false) ==
              CandidateFreshness::DeferredRefresh);
        // roster generation mismatch behaves the same way.
        const CandidateSyncMeta older_generation = make_meta(41, moves, 100000, 1500);
        CHECK(evaluate_candidate_freshness(older_generation, latest, 100250, ttl, true) ==
              CandidateFreshness::StaleFallback);
        CHECK(evaluate_candidate_freshness(older_generation, latest, 100250, ttl, false) ==
              CandidateFreshness::DeferredRefresh);
    }

    if (failures != 0) {
        std::printf("FAIL pvp_candidate_guard: %d failure(s)\n", failures);
        return 1;
    }
    std::puts("PASS pvp_candidate_guard: fresh, stale fallback, deferred refresh, TTL, clock skew, CP and second-move policy");
    return 0;
}
