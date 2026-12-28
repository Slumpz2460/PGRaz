#pragma once
// Cold-path PvP predictor. Reads the published CombatSnapshot through
// try_read_snapshot() only. pvp_rank and HoloPokemonMoveExt enrichment live here and
// must never be called from the noexcept hooks or the seqlock publish path.
#include "smart_battle.hpp"
#include "../gbl_predict.h"

#include <cstdint>

namespace pgr_sbg {
namespace cold {

// ----- 1..5 turn fast-move duration table --------------------------------------
constexpr int kFastMoveTurnCount = 5;
constexpr int kFastMoveTurnMs[kFastMoveTurnCount] = {500, 1000, 1500, 2000, 2500};

struct FastMoveDurationRow {
    int turns;
    int duration_ms;
};
inline constexpr FastMoveDurationRow kFastMoveDurations[kFastMoveTurnCount] = {
    {1, 500}, {2, 1000}, {3, 1500}, {4, 2000}, {5, 2500},
};

// Clamps turns to 1..5 and returns the matching duration in milliseconds.
inline constexpr int fast_move_duration_ms(int turns) noexcept {
    if (turns < 1) turns = 1;
    if (turns > kFastMoveTurnCount) turns = kFastMoveTurnCount;
    return kFastMoveTurnMs[turns - 1];
}

// Nearest 1..5 turn bucket for a fast-move duration; unknown/zero durations map to 1.
inline constexpr int fast_move_turns(int duration_ms) noexcept {
    if (duration_ms <= 0) return 1;
    int best = 1;
    int best_delta = duration_ms > kFastMoveTurnMs[0] ? duration_ms - kFastMoveTurnMs[0]
                                                      : kFastMoveTurnMs[0] - duration_ms;
    for (int i = 1; i < kFastMoveTurnCount; ++i) {
        const int delta = duration_ms > kFastMoveTurnMs[i] ? duration_ms - kFastMoveTurnMs[i]
                                                           : kFastMoveTurnMs[i] - duration_ms;
        if (delta < best_delta) {
            best = i + 1;
            best_delta = delta;
        }
    }
    return best;
}

// ----- Energy gain / cost projection -------------------------------------------
struct EnergyProjection {
    uint8_t side;
    uint8_t valid;
    uint8_t charged_ready;
    uint8_t charged_index;  // 0 or 1 when charged_ready, 0xFF otherwise
    int32_t turns;
    int32_t fast_moves;
    int32_t duration_ms;
    int32_t energy_before;
    int32_t energy_gain;
    int32_t energy_after;
    int32_t charged_cost;
    int32_t next_charged_cost;
};

// Pure projection over scalar inputs: one fast move per turn, clamped to 1..5 turns.
EnergyProjection project_energy(int32_t energy_now, int32_t fast_energy_gain, int32_t fast_move_ms,
                                const int32_t charged_cost[2], int32_t charged_count, int32_t turns) noexcept;

// Snapshot projection for one actor side. Reads only snap.sides[side].
EnergyProjection project_energy(const CombatSnapshot &snap, uint8_t side, int32_t turns) noexcept;

// ----- CMP tie-break -----------------------------------------------------------
enum CmpResult : int32_t {
    kCmpOpponentWins = -1,
    kCmpTie = 0,
    kCmpPlayerWins = 1,
};

// Pokemon GO CMP tie-break: higher attack stat throws first; an exact attack tie goes
// to the trainer that initiated the charged move first, otherwise it is a tie.
CmpResult cmp_tie_break(double player_attack, double opponent_attack, bool player_initiated) noexcept;
CmpResult cmp_tie_break(const CombatSnapshot &snap, bool player_initiated) noexcept;

// ----- pvp_rank enrichment (cold only) -----------------------------------------
struct RankEnrichment {
    uint8_t available;
    uint8_t kept;
    uint8_t shadow;
    uint8_t reserved;
    int32_t league;
    int32_t rank;
    int32_t cp;
    int32_t level_index;
    int32_t species_index;
    int32_t rank_limit;
};

// Cold path: pgr_pvp::rank() is evaluated only from here, never from a hook.
RankEnrichment enrich_pvp_rank(const CombatSide &side, int32_t league, int32_t rank_limit = 4096,
                               int32_t meta_limit = 0) noexcept;

// ----- HoloPokemonMoveExt cold lookup ------------------------------------------
struct HoloMoveExtRow {
    int32_t move_id;
    int32_t type;
    int32_t power;
    int32_t energy_delta;
    int32_t duration_ms;
};

struct HoloMoveExtTable {
    const HoloMoveExtRow *rows;
    int32_t count;
};

// Cold lookup helper. The game's HoloPokemonMoveExt rows are resolved/cached on the
// cold owner thread; hooks only ever see the plain MoveView values already in the
// snapshot.
const HoloMoveExtRow *find_holo_move_ext(const HoloMoveExtTable &table, int32_t move_id) noexcept;

// Cold refresh of one side's move views from the cached HoloPokemonMoveExt table.
// Returns true when at least one move view was refreshed. Never call from a hook.
bool apply_move_ext_cold(CombatSnapshot &snap, uint8_t side, const HoloMoveExtTable &table) noexcept;

// ----- Cold CombatMoveSettingsProto / CombatMoveBuffsProto reads ----------------
// 0.441.2 verified offsets: UniqueId +0x10, Power +0x18, DurationTurns +0x28,
// EnergyDelta +0x2C, Buffs +0x30; CombatMoveBuffsProto.BuffActivationChance +0x20.
// These raw offset reads run only on the cold owner thread / cold caches, never in a hook.
struct CombatMoveSettingsView {
    int32_t unique_id;
    int32_t power;
    int32_t duration_turns;
    int32_t energy_delta;
    int32_t buff_activation_chance;
    int32_t buff_mask;
    uint8_t has_buffs;
    uint8_t move2_purified_exclusive;
    uint8_t reserved[2];
};
static_assert(std::is_trivially_copyable_v<CombatMoveSettingsView>,
              "CombatMoveSettingsView must stay POD");

bool read_combat_move_settings_cold(const void *settings_proto,
                                    CombatMoveSettingsView &out) noexcept;
// Fills one FoeMovePredictor candidate from a CombatMoveSettingsProto and the
// get_Move2IsPurifiedExclusive (0xB34A838) observation. Cold path only.
bool apply_move_settings_to_predictor_cold(FoeMovePredictor &predictor, int slot,
                                           const void *settings_proto,
                                           bool purified_exclusive,
                                           const char *move_name = nullptr,
                                           int32_t foe_dex = 0, int32_t foe_type1 = 0,
                                           int32_t foe_type2 = 0,
                                           pgr_gbl_predict::PriorLookup *session = nullptr) noexcept;

// ----- Static PvP priors + move_buffs.json (cold only) --------------------------
// Static table lookup: dex:<id>[t1/t2] -> dex:<id> -> "*", 0/0 inherits the
// session's last valid typing, probabilities are floored/normalized (1e-4).
// Weights are scaled to 1..10000 for FoeMovePredictor::prior_weights.
int32_t prior_weight_for_move_cold(int32_t foe_dex, int32_t foe_type1, int32_t foe_type2,
                                   const char *move_name,
                                   pgr_gbl_predict::PriorLookup *session = nullptr) noexcept;
// MoveBuffBits tags from move_buffs.json (107 moves); 0 when the move has no buff row.
int32_t static_buff_mask_cold(const char *move_name) noexcept;
// Bounded tie-break bonus (x1000) from moves_meta dpe/cost and buff pressure.
int32_t prior_tie_break_x1000_cold(const char *move_name, bool observed) noexcept;
// Seeds prior_weights and fallback buff masks for existing predictor candidates.
// move_names[i] is the candidate in slot order; missing/empty names are skipped.
int32_t seed_foe_prior_cold(FoeMovePredictor &predictor, int32_t foe_dex, int32_t foe_type1,
                            int32_t foe_type2, const char *const *move_names,
                            pgr_gbl_predict::PriorLookup *session = nullptr) noexcept;

// ----- Cold evaluation ---------------------------------------------------------
struct ColdEvaluation {
    uint8_t valid;
    uint8_t stale;
    uint8_t player_can_act;
    uint8_t auto_swap_allowed;
    uint8_t forced_switch;
    uint8_t post_match_window;
    uint8_t reserved[2];
    uint64_t frame_seq;
    uint64_t tick_ms;
    int32_t actor_side;
    int32_t cmp;
    int32_t post_match;
    EnergyProjection projection;
    RankEnrichment player_rank;
    SwapLatch latch;
};

// Reads the snapshot once via try_read_snapshot, then runs the cold enrichment.
ColdEvaluation evaluate_cold(uint64_t now_ms, uint64_t max_age_ms = kSnapshotMaxAgeMs,
                             int32_t league = 0, int32_t rank_limit = 4096) noexcept;

}  // namespace cold
}  // namespace pgr_sbg
