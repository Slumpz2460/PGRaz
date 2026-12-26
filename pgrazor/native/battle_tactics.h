#pragma once
// Smart battling's in-battle choices, one engine for every battle: which charged attack to use (or to
// wait), whether to use a Protect Shield, and whether a dodge is worth it. Each battle type has a
// profile (tactics_for) saying which of these apply there. Pure functions over what the battle shows;
// smart_battle.cpp reads the battle and the loops (battles.cpp, rocket_combat.cpp, dailies.cpp) act.
// Every answer can be "unknown", and then the loop keeps its old behaviour.
#include "battle_counter.h"
#include <initializer_list>

namespace pgr_tactics {
using pgr_counter::Move;

// One side of the battle: the Pokemon fighting now.
struct Side {
    int type[2] = {0, 0};
    double attack = 0, defense = 0;
    int hp = 0, max_hp = 0, energy = -1, shields = -1;  // -1: not known
    Move fast;
    bool known = false;  // types and stats are known
};

struct Option {
    Move move;
    bool ready = false;  // charged and its button takes a press now
};

enum Kind { kPve = 0, kPvp = 1 };  // kPvp: Rocket and Team Leader battles, where the opponent shields

// The battle types. Values are shared with smart_battle.h (PGR_TACTICS_*).
enum Battle { kTraining = 0, kRocket = 1, kGym = 2, kRaid = 3, kMax = 4 };
// What applies in each battle type.
struct Tactics {
    bool pvp;         // trainer battle rules: the opponent shields, so bait; energy carries to the next Pokemon
    bool shields;     // the game asks "Use a Protect Shield?"
    bool dodges;      // the attacker can swipe to dodge
    bool max_energy;  // Max Energy to collect (Max Battles)
};
constexpr Tactics tactics_for(Battle b) {
    return (b == kTraining || b == kRocket) ? Tactics{true, true, false, false}
         : b == kMax                        ? Tactics{false, false, true, true}
                                            : Tactics{false, false, true, false};  // gyms, raids
}
constexpr bool valid_battle(int b) { return b >= kTraining && b <= kMax; }

struct Choice {
    int index = -2;  // the option to use; -1 keep fast attacking for now; -2 unknown
    const char *why = "";
};

inline double damage(const Move &m, const Side &attacker, const Side &defender) {
    if (!m.known || !attacker.known || !defender.known || defender.defense <= 0) return 0;
    return pgr_counter::hit(m, attacker.type, attacker.attack, defender.defense, defender.type);
}

// Waiting for a better charged attack is worth it only when it is this much better per energy.
constexpr double kSaveRatio = 1.15;
// The attacker is in danger (use energy now) when this many of the foe's fast attacks would faint it.
constexpr int kDangerHits = 2;
// The foe is left to fast attacks when this many of them finish it.
constexpr int kFinishHits = 2;

inline bool in_danger(const Side &me, const Side &foe) {
    const double hit = damage(foe.fast, foe, me);
    if (hit > 0) return me.hp <= kDangerHits * hit;
    return me.max_hp > 0 && me.hp * 5 <= me.max_hp;  // unknown fast attack: under a fifth of HP
}

// True when this move hits the foe's types for more than neutral damage.
inline bool super_effective(const Move &m, const Side &me, const Side &foe) {
    if (!m.known || !me.known || !foe.known || foe.defense <= 0) return false;
    return pgr_counter::effectiveness(m.type, foe.type) > 1.0;
}

// Energy above the cheapest known charged-move cost: headroom kept for a back-to-back
// charged attack (overfarm). 0 when no cost is known.
inline int overfarm_headroom_energy(int energy, const int *costs, int count) {
    if (energy < 0 || !costs) return 0;
    int cheapest = 0;
    for (int i = 0; i < count && i < 8; ++i) {
        const int c = costs[i];
        if (c > 0 && (!cheapest || c < cheapest)) cheapest = c;
    }
    if (!cheapest || energy <= cheapest) return 0;
    return energy - cheapest;
}
// Configurable overfarm cap: clamp headroom above the cheapest charged-move cost to
// cap_energy, aligned down to a whole fast-move EnergyDelta (+0x2C). cap_energy <= 0
// disables the clamp and keeps the uncapped headroom.
inline int overfarm_headroom_capped(int energy, const int *costs, int count, int cap_energy,
                                    int fast_energy) {
    const int headroom = overfarm_headroom_energy(energy, costs, count);
    if (cap_energy <= 0) return headroom;
    int cap = cap_energy;
    if (fast_energy > 0) cap = (cap / fast_energy) * fast_energy;
    if (cap <= 0) cap = cap_energy;
    return headroom > cap ? cap : headroom;
}
// Fast-move turn timing: DurationTurns (+0x28) wins when known; otherwise the
// duration_ms value is bucketed to 1..5 turns (500 ms per turn).
inline int fast_move_turns_aligned(int duration_turns, int duration_ms) {
    if (duration_turns >= 1) return duration_turns > 5 ? 5 : duration_turns;
    if (duration_ms <= 0) return 1;
    const int turns = (duration_ms + 250) / 500;
    return turns < 1 ? 1 : (turns > 5 ? 5 : turns);
}
// Projected energy after N fast-move turns using EnergyDelta (+0x2C).
inline int projected_energy_after_turns(int energy, int fast_energy, int turns) {
    if (energy < 0) energy = 0;
    if (fast_energy < 0) fast_energy = 0;
    if (turns < 1) turns = 1;
    return energy + fast_energy * turns;
}
inline int overfarm_headroom(const Side &me, const Option *options, int count) {
    int costs[8] = {};
    int n = 0;
    if (options) {
        for (int i = 0; i < count && i < 8; ++i)
            if (options[i].move.known && options[i].move.energy > 0)
                costs[n++] = int(options[i].move.energy + 0.5);
    }
    return overfarm_headroom_energy(me.energy, costs, n);
}

// Which charged attack to use now.
inline Choice choose_charge(Kind kind, const Option *options, int count, const Side &me, const Side &foe) {
    Choice out;
    if (!options || count <= 0 || !me.known || !foe.known) return out;
    double dmg[8] = {}, dpe[8] = {};
    int known = 0, ready = 0;
    for (int i = 0; i < count && i < 8; ++i) {
        if (!options[i].move.known) continue;
        dmg[i] = damage(options[i].move, me, foe);
        dpe[i] = dmg[i] / (options[i].move.energy > 0 ? options[i].move.energy : 1.0);
        ++known;
        if (options[i].ready) ++ready;
    }
    if (!known) return out;
    // A ready option with no known move: the old behaviour (first ready) is the only safe answer.
    for (int i = 0; i < count && i < 8; ++i)
        if (options[i].ready && !options[i].move.known) return out;
    if (!ready) { out.index = -1; out.why = "nothing ready"; return out; }
    const int n = count < 8 ? count : 8;
    const bool danger = in_danger(me, foe);

    if (kind == kPvp) {
        // Fast attacks will finish it: keep the energy for the next Pokemon. One fast attack is enough
        // even when this Pokemon may faint soon; two only when it is not in danger.
        const double fast = damage(me.fast, me, foe);
        if (fast > 0 && foe.hp > 0 && (foe.hp <= fast || (!danger && foe.hp <= kFinishHits * fast))) {
            out.index = -1; out.why = "fast attacks finish it"; return out;
        }
        // The opponent still has shields: bait with the cheapest, unless energy is overfarmed
        // enough for a back-to-back charge: then apply pressure with the hardest ready move
        // that still leaves enough energy for the cheapest follow-up.
        if (foe.shields > 0) {
            int cheapest_ready = -1;
            int cheapest_cost = 0;
            for (int i = 0; i < n; ++i) {
                if (!options[i].ready || !options[i].move.known) continue;
                const int cost = int(options[i].move.energy + 0.5);
                if (cheapest_ready < 0 || cost < cheapest_cost ||
                    (cost == cheapest_cost && dmg[i] > dmg[cheapest_ready])) {
                    cheapest_ready = i;
                    cheapest_cost = cost;
                }
            }
            int any_cheapest = 0;
            for (int i = 0; i < n; ++i) {
                if (!options[i].move.known || options[i].move.energy <= 0) continue;
                const int c = int(options[i].move.energy + 0.5);
                if (!any_cheapest || c < any_cheapest) any_cheapest = c;
            }
            if (cheapest_ready >= 0 && any_cheapest > 0 && me.energy >= any_cheapest &&
                me.energy - (cheapest_cost > 0 ? cheapest_cost : any_cheapest) >= any_cheapest) {
                // Overfarm window: keep a follow-up charged move ready.
                int pressure = -1;
                for (int i = 0; i < n; ++i) {
                    if (!options[i].ready || !options[i].move.known) continue;
                    const int cost = int(options[i].move.energy + 0.5);
                    if (cost <= 0 || me.energy - cost < any_cheapest) continue;
                    if (pressure < 0 || dmg[i] > dmg[pressure] ||
                        (dmg[i] == dmg[pressure] && cost < int(options[pressure].move.energy + 0.5)))
                        pressure = i;
                }
                if (pressure >= 0 && pressure != cheapest_ready && dmg[pressure] > dmg[cheapest_ready]) {
                    out.index = pressure; out.why = "overfarm pressure"; return out;
                }
            }
            out.index = cheapest_ready; out.why = "bait a shield"; return out;
        }
    }
    // One that knocks the foe out: the cheapest of them.
    if (foe.hp > 0) {
        int best = -1;
        for (int i = 0; i < n; ++i)
            if (options[i].ready && dmg[i] >= foe.hp && (best < 0 || options[i].move.energy < options[best].move.energy)) best = i;
        if (best >= 0) { out.index = best; out.why = "knocks it out"; return out; }
    }
    int best_ready = -1, best_all = -1;
    for (int i = 0; i < n; ++i) {
        if (!options[i].move.known) continue;
        if (best_all < 0 || dpe[i] > dpe[best_all]) best_all = i;
        if (options[i].ready && (best_ready < 0 || dpe[i] > dpe[best_ready])) best_ready = i;
    }
    // Save up for a clearly better one, unless the energy is full, this Pokemon may faint
    // first, or it is overfarmed during a type-advantage window (fire now and still have a
    // back-to-back charge ready).
    const bool full = me.energy >= 100;
    const bool overfarm_window = kind == kPvp && best_ready >= 0 &&
                                 overfarm_headroom(me, options, n) >= int(options[best_ready].move.energy + 0.5) &&
                                 super_effective(options[best_ready].move, me, foe);
    if (best_all != best_ready && dpe[best_all] >= kSaveRatio * dpe[best_ready] && !danger && !full &&
        !overfarm_window) {
        out.index = -1; out.why = "saving for the stronger one"; return out;
    }
    // About to faint: the energy is lost with it, so the hardest-hitting ready one.
    if (danger) {
        int hardest = -1;
        for (int i = 0; i < n; ++i)
            if (options[i].ready && options[i].move.known && (hardest < 0 || dmg[i] > dmg[hardest])) hardest = i;
        out.index = hardest; out.why = "about to faint"; return out;
    }
    out.index = best_ready; out.why = full ? "energy full" : "most damage per energy";
    return out;
}

// The Protect Shield prompt (Rocket, Team Leader): 1 use one, 0 keep it, -1 unknown.
struct ShieldChoice { int use = -1; const char *why = ""; };
// A low-energy charged move that cannot faint or halve the active is an early bait threat:
// its energy cost is at most this threshold.
constexpr double kBaitEnergyMax = 40.0;
// With one shield left, a sweeper (energy at or above this) is protected from big hits.
constexpr int kSweeperEnergy = 50;
inline ShieldChoice choose_shield(const Side &me, const Side &foe, const Move &incoming, int shields_left) {
    ShieldChoice out;
    if (!incoming.known || !me.known || !foe.known || me.hp <= 0 || shields_left <= 0) return out;
    const double hit = damage(incoming, foe, me), fast = damage(foe.fast, foe, me);
    if (hit <= 0) return out;
    if (fast > 0 && me.hp <= kDangerHits * fast) { out.use = 0; out.why = "fainting anyway"; return out; }
    if (hit >= me.hp) { out.use = 1; out.why = "would faint"; return out; }
    // Discount early low-energy bait: do not spend a shield on a cheap move that cannot
    // take half the active's HP unless the active is already in fast-attack danger.
    if (incoming.energy > 0 && incoming.energy <= kBaitEnergyMax && hit * 2 < me.hp) {
        out.use = 0; out.why = "bait move"; return out;
    }
    // Protect a closer/sweeper (charged energy charged and ready to return pressure) when
    // shields are scarce; the last shield is still kept for a fainting hit otherwise.
    const bool sweeper = me.energy >= kSweeperEnergy;
    if ((shields_left >= 2 || sweeper) && hit * 2 >= me.hp) {
        out.use = 1; out.why = shields_left >= 2 ? "big hit" : "protect sweeper"; return out;
    }
    out.use = 0; out.why = "can take it";
    return out;
}

// Opponent fast-move counting against offline move energy costs. Read-only telemetry:
// the caller feeds the foe's energy each tick and never uses this to change combat actions.
struct MoveTracker {
    int last_energy = -1;
    int fast_count = 0;
    void observe(int energy, int fast_gain) {
        if (energy < 0) return;
        if (last_energy >= 0) {
            const int delta = energy - last_energy;
            if (delta > 0 && fast_gain > 0) {
                fast_count += std::max(1, delta / fast_gain);
                if (fast_count > 200) fast_count = 200;
            } else if (delta < 0) {
                fast_count = 0;  // the foe spent energy on a charged move
            }
        }
        last_energy = energy;
    }
    void reset() { last_energy = -1; fast_count = 0; }
};

struct CatchHint {
    int fast_count = 0;
    int next_cost = 0;
    int fast_moves_to_charge = -1;  // -1 unknown
    bool catch_swap = false;        // the foe's next fast move reaches a charged move
    const char *why = "none";
};

inline CatchHint catch_hint(const MoveTracker &tracker, int foe_energy, int fast_gain,
                            int charge_cost0, int charge_cost1) {
    CatchHint out;
    out.fast_count = tracker.fast_count;
    int next_cost = 0;
    for (int cost : {charge_cost0, charge_cost1}) {
        if (cost > 0 && (!next_cost || cost < next_cost)) next_cost = cost;
    }
    out.next_cost = next_cost;
    if (!next_cost) { out.why = "cost_unknown"; return out; }
    if (foe_energy < 0 || fast_gain <= 0) { out.why = "energy_unknown"; return out; }
    if (foe_energy >= next_cost) {
        out.fast_moves_to_charge = 0;
        out.why = "charge_ready";
        return out;
    }
    out.fast_moves_to_charge = (next_cost - foe_energy + fast_gain - 1) / fast_gain;
    out.catch_swap = out.fast_moves_to_charge == 1;
    out.why = out.catch_swap ? "catch_swap_next_fast" : "building";
    return out;
}

// A dodge cue (gyms, raids, Max Battles): 1 dodge, 0 keep attacking, -1 unknown. Dodging costs attack time, so only
// charged attacks that hurt are dodged.
struct DodgeChoice { int dodge = -1; const char *why = ""; };
constexpr double kDodgeShare = 0.15;  // of the attacker's current HP
inline DodgeChoice choose_dodge(const Side &me, const Side &foe, const Move &incoming, bool charged) {
    DodgeChoice out;
    if (!incoming.known) return out;
    if (!charged) { out.dodge = 0; out.why = "fast attack"; return out; }
    const double hit = damage(incoming, foe, me);
    if (hit <= 0 || me.hp <= 0) return out;
    if (hit >= me.hp) { out.dodge = 1; out.why = "would faint"; return out; }
    if (hit < kDodgeShare * me.hp) { out.dodge = 0; out.why = "small hit"; return out; }
    out.dodge = 1; out.why = "charged attack";
    return out;
}

// The same choices by battle type: a tactic that does not apply there answers "unknown".
inline Choice choose_charge(Battle b, const Option *options, int count, const Side &me, const Side &foe) {
    return choose_charge(tactics_for(b).pvp ? kPvp : kPve, options, count, me, foe);
}
inline ShieldChoice choose_shield(Battle b, const Side &me, const Side &foe, const Move &incoming, int shields_left) {
    if (!tactics_for(b).shields) return ShieldChoice{};
    return choose_shield(me, foe, incoming, shields_left);
}
inline DodgeChoice choose_dodge(Battle b, const Side &me, const Side &foe, const Move &incoming, bool charged) {
    if (!tactics_for(b).dodges) return DodgeChoice{};
    return choose_dodge(me, foe, incoming, charged);
}

}  // namespace pgr_tactics
