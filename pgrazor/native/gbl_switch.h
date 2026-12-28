#pragma once
// Smart type-effectiveness switching for GBL / trainer battles.
// Uses the 18x18 Pokemon GO type chart from battle_counter.h (1.6x super effective, 1.0x neutral,
// 0.625x resisted, 0.390625x double resisted/immune, stacked multiplicatively on dual types) and
// multiplies by 1.2x STAB when move typing is known. Pure math: gbl_autopvp.cpp fills the live
// context from telemetry and logs swap_score, foe_types and cooldown_ms.
#include "battle_counter.h"
#include "gbl_predict.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace pgr_gbl_switch {

using pgr_counter::Move;

enum class Matchup { Weak, Neutral, Resisted, DoubleResisted };

// Single resisted (0.625) is not a hard block; only double resisted/immune (0.390625) is.
inline double effectiveness(int move_type, const int target[2]) {
    return pgr_gbl_predict::effectiveness(move_type, target);
}

inline Matchup classify(double mult) {
    if (mult >= 1.6 - 1e-9) return Matchup::Weak;  // super effective against target
    if (mult <= 0.390625 + 1e-9) return Matchup::DoubleResisted;
    if (mult <= 0.625 + 1e-9) return Matchup::Resisted;
    return Matchup::Neutral;
}

inline Matchup move_matchup(int move_type, const int target[2]) {
    return classify(effectiveness(move_type, target));
}

inline bool hard_blocked(int move_type, const int target[2]) {
    // Only a double resist / immunity blocks; a single resist still does useful damage.
    return move_matchup(move_type, target) == Matchup::DoubleResisted;
}

inline double stab(int move_type, const int types[2]) {
    return pgr_gbl_predict::stab(move_type, types);
}

struct BenchMon {
    int index = -1;  // party slot
    int hp = 0, max_hp = 0;
    int type[2] = {0, 0};
    double attack = 170.0, defense = 170.0;
    Move fast;
    Move charged[2];
    bool known = false;
};

struct SwitchContext {
    int active_type[2] = {0, 0};
    double active_attack = 170.0, active_defense = 170.0;
    int active_hp = 0, active_max_hp = 0, active_energy = 0;
    int active_shields = -1;
    Move active_fast;
    Move active_charged[2];
    int foe_type[2] = {0, 0};
    double foe_attack = 170.0, foe_defense = 170.0;
    int foe_hp = 0, foe_max_hp = 0, foe_shields = -1;
    Move foe_fast;
    Move foe_charged[2];
    uint64_t now_ms = 0;
    uint64_t last_switch_ms = 0;
    uint64_t last_charge_ms = 0;
    uint64_t last_shield_ms = 0;
    // Remaining GBL switch timer reported by the live game state (0 when not exposed).
    uint64_t game_switch_timer_ms = 0;
    // True when the game's own state proves the active Pokemon will faint before its charged
    // move can fire (for example its queued actions contain no charged attack).
    bool guaranteed_faint = false;
    // Prediction-engine state: foe energy, fast-move phase, 0-turn post-charge window,
    // banked-switch / forced-swap flags, local EWMA species prior and bait/nuke ratio.
    int foe_energy = 0;
    bool fast_move_phase = false;
    bool post_charge_zero_turn = false;
    bool banked_switch = false;
    bool force_swap = false;
    double species_prior = 0.5;
    double bait_ratio = 1.0;
    // Monotonic deadline for the 0-turn post-charge swap window (0 when closed).
    uint64_t post_charge_window_until_ms = 0;
    // Catch-legality / voluntary swap availability and vNext GUI quarantine flags.
    bool voluntary_swap_available = true;
    bool vnext_gui_missing = false;
    bool combat_state_v2_available = true;
    bool observed_move_active = false;
    // vNext fast-attack gesture is disabled (unsafe input). This blocks fast taps only;
    // voluntary swaps use the swap UI, so they stay legal when the other gates pass.
    bool gesture_disabled = false;
    // Turn gate from BattleActorState.SwapAvailableTurn (+0x78) and current turn.
    // Defaults (0/0) keep older callers/tests allowed.
    int current_turn = 0;
    int swap_available_turn = 0;
    // vNext input gate and cinematic/fade watermark observations.
    bool ui_input_blocked = false;
    bool cinematic_watermark = false;
};

