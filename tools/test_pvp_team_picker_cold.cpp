// Self-contained C++17 cold-path test for pvp_team_picker_cold.hpp.
// Build: c++ -std=c++17 -Wall -Wextra -Werror tools/test_pvp_team_picker_cold.cpp -o /tmp/test_pvp_team_picker_cold
#include "../pgrazor/native/smart_battle_gen/pvp_team_picker_cold.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>

using namespace pgr_sbg;

static int failures = 0;
#define CHECK(expr)                                                           \
    do {                                                                      \
        if (!(expr)) {                                                        \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #expr);        \
            ++failures;                                                       \
        }                                                                     \
    } while (0)

static CandidateSyncMeta meta(uint64_t roster, uint32_t moves, uint64_t epoch, int32_t cp) {
    CandidateSyncMeta m;
    m.roster_generation = roster;
    m.moves_hash = moves;
    m.snapshot_epoch_ms = epoch;
    m.cp = cp;
    return m;
}

int main() {
    CandidatePickerPolicy policy;  // allow_stale_fallback = true, ignore_second_move_lock_on_stale = true

    // New box entry is usable and demands strict second-move unlock enforcement.
    TeamPickerDecision d = evaluate_team_picker_candidate(nullptr, meta(1, 100, 5000, 1500), 5000,
                                                          true, policy);
    CHECK(d.step == TeamPickerStep::NewCandidate);
    CHECK(d.freshness == CandidateFreshness::Fresh);
    CHECK(d.usable == 1 && d.deferred == 0 && d.enforce_second_move == 1);

    // Matching identity inside the TTL is Fresh.
    TeamPickerCandidateCache row{};
    row.pokemon_id = 42;
    row.valid = 1;
    row.sync = meta(1, 100, 5000, 1500);
    d = evaluate_team_picker_candidate(&row, meta(1, 100, 5000, 1500), 6000, true, policy);
    CHECK(d.step == TeamPickerStep::Fresh);
    CHECK(d.freshness == CandidateFreshness::Fresh);
    CHECK(d.usable == 1 && d.enforce_second_move == 1);

    // TM / second-move / CP change keeps the candidate usable through StaleFallback and
    // relaxes second-move enforcement when the policy allows stale data.
    d = evaluate_team_picker_candidate(&row, meta(1, 200, 5000, 1500), 6000, true, policy);
    CHECK(d.step == TeamPickerStep::StaleFallback);
    CHECK(d.freshness == CandidateFreshness::StaleFallback);
    CHECK(d.usable == 1 && d.deferred == 0 && d.enforce_second_move == 0);
    d = evaluate_team_picker_candidate(&row, meta(2, 100, 5000, 1500), 6000, true, policy);
    CHECK(d.freshness == CandidateFreshness::StaleFallback && d.usable == 1);
    d = evaluate_team_picker_candidate(&row, meta(1, 100, 5000, 1499), 6000, true, policy);
    CHECK(d.freshness == CandidateFreshness::StaleFallback && d.usable == 1);

    // Expired TTL and clock skew are stale fallbacks when allowed.
    d = evaluate_team_picker_candidate(&row, meta(1, 100, 5000, 1500),
                                       5000 + policy.max_age_ms + 1, true, policy);
    CHECK(d.freshness == CandidateFreshness::StaleFallback && d.usable == 1);
    d = evaluate_team_picker_candidate(&row, meta(1, 100, 5000, 1500), 4999, true, policy);
    CHECK(d.freshness == CandidateFreshness::StaleFallback && d.usable == 1);

    // Policy that forbids stale fallback defers the refresh instead of dropping/pausing.
    CandidatePickerPolicy strict;
    strict.allow_stale_fallback = false;
    d = evaluate_team_picker_candidate(&row, meta(1, 300, 5000, 1500), 6000, true, strict);
    CHECK(d.step == TeamPickerStep::DeferredRefresh);
    CHECK(d.freshness == CandidateFreshness::DeferredRefresh);
    CHECK(d.usable == 0 && d.deferred == 1 && d.enforce_second_move == 0);
    // Strict policy still keeps Fresh entries usable/enforced.
    d = evaluate_team_picker_candidate(&row, meta(1, 100, 5000, 1500), 6000, true, strict);
    CHECK(d.step == TeamPickerStep::Fresh && d.usable == 1 && d.enforce_second_move == 1);
    // No second-move requirement never enforces.
    d = evaluate_team_picker_candidate(&row, meta(1, 100, 5000, 1500), 6000, false, policy);
    CHECK(d.enforce_second_move == 0);

    // Cache lookup/store/update/cap behaviour.
    TeamPickerCandidateCache table[3];
    CHECK(find_team_picker_cache(table, 3, 7) == nullptr);
    int n = store_team_picker_cache(table, 0, 3, 7, meta(1, 1, 100, 10), false);
    CHECK(n == 1);
    CHECK(find_team_picker_cache(table, n, 7) == &table[0]);
    CHECK(table[0].sync.cp == 10 && table[0].second_move_unlocked == 0);
    CandidateSyncMeta updated = meta(1, 2, 200, 11);
    n = store_team_picker_cache(table, n, 3, 7, updated, true);
    CHECK(n == 1 && table[0].sync.cp == 11 && table[0].second_move_unlocked == 1);
    CHECK(table[0].sync.roster_generation == updated.roster_generation &&
          table[0].sync.moves_hash == updated.moves_hash &&
          table[0].sync.snapshot_epoch_ms == updated.snapshot_epoch_ms &&
          table[0].sync.cp == updated.cp);
    n = store_team_picker_cache(table, n, 3, 8, meta(1, 3, 300, 12), false);
    n = store_team_picker_cache(table, n, 3, 9, meta(1, 4, 400, 13), false);
    CHECK(n == 3);
    // Full table replaces slot 0 for a new id rather than growing past cap.
    n = store_team_picker_cache(table, n, 3, 10, meta(1, 5, 500, 14), false);
    CHECK(n == 3 && table[0].pokemon_id == 10 && table[0].valid == 1);
    CHECK(find_team_picker_cache(table, n, 8) != nullptr);
    CHECK(find_team_picker_cache(table, n, 10) != nullptr);
    CHECK(store_team_picker_cache(nullptr, 0, 3, 1, updated, true) == 0);

    if (failures) {
        std::printf("FAIL pvp_team_picker_cold: %d failure(s)\n", failures);
        return 1;
    }
    std::puts("PASS pvp_team_picker_cold: fresh, stale fallback, deferred refresh, second-move policy and cache");
    return 0;
}
