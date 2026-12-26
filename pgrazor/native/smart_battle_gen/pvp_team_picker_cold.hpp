#pragma once
// Cold-path GBL team picker helpers built on pvp_candidate_guard.hpp.
//
// Never called from the Dobby hooks or the CombatSnapshot seqlock publish path. Auto-Pick
// runs this on the Unity owner thread after reading the Pokemon bag, so valid box entries
// stay populated when roster/move/CP timestamps refresh instead of dropping to "no valid
// party". Allocation-free, noexcept and arm64-v8a ABI-safe.
#include "pvp_candidate_guard.hpp"

#include <cstdint>
#include <type_traits>

namespace pgr_sbg {

// Last known sync metadata for one box Pokemon, keyed by PokemonProto id.
struct TeamPickerCandidateCache {
    uint64_t pokemon_id = 0;
    CandidateSyncMeta sync{};
    uint8_t second_move_unlocked = 0;
    uint8_t valid = 0;
    uint8_t reserved[6] = {};
};

static_assert(std::is_trivially_copyable_v<TeamPickerCandidateCache>,
              "TeamPickerCandidateCache must stay a POD for cold-path copies");
static_assert(std::is_standard_layout_v<TeamPickerCandidateCache>,
              "TeamPickerCandidateCache must stay standard layout on arm64-v8a");

enum class TeamPickerStep : uint8_t {
    NewCandidate = 0,     // first scan for this Pokemon id
    Fresh = 1,            // identity matches and timestamp is inside the TTL
    StaleFallback = 2,    // identity/TTL changed, kept usable by policy
    DeferredRefresh = 3,  // identity/TTL changed and policy forbids stale fallback
};

struct TeamPickerDecision {
    TeamPickerStep step = TeamPickerStep::NewCandidate;
    CandidateFreshness freshness = CandidateFreshness::Fresh;
    uint8_t usable = 0;
    uint8_t deferred = 0;
    uint8_t enforce_second_move = 0;
    uint8_t reserved = 0;
};

static_assert(sizeof(TeamPickerStep) == 1, "TeamPickerStep must stay uint8_t sized");

inline const TeamPickerCandidateCache *find_team_picker_cache(
    const TeamPickerCandidateCache *rows, int count, uint64_t pokemon_id) noexcept {
    if (!rows || count <= 0 || !pokemon_id) return nullptr;
    for (int i = 0; i < count; ++i) {
        if (rows[i].valid && rows[i].pokemon_id == pokemon_id) return &rows[i];
    }
    return nullptr;
}

// Evaluates one box candidate against its cached sync metadata.
//   * NewCandidate -> usable (first scan), second-move enforcement stays strict.
//   * Fresh -> usable, cache row should be refreshed.
//   * StaleFallback -> still usable so a stale candidate is never dropped; second-move
//     enforcement may be relaxed when the policy allows it on stale data.
//   * DeferredRefresh -> not usable this scan; the caller keeps its previous candidate
//     list populated and retries instead of pausing with "no valid party".
inline TeamPickerDecision evaluate_team_picker_candidate(
    const TeamPickerCandidateCache *cached, const CandidateSyncMeta &latest, uint64_t now_ms,
    bool require_second_move, const CandidatePickerPolicy &policy) noexcept {
    TeamPickerDecision out;
    if (!cached) {
        out.step = TeamPickerStep::NewCandidate;
        out.freshness = CandidateFreshness::Fresh;
        out.usable = 1;
        out.enforce_second_move =
            should_enforce_second_move_unlock(CandidateFreshness::Fresh, require_second_move,
                                              policy)
                ? 1
                : 0;
        return out;
    }
    const CandidateFreshness freshness = evaluate_candidate_freshness(
        cached->sync, latest, now_ms, policy.max_age_ms, policy.allow_stale_fallback);
    out.freshness = freshness;
    if (freshness == CandidateFreshness::DeferredRefresh) {
        out.step = TeamPickerStep::DeferredRefresh;
        out.usable = 0;
        out.deferred = 1;
        return out;
    }
    out.step = freshness == CandidateFreshness::Fresh ? TeamPickerStep::Fresh
                                                      : TeamPickerStep::StaleFallback;
    out.usable = 1;
    out.enforce_second_move =
        should_enforce_second_move_unlock(freshness, require_second_move, policy) ? 1 : 0;
    return out;
}

// Inserts or refreshes one cache row. Returns the new row count in [0, cap]. When the
// table is full a new id replaces the oldest slot instead of growing the table.
inline int store_team_picker_cache(TeamPickerCandidateCache *rows, int count, int cap,
                                   uint64_t pokemon_id, const CandidateSyncMeta &sync,
                                   bool second_move_unlocked) noexcept {
    if (!rows || cap <= 0 || !pokemon_id) return count < 0 ? 0 : count;
    for (int i = 0; i < count; ++i) {
        if (rows[i].valid && rows[i].pokemon_id == pokemon_id) {
            rows[i].sync = sync;
            rows[i].second_move_unlocked = second_move_unlocked ? 1 : 0;
            return count;
        }
    }
    for (int i = 0; i < count; ++i) {
        if (!rows[i].valid) {
            rows[i] = TeamPickerCandidateCache{};
            rows[i].pokemon_id = pokemon_id;
            rows[i].sync = sync;
            rows[i].second_move_unlocked = second_move_unlocked ? 1 : 0;
            rows[i].valid = 1;
            return count;
        }
    }
    if (count >= cap) {
        TeamPickerCandidateCache &row = rows[0];
        row = TeamPickerCandidateCache{};
        row.pokemon_id = pokemon_id;
        row.sync = sync;
        row.second_move_unlocked = second_move_unlocked ? 1 : 0;
        row.valid = 1;
        return count;
    }
    TeamPickerCandidateCache &row = rows[count];
    row = TeamPickerCandidateCache{};
    row.pokemon_id = pokemon_id;
    row.sync = sync;
    row.second_move_unlocked = second_move_unlocked ? 1 : 0;
    row.valid = 1;
    return count + 1;
}

}  // namespace pgr_sbg
