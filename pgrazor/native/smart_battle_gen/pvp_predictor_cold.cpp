// Cold-path PvP predictor implementation. No function in this file is reachable from
// the libil2cpp hook hot path or the seqlock publish path.
#include "pvp_predictor_cold.hpp"

#include "../pvp_rank.h"

#include <cmath>
#include <cstring>

namespace pgr_sbg {
namespace cold {

namespace {

bool valid_side_local(uint8_t side) noexcept {
    return side == SIDE_PLAYER || side == SIDE_OPPONENT;
}

int find_species_index(int32_t dex) noexcept {
    if (dex <= 0) return -1;
    const int count = pgr_pvp::species_count();
    int fallback = -1;
    for (int i = 0; i < count; ++i) {
        if (pgr_pvp::species_dex(i) != dex) continue;
        if (pgr_pvp::species_base(i)) return i;
        if (fallback < 0) fallback = i;
    }
    return fallback;
}

}  // namespace

EnergyProjection project_energy(int32_t energy_now, int32_t fast_energy_gain, int32_t fast_move_ms,
                                const int32_t charged_cost[2], int32_t charged_count, int32_t turns) noexcept {
    EnergyProjection out{};
    out.side = SIDE_UNKNOWN;
    out.charged_index = 0xFF;
    if (turns < 1) turns = 1;
    if (turns > kFastMoveTurnCount) turns = kFastMoveTurnCount;
    if (energy_now < 0) energy_now = 0;
    if (fast_energy_gain < 0) fast_energy_gain = 0;
    out.turns = turns;
    out.fast_moves = turns;
    out.duration_ms = fast_move_duration_ms(turns);
    out.energy_before = energy_now;
    out.energy_gain = fast_energy_gain * turns;
    out.energy_after = energy_now + out.energy_gain;
    out.valid = (fast_move_ms > 0 && fast_energy_gain > 0) ? 1 : 0;
    int32_t best_cost = 0;
    int32_t next_cost = 0;
    for (int i = 0; i < charged_count && i < 2; ++i) {
        if (!charged_cost) break;
        const int32_t cost = charged_cost[i];
        if (cost <= 0) continue;
        if (cost <= out.energy_after && (out.charged_index == 0xFF || cost < out.charged_cost)) {
            out.charged_ready = 1;
            out.charged_index = static_cast<uint8_t>(i);
            best_cost = cost;
        }
        if (cost > next_cost) next_cost = cost;
    }
    out.charged_cost = best_cost;
    out.next_charged_cost = next_cost;
    return out;
}

EnergyProjection project_energy(const CombatSnapshot &snap, uint8_t side, int32_t turns) noexcept {
    EnergyProjection out{};
    out.side = valid_side_local(side) ? side : static_cast<uint8_t>(SIDE_UNKNOWN);
    out.charged_index = 0xFF;
    if (!valid_side_local(side)) return out;
    const CombatSide &actor = snap.sides[side];
    if (!actor.present || actor.side != side) return out;
    int32_t costs[2] = {0, 0};
    int32_t count = 0;
    for (int i = 0; i < 2; ++i) {
        if (actor.charged[i].known && actor.charged[i].energy_delta > 0) {
            costs[count++] = actor.charged[i].energy_delta;
        }
    }
    out = project_energy(actor.current_energy, actor.fast.energy_delta, actor.fast.duration_ms,
                         costs, count, turns);
    out.side = side;
    return out;
}

CmpResult cmp_tie_break(double player_attack, double opponent_attack, bool player_initiated) noexcept {
    // Guard NaN/negative stat reads: unknown stats fall through to the initiation rule.
    const bool player_ok = player_attack > 0.0;
    const bool opponent_ok = opponent_attack > 0.0;
    if (player_ok && opponent_ok) {
        if (player_attack > opponent_attack) return kCmpPlayerWins;
        if (player_attack < opponent_attack) return kCmpOpponentWins;
    }
    if (player_initiated) return kCmpPlayerWins;
    return kCmpTie;
}

CmpResult cmp_tie_break(const CombatSnapshot &snap, bool player_initiated) noexcept {
    const CombatSide &player = snap.sides[SIDE_PLAYER];
    const CombatSide &opponent = snap.sides[SIDE_OPPONENT];
    if (!player.present || !opponent.present) return kCmpTie;
    return cmp_tie_break(player.attack_stat, opponent.attack_stat, player_initiated);
}

RankEnrichment enrich_pvp_rank(const CombatSide &side, int32_t league, int32_t rank_limit,
                               int32_t meta_limit) noexcept {
    RankEnrichment out{};
    out.league = league;
    out.rank_limit = rank_limit > 0 ? rank_limit : 4096;
    out.species_index = find_species_index(side.species_id);
    if (out.species_index < 0 || league < 0 || league >= pgr_pvp::kLeagues) return out;
    if (side.attack_iv < 0 || side.attack_iv > 15 || side.defense_iv < 0 || side.defense_iv > 15 ||
        side.stamina_iv < 0 || side.stamina_iv > 15) {
        return out;
    }
    // Cold pvp_rank enrichment: never executed from a hook or the publish path.
    int level_index = 0;
    int cp = 0;
    const int rank = pgr_pvp::rank(out.species_index, league, side.attack_iv, side.defense_iv,
                                   side.stamina_iv, &level_index, &cp);
    if (rank <= 0) return out;
    out.available = 1;
    out.rank = rank;
    out.cp = cp;
    out.level_index = level_index;
    out.shadow = 0;
    (void)meta_limit;
    out.kept = (rank <= out.rank_limit) ? 1 : 0;
    return out;
}

const HoloMoveExtRow *find_holo_move_ext(const HoloMoveExtTable &table, int32_t move_id) noexcept {
    if (!table.rows || table.count <= 0 || move_id <= 0) return nullptr;
    for (int32_t i = 0; i < table.count; ++i) {
        if (table.rows[i].move_id == move_id) return &table.rows[i];
    }
    return nullptr;
}

bool apply_move_ext_cold(CombatSnapshot &snap, uint8_t side, const HoloMoveExtTable &table) noexcept {
    if (!valid_side_local(side) || !table.rows || table.count <= 0) return false;
    CombatSide &actor = snap.sides[side];
    if (!actor.present || actor.side != side) return false;
    bool changed = false;
    MoveView *views[3] = {&actor.fast, &actor.charged[0], &actor.charged[1]};
    for (MoveView *view : views) {
        if (view->id <= 0) continue;
        const HoloMoveExtRow *row = find_holo_move_ext(table, view->id);
        if (!row) continue;
        view->type = row->type;
        view->power = row->power;
        view->energy_delta = row->energy_delta;
        view->duration_ms = row->duration_ms;
        view->known = 1;
        changed = true;
    }
    return changed;
}

bool read_combat_move_settings_cold(const void *settings_proto,
                                    CombatMoveSettingsView &out) noexcept {
    out = CombatMoveSettingsView{};
    if (!settings_proto) return false;
    const uint8_t *bytes = static_cast<const uint8_t *>(settings_proto);
    std::memcpy(&out.unique_id, bytes + off::CombatMoveSettingsProto::kUniqueId,
                sizeof(out.unique_id));
    std::memcpy(&out.power, bytes + off::CombatMoveSettingsProto::kPower, sizeof(out.power));
    std::memcpy(&out.duration_turns, bytes + off::CombatMoveSettingsProto::kDurationTurns,
                sizeof(out.duration_turns));
    std::memcpy(&out.energy_delta, bytes + off::CombatMoveSettingsProto::kEnergyDelta,
                sizeof(out.energy_delta));
    const void *buffs = nullptr;
    std::memcpy(&buffs, bytes + off::CombatMoveSettingsProto::kBuffs, sizeof(buffs));
    if (buffs) {
        out.has_buffs = 1;
        const uint8_t *bb = static_cast<const uint8_t *>(buffs);
        std::memcpy(&out.buff_activation_chance,
                    bb + off::CombatMoveBuffsProto::kBuffActivationChance,
                    sizeof(out.buff_activation_chance));
        int32_t self_atk = 0, self_def = 0, target_atk = 0, target_def = 0;
        std::memcpy(&self_atk, bb + off::CombatMoveBuffsProto::kAttackerAttackStatChange,
                    sizeof(self_atk));
        std::memcpy(&self_def, bb + off::CombatMoveBuffsProto::kAttackerDefenseStatChange,
                    sizeof(self_def));
        std::memcpy(&target_atk, bb + off::CombatMoveBuffsProto::kTargetAttackStatChange,
                    sizeof(target_atk));
        std::memcpy(&target_def, bb + off::CombatMoveBuffsProto::kTargetDefenseStatChange,
                    sizeof(target_def));
        out.buff_mask = move_buff_mask_from_deltas(self_atk, self_def, target_atk, target_def);
        const void *modifier = nullptr;
        std::memcpy(&modifier, bytes + off::CombatMoveSettingsProto::kModifier, sizeof(modifier));
        if (modifier) out.buff_mask |= kMoveBuffStat;
    }
    return out.unique_id > 0;
}

int32_t prior_weight_for_move_cold(int32_t foe_dex, int32_t foe_type1, int32_t foe_type2,
                                   const char *move_name,
                                   pgr_gbl_predict::PriorLookup *session) noexcept {
    if (!move_name || !move_name[0] || foe_dex <= 0) return 0;
    pgr_gbl_predict::PriorLookup local;
    pgr_gbl_predict::PriorLookup *lookup = session ? session : &local;
    if (lookup != &local && (foe_type1 > 0 || foe_type2 > 0)) {
        lookup->note_typing(foe_type1, foe_type2);
    }
    const double probability = lookup->probability(foe_dex, foe_type1, foe_type2, move_name);
    if (!(probability > 0.0)) return 0;
    long long weight = static_cast<long long>(std::llround(probability * 10000.0));
    if (weight < 1) weight = 1;
    if (weight > 10000) weight = 10000;
    return static_cast<int32_t>(weight);
}

int32_t static_buff_mask_cold(const char *move_name) noexcept {
    return static_cast<int32_t>(pgr_gbl_predict::move_buff_bits(move_name));
}

int32_t prior_tie_break_x1000_cold(const char *move_name, bool observed) noexcept {
    const double bonus = pgr_gbl_predict::prior_tie_break_bonus(move_name, observed);
    return static_cast<int32_t>(std::llround(bonus * 1000.0));
}

int32_t seed_foe_prior_cold(FoeMovePredictor &predictor, int32_t foe_dex, int32_t foe_type1,
                            int32_t foe_type2, const char *const *move_names,
                            pgr_gbl_predict::PriorLookup *session) noexcept {
    if (!move_names || foe_dex <= 0) return 0;
    pgr_gbl_predict::PriorLookup local;
    pgr_gbl_predict::PriorLookup *lookup = session ? session : &local;
    if (lookup != &local && (foe_type1 > 0 || foe_type2 > 0)) {
        lookup->note_typing(foe_type1, foe_type2);
    }
    const int count = predictor.candidate_count;
    int seeded = 0;
    for (int i = 0; i < count && i < kFoePredictorCandidates; ++i) {
        const char *name = move_names[i];
        if (!name || !name[0]) continue;
        const double probability = lookup->probability(foe_dex, foe_type1, foe_type2, name);
        if (probability > 0.0) {
            long long weight = static_cast<long long>(std::llround(probability * 10000.0));
            if (weight < 1) weight = 1;
            if (weight > 10000) weight = 10000;
            predictor.prior_weights[i] = static_cast<int32_t>(weight);
            ++seeded;
        }
        if (predictor.candidate_buff_mask[i] == 0) {
            predictor.candidate_buff_mask[i] = static_buff_mask_cold(name);
        }
    }
    return seeded;
}

bool apply_move_settings_to_predictor_cold(FoeMovePredictor &predictor, int slot,
                                           const void *settings_proto,
                                           bool purified_exclusive,
                                           const char *move_name,
                                           int32_t foe_dex, int32_t foe_type1,
                                           int32_t foe_type2,
                                           pgr_gbl_predict::PriorLookup *session) noexcept {
    CombatMoveSettingsView view{};
    if (!read_combat_move_settings_cold(settings_proto, view)) return false;
    const int32_t cost = view.energy_delta < 0 ? -view.energy_delta : view.energy_delta;
    const int32_t prior_weight = (move_name && move_name[0] && foe_dex > 0)
            ? prior_weight_for_move_cold(foe_dex, foe_type1, foe_type2, move_name, session)
            : 0;
    if (!set_foe_move_candidate(predictor, slot, view.unique_id, cost, view.power,
                                view.duration_turns, prior_weight)) {
        return false;
    }
    for (int i = 0; i < kFoePredictorCandidates; ++i) {
        if (predictor.candidate_move_ids[i] != view.unique_id) continue;
        predictor.buff_activation_chance[i] = view.buff_activation_chance;
        int32_t buff_mask = view.buff_mask;
        if (buff_mask == 0 && move_name && move_name[0]) {
            buff_mask = static_buff_mask_cold(move_name);
        }
        predictor.candidate_buff_mask[i] = buff_mask;
        if (purified_exclusive) predictor.move2_purified_exclusive = 1;
        return true;
    }
    return false;
}

ColdEvaluation evaluate_cold(uint64_t now_ms, uint64_t max_age_ms, int32_t league,
                             int32_t rank_limit) noexcept {
    ColdEvaluation out{};
    CombatSnapshot snap;
    if (!try_read_snapshot(snap)) {
        out.stale = 1;
        return out;
    }
    out.valid = snap.valid;
    out.stale = is_snapshot_stale(snap, now_ms, max_age_ms) ? 1 : 0;
    out.frame_seq = snap.frame_seq;
    out.tick_ms = snap.tick_ms;
    out.actor_side = snap.actor_side;
    out.post_match_window = snap.post_match_window;
    out.post_match = static_cast<int32_t>(post_match_decision(snap.reward_status));
    out.player_can_act = (!out.stale && can_issue_fast_action(snap, SIDE_PLAYER)) ? 1 : 0;
    update_swap_latch(out.latch, snap, SIDE_PLAYER);
    out.forced_switch = forced_switch_pending(out.latch) ? 1 : 0;
    out.auto_swap_allowed = latch_allows_auto_swap(out.latch, snap, now_ms, max_age_ms) ? 1 : 0;
    if (!out.stale) {
        const int turns = fast_move_turns(snap.sides[SIDE_PLAYER].fast.duration_ms);
        out.projection = project_energy(snap, SIDE_PLAYER, turns);
        out.cmp = static_cast<int32_t>(cmp_tie_break(snap, false));
        if (snap.sides[SIDE_PLAYER].present) {
            out.player_rank = enrich_pvp_rank(snap.sides[SIDE_PLAYER], league, rank_limit);
        }
    }
    return out;
}

}  // namespace cold
}  // namespace pgr_sbg