// Catch-swap quarantine: when the vNext GUI or CombatStateV2 is unavailable, only a
// confirmed OBSERVED move can justify a speculative voluntary swap.
inline bool catch_swap_quarantined(const SwitchContext &ctx) {
    return (ctx.vnext_gui_missing || !ctx.combat_state_v2_available) && !ctx.observed_move_active;
}

// Catch legality / voluntary swap availability, separate from switchTimerMs <= 0, the
// 45s cooldown and the turn gate (forced-KO and post-charge windows bypass the cooldown
// gate only). The gesture_disabled flag is deliberately NOT a gate here: the swap path
// does not use the fast-attack gesture. disableFastAttackInputs while swapping is still
// allowed when cooldown/timer are 0, a bench exists, the matchup delta passes and
// current_turn >= swap_available_turn.
inline bool has_voluntary_swap_available(const SwitchContext &ctx) {
    if (!ctx.voluntary_swap_available) return false;
    if (catch_swap_quarantined(ctx)) return false;
    return true;
}

inline bool post_charge_window_open(const SwitchContext &ctx) {
    if (ctx.post_charge_zero_turn) return true;
    return pgr_gbl_predict::post_charge_window_active(ctx.now_ms, ctx.post_charge_window_until_ms);
}

// Canonical GBL switch/charge locks shared with gbl_autopvp.cpp (static_asserted there).
constexpr uint64_t kChargeSwitchLockMs = 2000;  // lock after charge/shield dispatch
constexpr uint64_t kSwitchCooldownMs = 45000;   // 45s GBL switch cooldown after a swap

struct Policy {
    uint64_t cooldown_ms = kSwitchCooldownMs;
    uint64_t switch_lock_ms = kChargeSwitchLockMs;
    int min_hp_pct = 25;             // low-HP swap is allowed below this fraction
    double swap_margin = 1.25;       // bench must be clearly better while healthy
    int energy_carry_moves = 2;      // keep energy if a charged move is this many fast moves away
    int healthy_hp_pct = 60;         // stricter margin while healthy
    double min_delta = 0.0;          // minimum net matchup delta for a voluntary swap
};

// Damage of a known move, including STAB (1.2x) and type effectiveness.
inline double move_damage(const Move &m, const int user_type[2], double attack, double defense,
                          const int target_type[2]) {
    if (!m.known || defense <= 0) return 0.0;
    return pgr_counter::hit(m, user_type, attack, defense, target_type);
}

// Offensive score of a bench Pokemon against the foe's typing.
inline double offensive_score(const BenchMon &mon, const SwitchContext &ctx) {
    if (!mon.known) return 0.0;
    double best_dps = 0.0;
    auto consider = [&](const Move &m) {
        if (!m.known || m.power <= 0) return;
        const double seconds = m.seconds > 0.05 ? m.seconds : 1.0;
        // Fast move: damage / duration. Charged move: damage / (duration + charge time).
        double time = seconds;
        if (m.charged && mon.fast.known && mon.fast.energy > 0 && m.energy > 0) {
            const double fasts = std::ceil(m.energy / mon.fast.energy);
            time += fasts * (mon.fast.seconds > 0.05 ? mon.fast.seconds : 1.0);
        }
        const double dmg = move_damage(m, mon.type, mon.attack, ctx.foe_defense, ctx.foe_type);
        if (dmg > 0.0) best_dps = std::max(best_dps, dmg / std::max(0.05, time));
    };
    consider(mon.fast);
    consider(mon.charged[0]);
    consider(mon.charged[1]);
    if (best_dps <= 0.0) {
        // No known moves: assume a same-type move so STAB applies.
        const int stab_type = mon.type[0] ? mon.type[0] : mon.type[1];
        const double mult = stab_type ? effectiveness(stab_type, ctx.foe_type) : 1.0;
        const double user_stab = stab_type ? 1.2 : 1.0;
        best_dps = mon.attack * 0.05 * user_stab * mult;
    }
    // Normalize to a stable 0..~2 range so offense and defense are comparable.
    return best_dps / 25.0;
}

