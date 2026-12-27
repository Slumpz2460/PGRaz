#pragma once
#include <stdint.h>

struct PgrSharedMetadataOutput;

// Auto PvP / Batch GBL decision engine. This is strictly a read-only observer of the
// game's VNext BattleState and combat_host telemetry: it never writes game state,
// never spoofs a battle outcome and never invokes an RPC. It only selects the input
// action (tap, charged attack, shield or forfeit) that the Java overlay bridge sends.
namespace pgr_gbl {

enum class Mode : int {
    OFF = 0,
    AUTO_WIN = 1,
    AUTO_LOSS = 2,
    SCHEDULED = 3,
};

enum class Action : int {
    NONE = 0,
    TAP_FAST = 1,
    CHARGE_1 = 2,
    CHARGE_2 = 3,
    SHIELD_YES = 4,
    SHIELD_NO = 5,
    QUIT_MATCH = 6,
    CLAIM_REWARD = 7,
    SWAP = 8,
};

using ActionCallback = void (*)(Action action, uint64_t session_token, void *user_data);

// Registers the Java/JNI dispatch callback. The pointer and user_data are copied;
// no lock is held while the callback runs.
void set_action_callback(ActionCallback cb, void *user_data);
void set_mode(Mode mode, uint64_t session_token) noexcept;
Mode mode();
uint64_t session_token();
bool token_current(uint64_t session_token);
bool match_active();
bool busy();

// Batch GBL updates the planned role before each scheduled match. AUTO_WIN and
// AUTO_LOSS ignore this value and use their own mode.
void set_scheduled_win(bool win);
void set_shield_policy(bool enabled);

// Per-league / per-cup navigation and team selection preferences (persisted by the modal).
// league_tab: anything other than great/ultra/master/cup means AUTO rotation.
void set_league_config(const char *league_tab, int team_slot, const char *team_name,
                       bool auto_team) noexcept;

// Invokes the registered callback only when `session_token` is the current live
// token and the engine is not OFF. Returns false and drops stale callbacks.
bool deliver_action(Action action, uint64_t session_token) noexcept;

// Unity owner-thread tick. Reads combat_host plus VNext BattleState telemetry and
// emits debounced actions. The watchdog aborts a match after 180 seconds.
void tick(uint64_t tid, const PgrSharedMetadataOutput *metadata) noexcept;

// Read-only accessors used by tests and the status JSON.
struct Telemetry {
    bool valid = false;
    bool combat_active = false;
    int hp = 0, max_hp = 0, energy = 0, shields = -1;
    int foe_hp = 0, foe_max_hp = 0, foe_energy = 0, foe_shields = -1;
    int incoming_charged_id = 0;
    int charge_choice = -2;
    int shield_choice = -1;
    int foe_type[2] = {0, 0};
    int active_type[2] = {0, 0};
    double active_attack = 170.0, active_defense = 170.0;
    int active_fast_type = 0, active_fast_power = 0, active_fast_energy = 0, active_fast_ms = 0;
    int active_charge_type[2] = {0, 0}, active_charge_power[2] = {0, 0};
    int active_charge_energy[2] = {0, 0}, active_charge_ms[2] = {0, 0};
    int foe_fast_type = 0, foe_fast_power = 0, foe_fast_energy = 0, foe_fast_ms = 0;
    int foe_charge_type[2] = {0, 0}, foe_charge_power[2] = {0, 0};
    int foe_charge_energy[2] = {0, 0}, foe_charge_ms[2] = {0, 0};
    int switch_timer_ms = 0;
    int guaranteed_faint = 0;
    int bench_count = 0;
    int bench_index[5] = {-1, -1, -1, -1, -1};
    uint64_t bench_id[5] = {};
    int bench_hp[5] = {};
    int bench_max_hp[5] = {};
    int bench_type[5][2] = {};
    double bench_attack[5] = {};
    double bench_defense[5] = {};
    int bench_fast_type[5] = {};
    int bench_fast_power[5] = {};
    int bench_fast_energy[5] = {};
    int bench_fast_ms[5] = {};
    int bench_charge_type[5] = {};
    int bench_charge_power[5] = {};
    int bench_charge_energy[5] = {};
    int bench_charge_ms[5] = {};
    // Offline matchup-card / hint fields (read-only, never used to change combat actions).
    int active_dex = 0, foe_dex = 0;
    int foe_fast_count = 0;
    int overfarm_headroom = 0;
    int catch_state = 0;  // 0 none, 1 building, 2 catch_swap_next_fast, 3 charge_ready
    int catch_fast_to_charge = -1;
    // 0.441.2 actor/turn/shield/boost telemetry (filled from the Dobby CombatSnapshot
    // when available; defaults keep older call sites and host tests unchanged).
    int current_turn = 0;
    int swap_available_turn = 0;   // BattleActorState.SwapAvailableTurn (+0x78)
    int remaining_shields = -1;    // BattleActorState.get_RemainingCombatShields (0x964F350)
    int current_shields = -1;      // BattlePokemonState.CurrentShields (+0x6C)
    int attack_boosts = 0;         // BattleActorState.AttackBoostsToBroadcast (+0x50)
    int boost_watermark = 0;       // AttackBoostBroadcastSerialWatermark (+0x64)
    int party_id = 0;              // BattleActorState.PartyId (+0x70)
    int foe_attack = 0;
    int ui_input_blocked = 0;
    int cinematic_watermark = 0;
    int active_fast_turns = 0;     // CombatMoveSettingsProto.DurationTurns (+0x28)
    int overfarm_cap = 0;          // configurable overfarm energy cap; 0 = default
    int move2_purified_exclusive = 0;
    // Move ids and buff/debuff masks for the matchup card prediction block.
    int active_fast_id = 0, foe_fast_id = 0;
    int active_charge_id[2] = {0, 0}, foe_charge_id[2] = {0, 0};
    int active_charge_buff[2] = {0, 0}, foe_charge_buff[2] = {0, 0};
};

Telemetry last_telemetry();
bool take_match_end(int *result);
void reset_for_test();

// Detected active leagues and rules from the live league panel, for GBL status/HUD JSON.
const char *league_summary();
const char *league_json();
// Read-only compact matchup snapshot for the overlay card (offline names/types, never an action).
const char *matchup_json();

}  // namespace pgr_gbl

extern "C" bool pgr_autopvp_busy();
