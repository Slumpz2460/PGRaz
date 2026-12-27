#pragma once
// Smart Battle Gen: hot-path CombatSnapshot publisher and lock-free reader.
//
// Design rules enforced by tests:
//   * CombatSnapshot is a POD: std::is_trivially_copyable_v and std::is_standard_layout_v.
//   * Zero allocation and noexcept in every hook / publish / read path.
//   * Single-writer seqlock: only the Unity owner thread publishes; readers use
//     try_read_snapshot() and never block or allocate.
//   * pvp_rank and HoloPokemonMoveExt lookups live only in pvp_predictor_cold.*; the
//     hooks in smart_battle.cpp contain no reflection, STL containers or game lookups.
#include "offsets_pvp_predictor.hpp"

#include <atomic>
#include <cstdint>
#include <type_traits>

struct PgrSharedMetadataOutput;

namespace pgr_sbg {

enum ActorSide : uint8_t {
    SIDE_UNKNOWN = 0,
    SIDE_PLAYER = 1,
    SIDE_OPPONENT = 2,
};

constexpr int kActorSideCount = 3;
constexpr uint64_t kSnapshotMaxAgeMs = 1500;
constexpr int kMaxBenchSlots = 5;

// Buff/debuff tags decoded from move stat-change fields. The overlay renders these as
// ATK-/ATK+/DEF-/DEF+/STAT tokens when modifiers are present.
enum MoveBuffBits : int32_t {
    kMoveBuffAtkDown = 1,
    kMoveBuffAtkUp = 2,
    kMoveBuffDefDown = 4,
    kMoveBuffDefUp = 8,
    kMoveBuffStat = 16,
};

inline int32_t move_buff_mask_from_deltas(int32_t self_atk, int32_t self_def,
                                          int32_t target_atk, int32_t target_def) noexcept {
    int32_t mask = 0;
    if (self_atk > 0 || target_atk > 0) mask |= kMoveBuffAtkUp;
    if (self_atk < 0 || target_atk < 0) mask |= kMoveBuffAtkDown;
    if (self_def > 0 || target_def > 0) mask |= kMoveBuffDefUp;
    if (self_def < 0 || target_def < 0) mask |= kMoveBuffDefDown;
    return mask;
}

struct MoveView {
    int32_t id;
    int32_t type;
    int32_t power;
    int32_t energy_delta;  // positive gain for fast moves, positive cost for charged moves
    int32_t duration_ms;
    int32_t duration_turns;  // CombatMoveSettingsProto.DurationTurns (+0x28), 0 when unknown
    uint8_t charged;
    uint8_t known;
    uint8_t reserved[2];
    int32_t buff_mask;       // MoveBuffBits tags; 0 when the move has no stat change
    uint8_t buff_known;
    uint8_t reserved2[3];
};

// One actor side of the battle. Player and opponent data live in separate entries;
// no helper ever reads one side to decide something for the other side.
struct CombatSide {
    uint64_t actor_id;
    uint64_t active_pokemon_id;
    uint64_t predicted_active_pokemon_id;
    uint64_t queued_actions_watermark;
    int32_t current_turn;
    int32_t swap_available_turn;  // BattleActorState +0x78
    int32_t remaining_shields;    // BattleActorState get_RemainingCombatShields
    int32_t max_shields;          // BattleActorState get_MaxNumShields
    int32_t current_health;       // BattlePokemonState.CurrentHealth
    int32_t max_health;           // BattlePokemonState.MaxHealth
    int32_t current_energy;       // BattlePokemonState.CurrentEnergy
    int32_t max_energy;           // BattlePokemonState.MaxEnergy
    int32_t current_shields;      // BattlePokemonState.CurrentShields
    int32_t max_shields_pokemon;  // BattlePokemonState.MaxShields
    int32_t current_mega_shields;
    int32_t max_mega_shields;
    int32_t current_bread_guard;
    int32_t max_bread_guard;
    int32_t last_health_before_swap;
    int32_t projected_health;
    int32_t last_received_heal_turn;
    int32_t fainted_turn;
    int16_t attack_boost;
    int16_t defense_boost;
    int32_t attack_stage;
    int32_t defense_stage;
    int32_t queued_count;
    uint8_t side;                   // ActorSide tag
    uint8_t present;
    uint8_t active_fainted;
    uint8_t can_issue_fast_action;
    uint8_t queued_action_pending;
    uint8_t updates_paused;
    uint8_t use_projected_health;
    uint8_t reserved[1];
    // Cold-path inputs copied as plain scalars. Hooks copy these from cached raw reads;
    // they never call pvp_rank or HoloPokemonMoveExt lookups.
    int32_t species_id;
    int32_t form;
    int32_t attack_iv;
    int32_t defense_iv;
    int32_t stamina_iv;
    float cp_multiplier;
    int32_t type[2];
    double attack_stat;
    double defense_stat;
    double stamina_stat;
    // Verified 0.441.2 actor fields (copied as plain scalars on cold paths).
    int32_t attack_boosts_to_broadcast;  // BattleActorState +0x50
    int32_t attack_boost_watermark;      // BattleActorState +0x64
    int32_t party_id;                    // BattleActorState +0x70
    uint8_t move2_purified_exclusive;    // Move.get_Move2IsPurifiedExclusive
    uint8_t reserved2[3];
    MoveView fast;
    MoveView charged[2];
};

// Published battle snapshot. Pure POD, fixed size, ABI-safe on arm64-v8a.
struct CombatSnapshot {
    uint64_t frame_seq;        // monotonic publish counter (single writer)
    uint64_t tick_ms;          // CLOCK_BOOTTIME ms of the last publish
    uint64_t combat_instance;  // CombatVNext instance seen by the lifecycle hooks
    uint32_t game_version_code;
    int32_t current_turn;
    int32_t actor_side;        // ActorSide tag of the local actor
    int32_t reward_status;     // CombatRewardStatus seen post-match
    uint8_t valid;
    uint8_t in_battle;
    uint8_t shield_modal_open;
    uint8_t hooks_armed;
    uint8_t actor_side_resolved;
    uint8_t post_match_window;
    uint8_t input_blocked;               // get_IsInputBlocked observation
    uint8_t fast_attack_disabled;        // DisableFastAttackInputs observation
    uint8_t suppress_fast_attack_charge; // gesture suppress observation
    uint8_t swap_widget_ready;           // RefreshSwapWidget observation
    uint8_t reserved[2];
    int32_t party_id;                    // last observed BattleActorState.PartyId (+0x70)
    CombatSide sides[kActorSideCount];
};

static_assert(std::is_trivially_copyable_v<CombatSnapshot>, "CombatSnapshot must be POD");
static_assert(std::is_standard_layout_v<CombatSnapshot>, "CombatSnapshot must be standard layout");
static_assert(std::is_trivially_copyable_v<CombatSide>, "CombatSide must be trivially copyable");

constexpr CombatSnapshot empty_snapshot() noexcept {
    CombatSnapshot snap{};
    snap.actor_side = SIDE_UNKNOWN;
    snap.reward_status = kRewardUnset;
    snap.game_version_code = kTargetVersionCode;
    snap.sides[SIDE_UNKNOWN].side = SIDE_UNKNOWN;
    snap.sides[SIDE_PLAYER].side = SIDE_PLAYER;
    snap.sides[SIDE_OPPONENT].side = SIDE_OPPONENT;
    return snap;
}

// Lifecycle events from the libil2cpp hooks. Applied to the writer snapshot.
enum LifecycleEvent : uint8_t {
    kLifecycleCombatStart = 0,
    kLifecycleCombatSync = 1,
    kLifecycleCombatEnd = 2,
    kLifecycleVNextSync = 3,
    kLifecycleCombatExit = 4,
    kLifecycleShieldOpen = 5,
    kLifecycleShieldDismiss = 6,
    kLifecycleEnergyMaybeChanged = 7,
    kLifecycleEnterState = 8,
    kLifecycleSubmitCombatChallenge = 9,
    kLifecycleWaitForOpponent = 10,
    kLifecycleCompleteBattle = 11,
    kLifecycleOpenChallenge = 12,
    kLifecycleVerifyEligibility = 13,
    kLifecycleGetFirstBrokenCondition = 14,
};

// Lightweight POD observation trace filled by the Dobby lifecycle/hook hooks. Every
// field is mirrored in lock-free atomics; read_combat_trace() copies them without
// allocating or blocking. Used by the pre-queue gate, the stuck-state watchdog and
// match-end telemetry.
struct CombatTrace {
    uint64_t state_enter_ms;
    uint64_t state_end_ms;
    uint64_t state_exit_ms;
    uint64_t wait_opponent_since_ms;
    uint64_t wait_opponent_last_ms;
    uint64_t submit_last_ms;
    uint64_t complete_last_ms;
    uint64_t cinematic_until_ms;
    uint64_t input_blocked_until_ms;
    uint64_t verify_eligibility_ms;
    uint64_t broken_condition_ms;
    uint32_t wait_opponent_hits;
    uint32_t submit_hits;
    uint32_t complete_hits;
    uint32_t open_challenge_hits;
    uint32_t get_leagues_hits;
    int32_t ui_mode;
    int32_t verify_eligibility;
    int32_t broken_condition;
    int32_t remaining_shields;      // BattleActorState.get_RemainingCombatShields (0x964F350)
    int32_t current_shields;        // BattlePokemonState.CurrentShields (+0x6C)
    int32_t current_turn;           // BattleTurnAction.Turn (+0x70)
    int32_t swap_available_turn;    // BattleActorState.SwapAvailableTurn (+0x78)
    int32_t party_id;
    uint8_t input_blocked;
    uint8_t fast_attack_inputs_disabled;
    uint8_t suppress_fast_attack_on_charge;
    uint8_t swap_widget_ready;
    uint8_t battle_state;  // 0 none, 1 entered, 2 ended, 3 exited
    uint8_t move2_purified_exclusive;
    uint8_t reserved[2];
};
static_assert(std::is_trivially_copyable_v<CombatTrace>, "CombatTrace must be POD");
static_assert(std::is_standard_layout_v<CombatTrace>, "CombatTrace must be standard layout");

// Per-match ledger persisted across the EndCombatBattle (0x96EB83C) / ExitState (0x96EBB60)
// lifecycle resets. finalize copies party_id, turns, cmp_wins and the POD foe predictor's
// pred_hits/pred_misses BEFORE the predictor ledger is cleared, so op=MatchEnd always sees
// the captured match stats once per match.
struct MatchLedger {
    int32_t party_id;
    int32_t turns;
    int32_t cmp_wins;
    int32_t pred_hits;
    int32_t pred_misses;
    uint8_t valid;
    uint8_t ended;
    uint8_t reserved[2];
};
static_assert(std::is_trivially_copyable_v<MatchLedger>, "MatchLedger must be POD");
static_assert(std::is_standard_layout_v<MatchLedger>, "MatchLedger must be standard layout");

constexpr uint64_t kWaitOpponentStuckMs = 30000;
constexpr uint64_t kBattleStateStuckMs = 90000;

// Lock-free copy of the observation atomics. Never allocates or logs.
CombatTrace read_combat_trace() noexcept;
void reset_combat_trace_for_test() noexcept;
// True when WaitForOpponentVNext or an entered CombatVNextBattleState is stuck.
// out_state: 1 = WaitForOpponentVNext stuck, 2 = battle state stuck.
bool combat_state_stuck(uint64_t now_ms, const CombatTrace &trace, int32_t &out_state) noexcept;
bool is_combat_state_stuck(uint64_t now_ms, int32_t &out_state) noexcept;
// Recovery helper: clears the WaitForOpponentVNext start stamp after a watchdog action.
void clear_wait_opponent_trace() noexcept;
// Records the return value of VerifyEligibility / GetFirstBrokenCondition hooks.
void apply_observation_result(LifecycleEvent event, uintptr_t result, uint64_t now_ms) noexcept;

// ----- POD foe move predictor ---------------------------------------------------
// Fixed-size per-match POD. Reset by the EnterState / EndCombatBattle / ExitState
// lifecycle callbacks. Candidates are narrowed from observed energy deltas and cast
// history; cold-path CombatMoveSettingsProto / CombatMoveBuffsProto reads fill the
// ids/costs/power/turns outside any hook. Bait vs nuke weighting shifts with shield and
// HP pressure (high shields/HP -> bait, low HP/shield pressure -> nuke/KO).
constexpr int kFoePredictorCandidates = 4;

enum FoeMoveRole : uint8_t {
    kFoeRoleUnknown = 0,
    kFoeRoleBait = 1,
    kFoeRoleNuke = 2,
};

struct FoeMovePredictor {
    int32_t candidate_move_ids[kFoePredictorCandidates];
    int32_t candidate_costs[kFoePredictorCandidates];
    int32_t candidate_power[kFoePredictorCandidates];
    int32_t candidate_turns[kFoePredictorCandidates];
    int32_t prior_weights[kFoePredictorCandidates];
    int32_t buff_activation_chance[kFoePredictorCandidates];
    int32_t candidate_buff_mask[kFoePredictorCandidates];
    uint32_t seen_mask;
    uint32_t ruled_out_mask;
    int32_t last_observed_energy;
    int32_t observed_casts;
    int32_t pred_hits;
    int32_t pred_misses;
    int32_t last_predicted_slot;
    int32_t last_bait_weight;
    int32_t last_nuke_weight;
    uint8_t candidate_count;
    uint8_t last_role;
    uint8_t move2_purified_exclusive;
    uint8_t valid;
    uint8_t reserved[4];
};
static_assert(std::is_trivially_copyable_v<FoeMovePredictor>, "FoeMovePredictor must be POD");
static_assert(std::is_standard_layout_v<FoeMovePredictor>, "FoeMovePredictor must be standard layout");

void reset_foe_move_predictor(FoeMovePredictor &p) noexcept;
bool set_foe_move_candidate(FoeMovePredictor &p, int slot, int32_t move_id, int32_t energy_cost,
                            int32_t power, int32_t duration_turns,
                            int32_t prior_weight = 0) noexcept;
void observe_foe_energy_pod(FoeMovePredictor &p, int32_t energy, int32_t fast_energy,
                            int32_t foe_shields, int32_t foe_hp, int32_t my_hp) noexcept;
void record_foe_prediction_result(FoeMovePredictor &p, int32_t observed_move_id) noexcept;
int32_t foe_predictor_bait_x100(const FoeMovePredictor &p) noexcept;
void read_match_foe_predictor(FoeMovePredictor &out) noexcept;
void reset_match_foe_predictor() noexcept;
// Resets only the candidate set for a new foe species while keeping this match's
// pred_hits/pred_misses counters.
void reset_match_foe_predictor_candidates() noexcept;

// ----- Per-match summary ledger (owner thread, POD) ---------------------------
void read_match_ledger(MatchLedger &out) noexcept;
void reset_match_ledger() noexcept;
void note_match_ledger(int32_t turns, int32_t cmp_wins) noexcept;

// ----- Lifecycle reset callbacks (zero allocation, no lock) --------------------
enum LifecycleResetKind : uint8_t {
    kResetEnterState = 0,
    kResetEndCombatBattle = 1,
    kResetExitState = 2,
};
using LifecycleResetCallback = void (*)(LifecycleResetKind kind) noexcept;

// Registers one fixed-size callback slot (up to 4). Returns false when full or null.
bool register_lifecycle_reset_callback(LifecycleResetCallback cb) noexcept;
void clear_lifecycle_reset_callbacks_for_test() noexcept;
void dispatch_lifecycle_reset(LifecycleResetKind kind) noexcept;

// ----- Seqlock -----------------------------------------------------------------
// Single-writer publish. The writer stamps a monotonic frame_seq and publishes the whole
// snapshot with a release fence between the odd/even sequence writes.
void publish_snapshot(const CombatSnapshot &snapshot) noexcept;
// Bounded lock-free read. Returns false only when a concurrent writer kept the sequence
// changing for max_attempts tries. out is untouched on failure.
bool try_read_snapshot(CombatSnapshot &out, int max_attempts = 8) noexcept;
uint64_t current_frame_seq() noexcept;
// Resets the seqlock and writer state. Tests only; never called from a hook.
void reset_for_test() noexcept;

// ----- Hot-path lifecycle hooks (Unity owner thread, noexcept) -----------------
void publish_combat_lifecycle(bool in_battle, bool shield_modal_open, void *instance,
                              uint64_t now_ms) noexcept;
void publish_shield_modal(bool open, uint64_t now_ms) noexcept;
void apply_lifecycle_event(CombatSnapshot &snap, LifecycleEvent event, void *instance,
                           uint64_t now_ms) noexcept;
void publish_actor_side(uint8_t side, const CombatSide &data) noexcept;
void clear_actor_sides() noexcept;

// ----- Staleness watchdog ------------------------------------------------------
// True when telemetry is missing, zero-timestamped, from the future (clock reset), or
// older than max_age_ms. Auto-tap and auto-swap are suppressed while stale.
bool is_snapshot_stale(const CombatSnapshot &snap, uint64_t current_tick_ms,
                       uint64_t max_age_ms = kSnapshotMaxAgeMs) noexcept;
bool is_current_snapshot_stale(uint64_t current_tick_ms,
                               uint64_t max_age_ms = kSnapshotMaxAgeMs) noexcept;

// ----- Actor side tagging and fast-action gate ---------------------------------
bool valid_side(uint8_t side) noexcept;
// Resolves an actor id to its side tag. actor_id == 0 falls back to snapshot.actor_side.
uint8_t side_of_actor(const CombatSnapshot &snap, uint64_t actor_id) noexcept;
// Reads only snap.sides[side]; opponent energy/boosts can never affect the player.
bool can_issue_fast_action(const CombatSnapshot &snap, uint8_t side) noexcept;
bool player_can_issue_fast_action(const CombatSnapshot &snap) noexcept;
// Fresh snapshot, in battle, shield modal closed, and the player side can act.
bool can_auto_tap(const CombatSnapshot &snap, uint64_t now_ms,
                  uint64_t max_age_ms = kSnapshotMaxAgeMs) noexcept;

// ----- Forced-switch / KO latch ------------------------------------------------
struct SwapLatch {
    uint8_t side;
    uint8_t forced;   // KO or swap_available_turn <= current_turn
    uint8_t ko;       // active faint guard
    uint8_t legal;    // swap may be issued now
    int32_t swap_available_turn;
    int32_t current_turn;
    int32_t age_ms;
    int32_t reserved;
};

void clear_swap_latch(SwapLatch &latch) noexcept;
void update_swap_latch(SwapLatch &latch, const CombatSnapshot &snap, uint8_t side) noexcept;
bool forced_switch_pending(const SwapLatch &latch) noexcept;
// Auto-swap gate: fresh snapshot, in battle, shield modal closed, player side only,
// active not fainted, and swap_available_turn <= current_turn.
bool latch_allows_auto_swap(const SwapLatch &latch, const CombatSnapshot &snap, uint64_t now_ms,
                            uint64_t max_age_ms = kSnapshotMaxAgeMs) noexcept;

// ----- Post-match auto-continue ------------------------------------------------
enum PostMatchDecision : int32_t {
    kPostMatchHalt = 0,
    kPostMatchContinue = 1,
    kPostMatchBackoff = 2,
};

extern std::atomic<bool> g_post_match_continue_pref;

bool set_post_match_continue(bool enabled) noexcept;
bool get_post_match_continue() noexcept;
void set_reward_status(int reward_status) noexcept;
int current_reward_status() noexcept;
PostMatchDecision post_match_decision(int reward_status) noexcept;
// Gated on g_post_match_continue_pref. Allows 1 (RewardsGranted), 4 (NoRewards) and
// 5 (RewardsEligible); halts/backs off on 2 (MaxRewardsReceived), 3 (PlayerBagFull)
// and any unknown value.
bool can_auto_continue_post_match(int reward_status) noexcept;
bool can_auto_continue_post_match(const CombatSnapshot &snap) noexcept;

struct RematchProtoView {
    int32_t reward_status;
    uint8_t has_combat_rematch;
    uint8_t present;
    uint8_t reward_status_valid;
    uint8_t reserved;
};

// Raw offset read of CombatRematchProto: RewardStatus +0x14, CombatRematch +0x30.
bool read_rematch_proto(const void *combat_rematch_proto, RematchProtoView &out) noexcept;

// Raw offset read of BattleActorState.SwapAvailableTurn (+0x78) and
// BattleActorProto.SwapAvailableTurn (+0x38) for cold snapshot enrichment. These never
// fall back to ChallengeMilestoneGuiController.IsLocalPlayer.
bool read_actor_swap_available_turn(const void *battle_actor_state, int32_t &out) noexcept;
bool read_actor_proto_swap_available_turn(const void *actor_proto, int32_t &out) noexcept;

// ----- Hook registration (libil2cpp bounds checks + hooks_armed gate) -----------
struct HookReport {
    uintptr_t module_base;
    uintptr_t module_end;
    uint64_t module_size;
    uint32_t hook_count;
    uint32_t armed_count;
    uint32_t out_of_range_count;
    uint8_t module_found;
    uint8_t hooks_armed;
    uint8_t backend_available;
    uint8_t reserved;
};

bool hooks_armed() noexcept;
const HookReport &hook_report() noexcept;
size_t hook_rva_count() noexcept;
const uint64_t *hook_rvas() noexcept;
bool resolve_libil2cpp_mapping(uintptr_t &base, uintptr_t &end) noexcept;
void validate_hook_table(uintptr_t base, uint64_t module_size, HookReport &report) noexcept;
// Resolves libil2cpp.so from /proc/self/maps, range-checks every RVA, then installs the
// hooks through PGRazor's vendored Dobby (DobbyHook / DobbyDestroy). Installation is
// guarded by std::call_once. One failed RVA does not stop the remaining hooks.
// hooks_armed becomes true only when every hook was in bounds, DobbyHook returned 0 and
// the original trampoline is non-null.
bool register_dobby_hooks() noexcept;
inline bool register_hooks() noexcept { return register_dobby_hooks(); }
void unregister_hooks() noexcept;

// Owner-thread tick integration: installs hooks once, then fills the snapshot sides from
// the Auto PvP read-only telemetry and publishes it. No pvp_rank calls here.
void pgr_sbg_tick(uint64_t owner_tid, const PgrSharedMetadataOutput *metadata) noexcept;

}  // namespace pgr_sbg

// ----- JNI exports for GblAutomationConfig (dev.pgrazor / com.pgraz alias) ------
// Registered by pgrazor_register_smart_battle_gen_jni; the Java class declares
// nativeSetPostMatchContinue(boolean) and nativeGetPostMatchContinue().
int pgrazor_register_smart_battle_gen_jni(void *vm, void *env) noexcept;