// Defensive score: effective bulk against the foe's typing (STAB and effectiveness included).
inline double defensive_score(const BenchMon &mon, const SwitchContext &ctx) {
    if (!mon.known) return 0.0;
    const int hp = mon.hp > 0 ? mon.hp : mon.max_hp;
    if (hp <= 0) return 0.0;
    double threat = 0.0;
    auto consider = [&](const Move &m, int fallback_type) {
        const int type = m.known && m.type ? m.type : fallback_type;
        if (!type) return;
        const double mult = effectiveness(type, mon.type);
        const double stab_mult = 1.2;  // foe STAB assumed for its own typing
        const double power = m.known && m.power > 0 ? m.power : 12.0;
        threat = std::max(threat, power * stab_mult * mult);
    };
    if (ctx.foe_fast.known || ctx.foe_charged[0].known || ctx.foe_charged[1].known) {
        consider(ctx.foe_fast, ctx.foe_type[0]);
        consider(ctx.foe_charged[0], ctx.foe_type[0]);
        consider(ctx.foe_charged[1], ctx.foe_type[1] ? ctx.foe_type[1] : ctx.foe_type[0]);
    } else {
        consider(Move{}, ctx.foe_type[0]);
        consider(Move{}, ctx.foe_type[1]);
    }
    if (threat <= 0.0) threat = 12.0;
    // More observed bait moves than nukes means the next charged hit is less likely to
    // be a nuke; keep the neutral 1.0 scale at the default ratio of 1.0.
    const double bait_ratio = ctx.bait_ratio > 0.0 ? ctx.bait_ratio : 0.0;
    const double bait_scale = 2.0 / (1.0 + bait_ratio);
    if (bait_scale > 0.0 && bait_scale < 2.0) threat *= bait_scale;
    const double bulk = (double(hp) * std::max(1.0, mon.defense)) / 1000.0;
    return bulk / threat * 20.0;
}

inline double side_active_score(const pgr_gbl_predict::MatchupInput &in) {
    return pgr_gbl_predict::side_net_score(in);
}

// Combined offensive + defensive matchup score for a bench Pokemon.
inline double bench_score(const BenchMon &mon, const SwitchContext &ctx) {
    if (!mon.known || mon.hp <= 0) return 0.0;
    const double prior = ctx.species_prior < 0.0 ? 0.0 : (ctx.species_prior > 1.0 ? 1.0 : ctx.species_prior);
    const double prior_scale = 0.9 + 0.2 * prior;  // 1.0 at the neutral 0.5 prior
    return prior_scale * (0.55 * offensive_score(mon, ctx) + 0.45 * defensive_score(mon, ctx));
}

inline double active_score(const SwitchContext &ctx) {
    BenchMon active;
    active.index = -1;
    active.hp = ctx.active_hp;
    active.max_hp = ctx.active_max_hp;
    active.type[0] = ctx.active_type[0];
    active.type[1] = ctx.active_type[1];
    active.attack = ctx.active_attack;
    active.defense = ctx.active_defense;
    active.fast = ctx.active_fast;
    active.charged[0] = ctx.active_charged[0];
    active.charged[1] = ctx.active_charged[1];
    active.known = ctx.active_type[0] || ctx.active_type[1];
    return active.known ? bench_score(active, ctx) : 0.0;
}

// True when the active Pokemon is within 1-2 fast moves of a lethal charged attack (or has one
// ready), so swapping would throw the carried energy away.
inline bool energy_carry(const SwitchContext &ctx, const Policy &policy) {
    if (!ctx.active_fast.known || ctx.active_fast.energy <= 0) return false;
    const double energy = ctx.active_energy;
    const double gain = ctx.active_fast.energy;
    const int moves = std::max(1, policy.energy_carry_moves);
    for (const Move &m : ctx.active_charged) {
        if (!m.known || !m.charged || m.energy <= 0) continue;
        const double distance = (m.energy - energy) / gain;
        if (distance > moves + 1e-9) continue;
        if (ctx.foe_hp > 0) {
            const double dmg = move_damage(m, ctx.active_type, ctx.active_attack, ctx.foe_defense,
                                           ctx.foe_type);
            if (dmg < ctx.foe_hp) continue;  // not lethal: energy can be spent later
        }
        return true;
    }
    return false;
}

