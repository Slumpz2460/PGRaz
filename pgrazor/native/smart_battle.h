#pragma once
#include <stdint.h>
struct PgrSharedMetadataOutput;
// Smart battling: picks counters for the Pokemon you are fighting. Before a gym, raid or typed Rocket
// grunt battle the game's recommended party is replaced with the best counters from storage. During
// gym and Team GO Rocket battles the team member best suited to the current opponent is swapped in,
// when a new opponent appears or yours faints. One setting, off by default, on transport string slot
// 21 ("F2|mode|lineups"). Unity owner thread only.
void pgr_smart_battle_tick(uint64_t tid,const PgrSharedMetadataOutput *metadata);
void pgr_smart_battle_stop(uint64_t tid);
bool pgr_smart_battle_enabled();
// Rocket "choose your next Pokemon" prompt: of these SwapButtonVNext buttons (all usable), the index
// of the best counter to the current opponent, or -1 when that cannot be worked out.
int pgr_smart_battle_pick_prompt(void *const *buttons,int count);
// In battle (battle_tactics.h), with Smart battling on: one engine for every battle, told which battle
// it is so only the tactics that apply there are used (shields in trainer battles, dodges in gyms, raids
// and Max Battles). Same values as pgr_tactics::Battle.
enum { PGR_TACTICS_TRAINING = 0, PGR_TACTICS_ROCKET = 1, PGR_TACTICS_GYM = 2, PGR_TACTICS_RAID = 3, PGR_TACTICS_MAX = 4 };
// displays: this battle's charged-attack buttons, the VNext ones (ChargeAttackDisplayVNext) or the
// older gym ones (Battle.ChargeAttackDisplay); ready[i]: that button can be pressed now. Returns the
// index to press, -1 to keep fast attacking for now, or -2 when it cannot be worked out (press the first
// ready one, as before).
int pgr_smart_battle_pick_charge(void *const *displays,const bool *ready,int count,int battle);
// Auto PvP / Batch GBL variants: same battle_tactics kPvp choice and move pacing, but they
// do not require the standalone Smart battling toggle to be ON. Return values are identical.
int pgr_smart_battle_pick_charge_gbl(void *const *displays,const bool *ready,int count);
int pgr_smart_battle_shield_gbl(void *const *displays,int count,int shields_left);
// "Use a Protect Shield?": 1 use one, 0 keep it, -1 cannot be worked out (use one, as before).
int pgr_smart_battle_shield(void *const *displays,int count,int shields_left,int battle);
// A dodge cue: 1 dodge, 0 keep attacking, -1 cannot be worked out (dodge, as before).
int pgr_smart_battle_dodge(void *const *displays,int count,int battle);

// Read-only VNext BattleState telemetry for Auto PvP / Batch GBL. It never changes the
// battle, options or party; it only snapshots the live state and the kPvp tactic choices.
enum { PGR_GBL_BENCH_MAX = 5 };
struct PgrGblTelemetry {
    uint32_t version;
    uint32_t size;
    int valid;
    int combat_active;
    int hp, max_hp, energy, shields;
    int foe_hp, foe_max_hp, foe_energy, foe_shields;
    int incoming_charged_id;
    int charge_choice;   // -2 unknown, -1 tap fast, 0 charge 1, 1 charge 2
    int shield_choice;   // -1 unknown, 0 keep shield, 1 use shield
    // Smart switching inputs: live typings, active fast/charged moves and surviving bench.
    int foe_type[2];
    int active_type[2];
    double active_attack, active_defense;
    int active_fast_type, active_fast_power, active_fast_energy, active_fast_ms;
    int active_charge_type[2], active_charge_power[2], active_charge_energy[2], active_charge_ms[2];
    int foe_fast_type, foe_fast_power, foe_fast_energy, foe_fast_ms;
    int foe_charge_type[2], foe_charge_power[2], foe_charge_energy[2], foe_charge_ms[2];
    int switch_timer_ms;
    int guaranteed_faint;
    int bench_count;
    int bench_index[PGR_GBL_BENCH_MAX];
    uint64_t bench_id[PGR_GBL_BENCH_MAX];
    int bench_hp[PGR_GBL_BENCH_MAX], bench_max_hp[PGR_GBL_BENCH_MAX];
    int bench_type[PGR_GBL_BENCH_MAX][2];
    double bench_attack[PGR_GBL_BENCH_MAX], bench_defense[PGR_GBL_BENCH_MAX];
    int bench_fast_type[PGR_GBL_BENCH_MAX], bench_fast_power[PGR_GBL_BENCH_MAX];
    int bench_fast_energy[PGR_GBL_BENCH_MAX], bench_fast_ms[PGR_GBL_BENCH_MAX];
    int bench_charge_type[PGR_GBL_BENCH_MAX], bench_charge_power[PGR_GBL_BENCH_MAX];
    int bench_charge_energy[PGR_GBL_BENCH_MAX], bench_charge_ms[PGR_GBL_BENCH_MAX];
    // Species dex ids for the offline matchup card / hints (0 = unknown).
    int active_dex, foe_dex;
    // Move ids for the matchup card (name lookup, buff tags, prediction).
    int active_fast_id, active_charge_id[2];
    int foe_fast_id, foe_charge_id[2];
};

// Installs the read-only VNext observers if needed (without enabling Smart battling) and
// prepares field/tables so telemetry can be read while Auto PvP is active. Unity thread only.
void pgr_smart_battle_prepare(uint64_t tid, const PgrSharedMetadataOutput *metadata);
int pgr_smart_battle_telemetry(PgrGblTelemetry *out);