// Swap classes kept separate so logs/watchdog can tell a healthy alignment swap from a
// catch swap (incoming nuke with a viable bench resist) and a sacrificial swap.
enum class SwapKind : int {
    None = 0,
    SafeAlignment = 1,
    Catch = 2,
    Sacrificial = 3,
    Forced = 4,
};

struct Decision {
    int swap_index = -1;          // index into bench[] (not party slot)
    int party_index = -1;         // bench[swap_index].index
    int best_index = -1;          // best bench candidate even when a timer gate blocks
    int best_party_index = -1;
    double swap_score = 0.0;
    double active_score = 0.0;
    int foe_types[2] = {0, 0};
    uint64_t cooldown_ms = 0;     // remaining switch cooldown/lock when not swapping
    double net_delta = 0.0;       // predictor bench score minus active score
    bool fast_move_phase = false;
    bool post_charge_window = false;
    bool banked_switch = false;
    bool force_swap = false;
    bool voluntary_swap = false;
    SwapKind swap_kind = SwapKind::None;
    const char *why = "no_bench";
    // More specific cooldown detail while why == "cooldown_active".
    const char *block_detail = "";
};

// Incoming foe nuke threat for catch-swap classification: a known charged move with
// nuke power/cost that the foe can already throw (or is about to throw).
inline int incoming_nuke_type(const SwitchContext &ctx, double &out_power) {
    out_power = 0.0;
    int best_type = 0;
    double best_power = 0.0;
    for (int i = 0; i < 2; ++i) {
        const Move &m = ctx.foe_charged[i];
        if (!m.known || m.power <= 0.0 || m.type <= 0) continue;
        const bool nuke = m.power >= 90.0 || m.energy >= 55.0;
        if (!nuke) continue;
        const bool ready = ctx.foe_energy >= 45 || (m.energy > 0.0 && ctx.foe_energy >= int(m.energy + 0.5));
        if (ready && m.power > best_power) {
            best_power = m.power;
            best_type = m.type;
        }
    }
    out_power = best_power;
    return best_type;
}

inline bool bench_resists_type(const BenchMon &mon, int type) noexcept {
    if (type <= 0) return false;
    if (mon.type[0] <= 0 && mon.type[1] <= 0) return false;
    return effectiveness(type, mon.type) <= 0.625 + 1e-9;
}

// Live predictor inputs for one side of the net matchup delta (18x18 matrix, HP ratio,
// charged-ready bonus, bait/nuke ratio and local EWMA species prior).
inline pgr_gbl_predict::MatchupInput matchup_input(const BenchMon &mon, const SwitchContext &ctx,
                                                   bool active) {
    pgr_gbl_predict::MatchupInput in;
    in.self_type[0] = mon.type[0];
    in.self_type[1] = mon.type[1];
    in.self_attack = mon.attack > 0 ? mon.attack : 170.0;
    in.self_defense = mon.defense > 0 ? mon.defense : 170.0;
    in.self_hp = mon.hp > 0 ? mon.hp : mon.max_hp;
    in.self_max_hp = mon.max_hp > 0 ? mon.max_hp : mon.hp;
    in.foe_type[0] = ctx.foe_type[0];
    in.foe_type[1] = ctx.foe_type[1];
    in.foe_attack = ctx.foe_attack > 0 ? ctx.foe_attack : 170.0;
    in.foe_defense = ctx.foe_defense > 0 ? ctx.foe_defense : 170.0;
    in.foe_hp = ctx.foe_hp > 0 ? ctx.foe_hp : ctx.foe_max_hp;
    in.foe_max_hp = ctx.foe_max_hp > 0 ? ctx.foe_max_hp : ctx.foe_hp;
    in.fast_type = mon.fast.known ? mon.fast.type : 0;
    in.fast_power = mon.fast.known ? int(mon.fast.power) : 0;
    in.fast_energy = mon.fast.known ? int(mon.fast.energy) : 0;
    in.fast_ms = mon.fast.known ? int(mon.fast.seconds * 1000.0 + 0.5) : 0;
    for (int i = 0; i < 2; ++i) {
        if (mon.charged[i].known) {
            in.charge_type[i] = mon.charged[i].type;
            in.charge_power[i] = int(mon.charged[i].power);
            in.charge_energy[i] = int(mon.charged[i].energy);
            in.charge_ms[i] = int(mon.charged[i].seconds * 1000.0 + 0.5);
        }
    }
    in.self_energy = active ? ctx.active_energy : 0;
    in.foe_energy = ctx.foe_energy;
    in.bait_ratio = ctx.bait_ratio;
    in.species_prior = active ? 0.5 : ctx.species_prior;
    in.banked_switch = ctx.banked_switch;
    in.force_swap = ctx.force_swap;
    return in;
}

// Decides whether to swap and to which bench slot. Scores are computed before the cooldown /
// type gates so logs always show a meaningful swap_score, foe_types and cooldown_ms.
inline Decision decide(const SwitchContext &ctx, const BenchMon *bench, int bench_count,
                       const Policy &policy) {
    Decision out;
    out.foe_types[0] = ctx.foe_type[0];
    out.foe_types[1] = ctx.foe_type[1];
    if (!bench || bench_count <= 0) {
        out.why = "no_bench";
        return out;
    }
    if (!(ctx.foe_type[0] || ctx.foe_type[1])) {
        out.why = "foe types unknown";
        out.block_detail = "foe_types_unknown";
        return out;
    }
    if (!ctx.now_ms) {
        out.why = "clock unavailable";
        return out;
    }
    auto elapsed = [&](uint64_t since) -> uint64_t {
        return since && ctx.now_ms >= since ? ctx.now_ms - since : UINT64_MAX;
    };
    // Switch-timer lock: never queue a swap on top of a charged-move or shield animation, and
    // respect both the local swap cooldown and the live game switch timer when it is exposed.
    const uint64_t since_charge = elapsed(ctx.last_charge_ms);
    const uint64_t since_shield = elapsed(ctx.last_shield_ms);
    const uint64_t since_switch = elapsed(ctx.last_switch_ms);
    const uint64_t lock_charge = since_charge < policy.switch_lock_ms ? policy.switch_lock_ms - since_charge : 0;
    const uint64_t lock_shield = since_shield < policy.switch_lock_ms ? policy.switch_lock_ms - since_shield : 0;
    const uint64_t lock_switch = since_switch < policy.cooldown_ms ? policy.cooldown_ms - since_switch : 0;
    // Authoritative game switch timer (switchTimerMs) wins over the stale local 45s lock
    // when it is exposed. When the game reports no switch timer (0), the local 45s swap
    // cooldown is the fallback; the 2 s charge/shield animation lock (switch_timer_lock)
    // only adds wait while the game reports an active timer. So switchTimerMs=0,
    // cooldown_ms=0, bench > 0, current_turn >= SwapAvailableTurn and delta >= threshold
    // allow a voluntary/catch swap even while gestureDisabled=1 blocks fast-attack taps.
    const bool game_timer_exposed = ctx.game_switch_timer_ms > 0;
    const uint64_t anim_lock = std::max(lock_charge, lock_shield);
    const uint64_t switch_wait = game_timer_exposed ? ctx.game_switch_timer_ms : lock_switch;
    const uint64_t wait = std::max(switch_wait, game_timer_exposed ? anim_lock : 0);
    const bool fainted = ctx.active_hp <= 0;
    const bool low_hp = ctx.active_max_hp > 0 &&
                        ctx.active_hp * 100 <= ctx.active_max_hp * policy.min_hp_pct;
    const bool post_charge = post_charge_window_open(ctx);
    const bool forced = fainted || ctx.force_swap;
    // Forced-KO swaps bypass the cooldown gate; report no stale cooldown while forced.
    out.cooldown_ms = forced ? 0 : wait;
    out.fast_move_phase = ctx.fast_move_phase;
    out.post_charge_window = post_charge;
    out.banked_switch = ctx.banked_switch;
    out.force_swap = forced;
    const bool active_known = (ctx.active_type[0] || ctx.active_type[1]) != 0;
    BenchMon active_mon;
    active_mon.index = -1;
    active_mon.hp = ctx.active_hp;
    active_mon.max_hp = ctx.active_max_hp;
    active_mon.type[0] = ctx.active_type[0];
    active_mon.type[1] = ctx.active_type[1];
    active_mon.attack = ctx.active_attack;
    active_mon.defense = ctx.active_defense;
    active_mon.fast = ctx.active_fast;
    active_mon.charged[0] = ctx.active_charged[0];
    active_mon.charged[1] = ctx.active_charged[1];
    active_mon.known = true;
    const pgr_gbl_predict::MatchupInput active_in = matchup_input(active_mon, ctx, true);
    int best = -1;
    double best_score = 0.0;
    double best_active_score = 0.0;
    double best_delta = 0.0;
    double best_resist_score = 0.0;
    int best_resist = -1;
    for (int i = 0; i < bench_count; ++i) {
        if (!bench[i].known || bench[i].hp <= 0 || bench[i].max_hp <= 0) continue;
        const pgr_gbl_predict::MatchupDelta md =
            pgr_gbl_predict::net_matchup_delta(active_in, matchup_input(bench[i], ctx, false));
        const double score = md.bench_score > 0.0 ? md.bench_score : bench_score(bench[i], ctx);
        if (score <= 0.0) continue;
        // A double-resisted move is a hard block only when a better bench exists; track a
        // fallback separately so a single resist/neutral never becomes an absolute filter.
        if (score > best_score) {
            best_score = score;
            best_active_score = md.active_score > 0.0 ? md.active_score : active_score(ctx);
            best_delta = md.delta;
            best = i;
        }
        const int move_type = bench[i].fast.known && bench[i].fast.type ? bench[i].fast.type
                              : (bench[i].type[0] ? bench[i].type[0] : bench[i].type[1]);
        const int stab_type = bench[i].type[0] ? bench[i].type[0] : bench[i].type[1];
        const bool hard = hard_blocked(move_type, ctx.foe_type) && hard_blocked(stab_type, ctx.foe_type);
        const double legacy = bench_score(bench[i], ctx);
        if (!hard && legacy > best_resist_score) {
            best_resist_score = legacy;
            best_resist = i;
        }
    }
    if (best >= 0) {
        out.best_index = best;
        out.best_party_index = bench[best].index;
        out.swap_score = best_score;
        out.active_score = best_active_score > 0.0 ? best_active_score : active_score(ctx);
        out.net_delta = best_delta;
    } else {
        out.active_score = side_active_score(active_in);
    }
    if (best < 0) {
        out.why = "no_bench";
        out.block_detail = "no_surviving_bench";
        return out;
    }
    double nuke_power = 0.0;
    const int nuke_type = incoming_nuke_type(ctx, nuke_power);
    const bool active_resists_nuke = nuke_type > 0 && bench_resists_type(active_mon, nuke_type);
    auto classify = [&](int bench_idx) -> SwapKind {
        if (fainted || ctx.force_swap) return SwapKind::Forced;
        if (nuke_type > 0 && bench_resists_type(bench[bench_idx], nuke_type) &&
            !active_resists_nuke) {
            return SwapKind::Catch;
        }
        if (low_hp || ctx.guaranteed_faint) return SwapKind::Sacrificial;
        return SwapKind::SafeAlignment;
    };
    // Unknown own typing still reports the bench score for diagnostics; only a fainted or
    // low-HP active can safely switch without knowing whether it is at a disadvantage.
    if (!active_known) {
        if (fainted || low_hp || ctx.force_swap) {
            out.swap_index = best;
            out.party_index = bench[best].index;
            out.swap_kind = classify(best);
            out.why = fainted ? "fainted" : (ctx.force_swap ? "force swap" : "low hp");
            out.voluntary_swap = !fainted && !ctx.force_swap;
            return out;
        }
        out.why = "active type unknown";
        return out;
    }
    if (fainted || ctx.force_swap) {
        out.swap_index = best;
        out.party_index = bench[best].index;
        out.swap_kind = SwapKind::Forced;
        out.why = fainted ? "fainted" : "force swap";
        out.voluntary_swap = false;
        return out;
    }
    // Quarantine aggressive speculative catch-swaps when the vNext GUI / CombatStateV2 is
    // unavailable unless a confirmed OBSERVED move is active (forced-KO already returned).
    if (catch_swap_quarantined(ctx)) {
        out.why = "vnext-gui-missing";
        return out;
    }
    // Explicit voluntary-swap block reasons (in gate order).
    if (ctx.ui_input_blocked) {
        out.why = "ui_input_blocked";
        return out;
    }
    if (ctx.cinematic_watermark) {
        out.why = "cinematic_watermark";
        return out;
    }
    // Turn gate: BattleActorState.SwapAvailableTurn (+0x78) must be reached.
    // A non-positive swap_available_turn means "unknown/available" for older callers.
    if (ctx.swap_available_turn > 0 && ctx.current_turn < ctx.swap_available_turn) {
        out.why = "swap_turn_locked";
        return out;
    }
    // Every voluntary switch obeys switchTimerMs <= 0 and the 45s cooldown. Only a
    // 0-turn post-charge deadline or a forced-KO window bypasses the cooldown gate.
    if (wait > 0 && !post_charge) {
        out.why = "cooldown_active";
        // blockDetail always names the blocker that produced cooldown_ms.
        if (game_timer_exposed && ctx.game_switch_timer_ms >= anim_lock)
            out.block_detail = "game_switch_timer";
        else if (game_timer_exposed && anim_lock > 0)
            out.block_detail = "switch_timer_lock";
        else
            out.block_detail = "swap_cooldown";
        return out;
    }
    if (!has_voluntary_swap_available(ctx)) {
        out.why = "voluntary_swap_unavailable";
        return out;
    }
    // Preserve energy carryover: keep a charged attack within 1-2 fast moves unless the active
    // Pokemon is guaranteed to faint before it can fire.
    if (!ctx.guaranteed_faint && energy_carry(ctx, policy)) {
        out.why = "energy carryover";
        return out;
    }
    if (low_hp) {
        out.swap_index = best;
        out.party_index = bench[best].index;
        out.swap_kind = classify(best);
        out.why = out.swap_kind == SwapKind::Catch ? "catch swap" : "low hp";
        out.voluntary_swap = true;
        return out;
    }
    double margin = policy.swap_margin;
    const bool healthy = ctx.active_max_hp > 0 &&
                         ctx.active_hp * 100 >= ctx.active_max_hp * policy.healthy_hp_pct;
    if (healthy) margin *= 1.15;
    if (out.active_score > 0.0 &&
        (best_score < out.active_score * margin || best_delta < policy.min_delta)) {
        // Safe-swap fallback when all leads are unfavorable: a weak active (below the healthy
        // threshold) can still be swapped for the best bench that is not hard-blocked.
        if (!healthy && best_resist >= 0 && best_resist != best && best_resist_score > out.active_score) {
            out.swap_index = best_resist;
            out.party_index = bench[best_resist].index;
            out.swap_score = best_resist_score;
            out.net_delta = out.swap_score - out.active_score;
            out.swap_kind = classify(best_resist);
            out.why = "safe swap fallback";
            out.voluntary_swap = true;
            return out;
        }
        out.why = "delta_below_threshold";
        out.block_detail = "matcher_stay";
        return out;
    }
    out.swap_index = best;
    out.party_index = bench[best].index;
    out.swap_kind = classify(best);
    out.voluntary_swap = true;
    if (out.swap_kind == SwapKind::Catch) out.why = "catch swap";
    else if (out.swap_kind == SwapKind::Sacrificial) out.why = "sacrificial swap";
    else out.why = post_charge ? "post-charge swap" : "better matchup";
    return out;
}

}  // namespace pgr_gbl_switch
