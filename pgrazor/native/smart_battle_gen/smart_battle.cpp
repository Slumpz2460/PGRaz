// Smart Battle Gen hot path: CombatSnapshot seqlock, staleness watchdog, actor side
// tagging, forced-switch/KO latch, post-match gating, hook registration and JNI config.
//
// This translation unit is compiled with -fno-exceptions. Nothing here allocates,
// calls pvp_rank, or resolves HoloPokemonMoveExt / managed metadata: those live in
// pvp_predictor_cold.cpp and run on the cold owner thread only.
#include "smart_battle.hpp"

#include "../gbl_autopvp.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <new>
#include <time.h>
// Vendored Dobby header (${DOBBY_SOURCE_DIR}/include/dobby.h, added by
// pgrazor/native/CMakeLists.txt and already used by hook_engine.cpp).
#if defined(__ANDROID__)
#include "dobby.h"
#else
// Host tests do not link Dobby. Weak references stay null, so registration fails
// closed instead of reporting hooks as armed.
extern "C" int DobbyHook(void *address, void *replace_func, void **origin_func)
    __attribute__((weak));
extern "C" int DobbyDestroy(void *address) __attribute__((weak));
#endif
// Weak reference keeps focused host tests linkable without liblog.
extern "C" int __android_log_print(int, const char *, const char *, ...)
    __attribute__((weak, format(printf, 3, 4)));

namespace pgr_sbg {

std::atomic<bool> g_post_match_continue_pref{false};
namespace { std::atomic<int32_t> g_reward_status{kRewardUnset}; }

namespace {

// Use the shared PGRazorGBL logcat tag so Dobby hook registration lines are visible
// with the same `logcat -s PGRazorGBL` filter as the GBL decision logs. Every hook line
// still carries the searchable "SMART_BATTLE_GEN hook=DobbyHook" text.
constexpr const char *kTag = "PGRazorGBL";
constexpr uint8_t kHookCount = 32;

uint64_t clock_ms() noexcept {
    timespec t{};
    if (clock_gettime(CLOCK_BOOTTIME, &t) != 0) {
        if (clock_gettime(CLOCK_MONOTONIC, &t) != 0) return 0;
    }
    return uint64_t(t.tv_sec) * 1000 + uint64_t(t.tv_nsec) / 1000000;
}

void log_info(const char *message) noexcept {
    if (__android_log_print) __android_log_print(4, kTag, "%s", message ? message : "");
}

void log_warn(const char *message) noexcept {
    if (__android_log_print) __android_log_print(5, kTag, "%s", message ? message : "");
}

bool dobby_available() noexcept {
#if defined(__ANDROID__)
    return true;
#else
    return DobbyHook != nullptr && DobbyDestroy != nullptr;
#endif
}

// ---------------------------------------------------------------------------
// Single-writer seqlock. g_frame_counter is also the snapshot.frame_seq source so
// frame_seq is monotonic even if a caller reuses an old snapshot value.
// ---------------------------------------------------------------------------
std::atomic<uint64_t> g_frame_counter{0};
std::atomic<uint64_t> g_seq{0};
alignas(64) CombatSnapshot g_snapshot{};

void write_snapshot_fields(const CombatSnapshot &snapshot) noexcept {
    std::memcpy(&g_snapshot, &snapshot, sizeof(g_snapshot));
}

// ---------------------------------------------------------------------------
// Hook table and reports. Every verified 0.441.2 manifest anchor that drives the
// smart-battle suite is listed here and installed through Dobby. Deduplicated by RVA:
// CombatVNext.End and EndCombatBattle share 0x96EB83C; CombatVNext.Exit and ExitState
// share 0x96EBB60.
// ---------------------------------------------------------------------------
enum HookKind : uint8_t {
    kHookLifecycle = 0,  // forwards + applies the snapshot lifecycle event
    kHookObserve = 1,    // forwards + records lock-free trace counters/flags only
};

enum HookObs : uint8_t {
    kObsNone = 0,
    kObsEnterState,
    kObsUpdateActorFromProto,
    kObsRemainingCombatShields,
    kObsUpdatePokemonFromProto,
    kObsMoveGetter,
    kObsDisableFastAttackInputs,
    kObsIsInputBlocked,
    kObsUpdateUiMode,
    kObsRefreshSwapWidget,
    kObsFadeSideSwapUI,
    kObsSuppressFastAttack,
    kObsFirstBrokenCondition,
    kObsOpenChallenge,
    kObsCompleteBattle,
    kObsSubmitChallenge,
    kObsWaitForOpponent,
    kObsGetLeagues,
    kObsVerifyEligibility,
    kObsMove2Purified,
    kObsSetAttack,
    kObsSetShield,
};

constexpr uint64_t kHookRvas[kHookCount] = {
    rva::CombatVNext::kStart,                              // 0
    rva::CombatVNext::kSync,                               // 1
    rva::CombatVNext::kEnd,                                // 2 EndCombatBattle
    rva::CombatVNext::kVNextSync,                          // 3
    rva::CombatVNext::kExit,                               // 4 ExitState
    rva::ShieldModal::kOpen,                               // 5
    rva::ShieldModal::kDismiss,                            // 6
    rva::Visuals::kEnergyMaybeChanged,                     // 7
    rva::CombatVNextBattleState::kEnterState,              // 8
    rva::BattleActorState::kUpdateActorFromProto,          // 9
    rva::BattleActorState::kGetRemainingCombatShields,     // 10
    rva::BattlePokemonState::kUpdatePokemonFromProto,      // 11
    rva::BattlePokemonState::kGetMove1,                    // 12
    rva::BattlePokemonState::kGetMove2,                    // 13
    rva::BattlePokemonState::kGetMove3,                    // 14
    rva::BattlePokemonState::kGetSpecialMove,              // 15
    rva::CombatVNextGuiController::kDisableFastAttackInputs,  // 16
    rva::CombatVNextGuiController::kGetIsInputBlocked,     // 17
    rva::CombatVNextGuiController::kUpdateUiMode,          // 18
    rva::CombatVNextGuiController::kRefreshSwapWidget,     // 19
    rva::CombatVNextGuiController::kFadeSideSwapUI,        // 20
    rva::CombatVNextGestureHandler::kGetSuppressFastAttackOnChargeButtonTap,  // 21
    rva::BattlePartyService::kGetFirstBrokenCondition,     // 22
    rva::BattlePartyService::kOpenCombatChallenge,         // 23
    rva::BattlePartyService::kCompletePvpVNextCombatBattle, // 24
    rva::BattlePartyService::kSubmitCombatChallengePokemon, // 25
    rva::BattlePartyService::kWaitForOpponentVNext,        // 26
    rva::BattlePartyService::kGetEligibleCombatLeagues,    // 27
    rva::BattlePartyService::kVerifyEligibility,           // 28
    rva::Move::kGetMove2IsPurifiedExclusive,               // 29
    rva::BattleTurnAction::kSetAttack,                     // 30 battle turn counter
    rva::BattleTurnAction::kSetShield,                     // 31 battle turn counter
};

constexpr const char *const kHookNames[kHookCount] = {
    "CombatVNext.Start",
    "CombatVNext.Sync",
    "CombatVNext.End/EndCombatBattle",
    "CombatVNext.VNextSync",
    "CombatVNext.Exit/ExitState",
    "ShieldModal.Open",
    "ShieldModal.Dismiss",
    "EnergyMaybeChanged",
    "CombatVNextBattleState.EnterState",
    "BattleActorState.UpdateActorFromProto",
    "BattleActorState.get_RemainingCombatShields",
    "BattlePokemonState.UpdatePokemonFromProto",
    "BattlePokemonState.get_Move1",
    "BattlePokemonState.get_Move2",
    "BattlePokemonState.get_Move3",
    "BattlePokemonState.get_SpecialMove",
    "CombatVNextGuiController.DisableFastAttackInputs",
    "CombatVNextGuiController.get_IsInputBlocked",
    "CombatVNextGuiController.UpdateUiMode",
    "CombatVNextGuiController.RefreshSwapWidget",
    "CombatVNextGuiController.FadeSideSwapUI",
    "CombatVNextGestureHandler.get_SuppressFastAttackOnChargeButtonTap",
    "BattlePartyService.GetFirstBrokenCondition",
    "BattlePartyService.OpenCombatChallenge",
    "BattlePartyService.CompletePvpVNextCombatBattle",
    "BattlePartyService.SubmitCombatChallengePokemon",
    "BattlePartyService.WaitForOpponentVNext",
    "BattlePartyService.GetEligibleCombatLeagues",
    "BattlePartyService.VerifyEligibility",
    "Move.get_Move2IsPurifiedExclusive",
    "BattleTurnAction.SetAttack",
    "BattleTurnAction.SetShield",
};

constexpr uint8_t kHookKinds[kHookCount] = {
    kHookLifecycle, kHookLifecycle, kHookLifecycle, kHookLifecycle, kHookLifecycle,
    kHookLifecycle, kHookLifecycle, kHookLifecycle, kHookLifecycle,
    kHookObserve, kHookObserve, kHookObserve, kHookObserve, kHookObserve, kHookObserve,
    kHookObserve, kHookObserve, kHookObserve, kHookObserve, kHookObserve, kHookObserve,
    kHookObserve, kHookObserve, kHookObserve, kHookObserve,     kHookObserve, kHookObserve, kHookObserve, kHookObserve, kHookObserve,
    kHookObserve, kHookObserve,
};

constexpr uint8_t kHookObs[kHookCount] = {
    kObsNone, kObsNone, kObsNone, kObsNone, kObsNone, kObsNone, kObsNone, kObsNone,
    kObsEnterState, kObsUpdateActorFromProto, kObsRemainingCombatShields,
    kObsUpdatePokemonFromProto, kObsMoveGetter, kObsMoveGetter, kObsMoveGetter, kObsMoveGetter,
    kObsDisableFastAttackInputs, kObsIsInputBlocked, kObsUpdateUiMode, kObsRefreshSwapWidget,
    kObsFadeSideSwapUI, kObsSuppressFastAttack, kObsFirstBrokenCondition, kObsOpenChallenge,
    kObsCompleteBattle, kObsSubmitChallenge, kObsWaitForOpponent, kObsGetLeagues,
    kObsVerifyEligibility, kObsMove2Purified, kObsSetAttack, kObsSetShield,
};

constexpr LifecycleEvent kHookEvents[kHookCount] = {
    kLifecycleCombatStart, kLifecycleCombatSync, kLifecycleCombatEnd, kLifecycleVNextSync,
    kLifecycleCombatExit, kLifecycleShieldOpen, kLifecycleShieldDismiss,
    kLifecycleEnergyMaybeChanged, kLifecycleEnterState,
    kLifecycleCombatSync, kLifecycleCombatSync, kLifecycleCombatSync, kLifecycleCombatSync,
    kLifecycleCombatSync, kLifecycleCombatSync, kLifecycleCombatSync, kLifecycleCombatSync,
    kLifecycleCombatSync, kLifecycleCombatSync, kLifecycleCombatSync, kLifecycleCombatSync,
    kLifecycleCombatSync, kLifecycleGetFirstBrokenCondition, kLifecycleOpenChallenge,
    kLifecycleCompleteBattle, kLifecycleSubmitCombatChallenge, kLifecycleWaitForOpponent,
    kLifecycleCombatSync, kLifecycleVerifyEligibility, kLifecycleCombatSync,
    kLifecycleCombatSync, kLifecycleCombatSync,
};

constexpr bool hook_tables_consistent() noexcept {
    for (uint8_t i = 0; i < kHookCount; ++i) {
        if (!kHookNames[i]) return false;
        if (kHookKinds[i] > kHookObserve) return false;
        if (kHookKinds[i] == kHookObserve && kHookObs[i] == kObsNone) return false;
    }
    return true;
}
static_assert(hook_tables_consistent(), "hook tables must stay consistent");

std::atomic<bool> g_hooks_armed{false};
std::atomic<bool> g_install_attempted{false};
std::once_flag g_init_once;
void *g_originals[kHookCount] = {};
HookReport g_report{};
std::atomic<uint32_t> g_hook_hits[kHookCount]{};
std::atomic<uint32_t> g_hook_logged_hits[kHookCount]{};

// Lock-free trace atomics (mirrored by read_combat_trace).
std::atomic<uint64_t> g_trace_state_enter_ms{0};
std::atomic<uint64_t> g_trace_state_end_ms{0};
std::atomic<uint64_t> g_trace_state_exit_ms{0};
std::atomic<uint64_t> g_trace_wait_opponent_since_ms{0};
std::atomic<uint64_t> g_trace_wait_opponent_last_ms{0};
std::atomic<uint64_t> g_trace_submit_last_ms{0};
std::atomic<uint64_t> g_trace_complete_last_ms{0};
std::atomic<uint64_t> g_trace_cinematic_until_ms{0};
std::atomic<uint64_t> g_trace_input_blocked_until_ms{0};
std::atomic<uint64_t> g_trace_verify_eligibility_ms{0};
std::atomic<uint64_t> g_trace_broken_condition_ms{0};
std::atomic<uint32_t> g_trace_wait_opponent_hits{0};
std::atomic<uint32_t> g_trace_submit_hits{0};
std::atomic<uint32_t> g_trace_complete_hits{0};
std::atomic<uint32_t> g_trace_open_challenge_hits{0};
std::atomic<uint32_t> g_trace_get_leagues_hits{0};
std::atomic<int32_t> g_trace_ui_mode{0};
std::atomic<int32_t> g_trace_verify_eligibility{0};
std::atomic<int32_t> g_trace_broken_condition{0};
std::atomic<int32_t> g_trace_remaining_shields{-1};
std::atomic<int32_t> g_trace_current_shields{-1};
std::atomic<int32_t> g_trace_current_turn{0};
std::atomic<int32_t> g_trace_swap_available_turn{0};
std::atomic<int32_t> g_trace_party_id{0};
std::atomic<uint8_t> g_trace_input_blocked{0};
std::atomic<uint8_t> g_trace_fast_attack_disabled{0};
std::atomic<uint8_t> g_trace_suppress_fast_attack{0};
std::atomic<uint8_t> g_trace_swap_widget_ready{0};
std::atomic<uint8_t> g_trace_battle_state{0};
std::atomic<uint8_t> g_trace_move2_purified{0};

// Fixed-size lifecycle reset callback slots (zero allocation, no lock).
constexpr int kMaxLifecycleCallbacks = 4;
std::atomic<LifecycleResetCallback> g_reset_callbacks[kMaxLifecycleCallbacks]{};

// Per-match POD foe predictor. Unity owner thread only; reset by the lifecycle hooks.
FoeMovePredictor g_foe_predictor{};

// Per-match summary ledger and external counters published by the GBL owner tick.
MatchLedger g_match_ledger{};
std::atomic<int32_t> g_ledger_external_turns{0};
std::atomic<int32_t> g_ledger_external_cmp_wins{0};

// Rate-limited hit-count breadcrumbs for the hooks that drive combat state:
// CombatVNext.Start (0), ShieldModal.Open (5), EnergyMaybeChanged (7), EnterState (8)
// and WaitForOpponentVNext (26). Logs the first 3 hits then every 25th hit.
bool hook_hit_is_logged(int index) noexcept {
    return index == 0 || index == 5 || index == 7 || index == 8 || index == 26;
}

void record_hook_hit(int index) noexcept {
    if (index < 0 || index >= kHookCount) return;
    if (!hook_hit_is_logged(index)) return;
    const uint32_t hits = g_hook_hits[index].fetch_add(1, std::memory_order_relaxed) + 1;
    if (hits > 3 && (hits % 25) != 0) return;
    uint32_t logged = g_hook_logged_hits[index].load(std::memory_order_relaxed);
    if (logged == hits) return;
    if (!g_hook_logged_hits[index].compare_exchange_strong(logged, hits,
                                                            std::memory_order_relaxed)) {
        return;
    }
    char line[160];
    std::snprintf(line, sizeof(line), "SMART_BATTLE_GEN hook_hit name=%s hits=%u armed=%u",
                  kHookNames[index], hits,
                  g_hooks_armed.load(std::memory_order_relaxed) ? 1u : 0u);
    log_info(line);
}

void record_counter_hit(int index) noexcept {
    if (index < 0 || index >= kHookCount) return;
    g_hook_hits[index].fetch_add(1, std::memory_order_relaxed);
}

// Updates lock-free trace atomics for an observation hook. Zero allocation, no log.
void handle_observation(uint8_t obs, uintptr_t result, uintptr_t a0, uintptr_t a1) noexcept {
    const uint64_t now = clock_ms();
    switch (obs) {
        case kObsUpdateActorFromProto: {
            if (a0) {
                const uint8_t *actor = static_cast<const uint8_t *>(reinterpret_cast<const void *>(a0));
                int32_t party_id = 0;
                std::memcpy(&party_id, actor + off::BattleActorState::kPartyId, sizeof(party_id));
                g_trace_party_id.store(party_id, std::memory_order_relaxed);
                if (party_id > 0) g_match_ledger.party_id = party_id;  // owner thread only
                int32_t swap_turn = 0;
                std::memcpy(&swap_turn, actor + off::BattleActorState::kSwapAvailableTurn,
                            sizeof(swap_turn));
                if (swap_turn > 0)
                    g_trace_swap_available_turn.store(swap_turn, std::memory_order_relaxed);
            }
            break;
        }
        case kObsRemainingCombatShields: {
            // Both actors call get_RemainingCombatShields; only tag the local party actor
            // when the actor's PartyId (+0x70) is readable and differs from ours.
            bool local = true;
            if (a0) {
                int32_t actor_party = 0;
                std::memcpy(&actor_party,
                            static_cast<const uint8_t *>(reinterpret_cast<const void *>(a0)) +
                                off::BattleActorState::kPartyId,
                            sizeof(actor_party));
                const int32_t local_party = g_trace_party_id.load(std::memory_order_relaxed);
                if (actor_party > 0 && local_party > 0 && actor_party != local_party) local = false;
            }
            if (local)
                g_trace_remaining_shields.store(static_cast<int32_t>(result),
                                                std::memory_order_relaxed);
            break;
        }
        case kObsUpdatePokemonFromProto: {
            if (a0) {
                int32_t shields = 0;
                std::memcpy(&shields,
                            static_cast<const uint8_t *>(reinterpret_cast<const void *>(a0)) +
                                off::BattlePokemonState::kCurrentShields,
                            sizeof(shields));
                if (shields >= 0)
                    g_trace_current_shields.store(shields, std::memory_order_relaxed);
            }
            break;
        }
        case kObsSetAttack:
        case kObsSetShield: {
            // BattleTurnAction.SetAttack/SetShield: battle turn counter Turn (+0x70).
            if (a0) {
                int32_t turn = 0;
                std::memcpy(&turn,
                            static_cast<const uint8_t *>(reinterpret_cast<const void *>(a0)) +
                                off::BattleTurnAction::kTurn,
                            sizeof(turn));
                if (turn > 0) {
                    const int32_t prev = g_trace_current_turn.load(std::memory_order_relaxed);
                    if (turn > prev)
                        g_trace_current_turn.store(turn, std::memory_order_relaxed);
                }
            }
            break;
        }
        case kObsDisableFastAttackInputs:
            g_trace_fast_attack_disabled.store(1, std::memory_order_relaxed);
            g_trace_input_blocked_until_ms.store(now + 400, std::memory_order_relaxed);
            break;
        case kObsIsInputBlocked: {
            const uint8_t blocked = (result & 0xFFu) ? 1 : 0;
            g_trace_input_blocked.store(blocked, std::memory_order_relaxed);
            if (blocked) g_trace_input_blocked_until_ms.store(now + 400, std::memory_order_relaxed);
            break;
        }
        case kObsUpdateUiMode:
            g_trace_ui_mode.store(static_cast<int32_t>(a1), std::memory_order_relaxed);
            break;
        case kObsRefreshSwapWidget:
            g_trace_swap_widget_ready.store(1, std::memory_order_relaxed);
            break;
        case kObsFadeSideSwapUI:
            g_trace_cinematic_until_ms.store(now + 800, std::memory_order_relaxed);
            break;
        case kObsSuppressFastAttack: {
            const uint8_t on = (result & 0xFFu) ? 1 : 0;
            g_trace_suppress_fast_attack.store(on, std::memory_order_relaxed);
            if (on) g_trace_cinematic_until_ms.store(now + 500, std::memory_order_relaxed);
            break;
        }
        case kObsFirstBrokenCondition:
            g_trace_broken_condition.store(static_cast<int32_t>(result), std::memory_order_relaxed);
            g_trace_broken_condition_ms.store(now, std::memory_order_relaxed);
            break;
        case kObsOpenChallenge:
            g_trace_open_challenge_hits.fetch_add(1, std::memory_order_relaxed);
            break;
        case kObsCompleteBattle:
            g_trace_complete_hits.fetch_add(1, std::memory_order_relaxed);
            g_trace_complete_last_ms.store(now, std::memory_order_relaxed);
            g_trace_wait_opponent_since_ms.store(0, std::memory_order_release);
            break;
        case kObsSubmitChallenge:
            g_trace_submit_hits.fetch_add(1, std::memory_order_relaxed);
            g_trace_submit_last_ms.store(now, std::memory_order_relaxed);
            g_trace_wait_opponent_since_ms.store(0, std::memory_order_release);
            break;
        case kObsWaitForOpponent: {
            uint64_t since = g_trace_wait_opponent_since_ms.load(std::memory_order_relaxed);
            if (!since || now < since) {
                g_trace_wait_opponent_since_ms.store(now, std::memory_order_release);
            }
            g_trace_wait_opponent_last_ms.store(now, std::memory_order_relaxed);
            g_trace_wait_opponent_hits.fetch_add(1, std::memory_order_relaxed);
            break;
        }
        case kObsGetLeagues:
            g_trace_get_leagues_hits.fetch_add(1, std::memory_order_relaxed);
            break;
        case kObsVerifyEligibility:
            g_trace_verify_eligibility.store(static_cast<int32_t>(result & 0xFFu),
                                             std::memory_order_relaxed);
            g_trace_verify_eligibility_ms.store(now, std::memory_order_relaxed);
            break;
        case kObsMove2Purified:
            g_trace_move2_purified.store((result & 0xFFu) ? 1 : 0, std::memory_order_relaxed);
            break;
        default:
            break;
    }
}

// Re-arms std::call_once after unregister/native reset (single-threaded paths only).
void reset_init_once() noexcept {
    g_init_once.~once_flag();
    new (&g_init_once) std::once_flag();
}

// Forward every ABI argument register opaquely: x0..x7 (this + integer/pointer args,
// including structs passed by reference or in registers) and v0..v7 (FP/HFA args).
// No struct-by-value layout is guessed in these raw hook prototypes.
using HookFn = uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                             uintptr_t, uintptr_t, uintptr_t, double, double, double,
                             double, double, double, double, double);

uintptr_t call_and_record(int index, uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3,
                          uintptr_t a4, uintptr_t a5, uintptr_t a6, uintptr_t a7, double v0,
                          double v1, double v2, double v3, double v4, double v5, double v6,
                          double v7, LifecycleEvent event) noexcept {
    const HookFn original = reinterpret_cast<HookFn>(g_originals[index]);
    if (!original) return 0;
    const uintptr_t result = original(a0, a1, a2, a3, a4, a5, a6, a7,
                                      v0, v1, v2, v3, v4, v5, v6, v7);
    // Per-hook isolation: this hook is installed, so record its lifecycle event even
    // when another RVA failed to install (ExitState cleanup must keep working).
    // Hot path: fixed-size memcpy only. No allocation, reflection, pvp_rank or move lookup.
    CombatSnapshot snap;
    if (!try_read_snapshot(snap)) snap = empty_snapshot();
    apply_lifecycle_event(snap, event, reinterpret_cast<void *>(a0), clock_ms());
    snap.hooks_armed = g_hooks_armed.load(std::memory_order_acquire) ? 1 : 0;
    publish_snapshot(snap);
    record_hook_hit(index);
    return result;
}

// Observation hooks: forward the call and record counters/flags only. No snapshot copy,
// no allocation, no mutex, no proto dereference and no log (rate-limited only for the
// key lifecycle counters).
uintptr_t call_observation(int index, uint8_t obs, uintptr_t a0, uintptr_t a1, uintptr_t a2,
                           uintptr_t a3, uintptr_t a4, uintptr_t a5, uintptr_t a6, uintptr_t a7,
                           double v0, double v1, double v2, double v3, double v4, double v5,
                           double v6, double v7) noexcept {
    const HookFn original = reinterpret_cast<HookFn>(g_originals[index]);
    if (!original) return 0;
    const uintptr_t result = original(a0, a1, a2, a3, a4, a5, a6, a7,
                                      v0, v1, v2, v3, v4, v5, v6, v7);
    handle_observation(obs, result, a0, a1);
    if (obs == kObsWaitForOpponent) record_hook_hit(index);
    else record_counter_hit(index);
    return result;
}

#define PGR_SBG_ARGS                                                                          \
    uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3, uintptr_t a4, uintptr_t a5,      \
        uintptr_t a6, uintptr_t a7, double v0, double v1, double v2, double v3, double v4,      \
        double v5, double v6, double v7
#define PGR_SBG_PASS a0, a1, a2, a3, a4, a5, a6, a7, v0, v1, v2, v3, v4, v5, v6, v7

#define PGR_SBG_DEFINE_LIFECYCLE_HOOK(fn_name, index_value, lifecycle_value)                 \
    uintptr_t fn_name(PGR_SBG_ARGS) noexcept {                                               \
        return call_and_record(index_value, PGR_SBG_PASS, lifecycle_value);                  \
    }

#define PGR_SBG_DEFINE_OBSERVATION_HOOK(fn_name, index_value, obs_value)                     \
    uintptr_t fn_name(PGR_SBG_ARGS) noexcept {                                               \
        return call_observation(index_value, obs_value, PGR_SBG_PASS);                       \
    }

PGR_SBG_DEFINE_LIFECYCLE_HOOK(hook_combat_start, 0, kLifecycleCombatStart)
PGR_SBG_DEFINE_LIFECYCLE_HOOK(hook_combat_sync, 1, kLifecycleCombatSync)
PGR_SBG_DEFINE_LIFECYCLE_HOOK(hook_combat_end, 2, kLifecycleCombatEnd)
PGR_SBG_DEFINE_LIFECYCLE_HOOK(hook_combat_vnext_sync, 3, kLifecycleVNextSync)
PGR_SBG_DEFINE_LIFECYCLE_HOOK(hook_combat_exit, 4, kLifecycleCombatExit)
PGR_SBG_DEFINE_LIFECYCLE_HOOK(hook_shield_open, 5, kLifecycleShieldOpen)
PGR_SBG_DEFINE_LIFECYCLE_HOOK(hook_shield_dismiss, 6, kLifecycleShieldDismiss)
PGR_SBG_DEFINE_LIFECYCLE_HOOK(hook_energy_maybe_changed, 7, kLifecycleEnergyMaybeChanged)
PGR_SBG_DEFINE_LIFECYCLE_HOOK(hook_enter_state, 8, kLifecycleEnterState)
PGR_SBG_DEFINE_OBSERVATION_HOOK(hook_update_actor, 9, kObsUpdateActorFromProto)
PGR_SBG_DEFINE_OBSERVATION_HOOK(hook_remaining_shields, 10, kObsRemainingCombatShields)
PGR_SBG_DEFINE_OBSERVATION_HOOK(hook_update_pokemon, 11, kObsUpdatePokemonFromProto)
PGR_SBG_DEFINE_OBSERVATION_HOOK(hook_move1, 12, kObsMoveGetter)
PGR_SBG_DEFINE_OBSERVATION_HOOK(hook_move2, 13, kObsMoveGetter)
PGR_SBG_DEFINE_OBSERVATION_HOOK(hook_move3, 14, kObsMoveGetter)
PGR_SBG_DEFINE_OBSERVATION_HOOK(hook_special_move, 15, kObsMoveGetter)
PGR_SBG_DEFINE_OBSERVATION_HOOK(hook_disable_fast_inputs, 16, kObsDisableFastAttackInputs)
PGR_SBG_DEFINE_OBSERVATION_HOOK(hook_is_input_blocked, 17, kObsIsInputBlocked)
PGR_SBG_DEFINE_OBSERVATION_HOOK(hook_update_ui_mode, 18, kObsUpdateUiMode)
PGR_SBG_DEFINE_OBSERVATION_HOOK(hook_refresh_swap_widget, 19, kObsRefreshSwapWidget)
PGR_SBG_DEFINE_OBSERVATION_HOOK(hook_fade_side_swap, 20, kObsFadeSideSwapUI)
PGR_SBG_DEFINE_OBSERVATION_HOOK(hook_suppress_fast_attack, 21, kObsSuppressFastAttack)
PGR_SBG_DEFINE_OBSERVATION_HOOK(hook_first_broken, 22, kObsFirstBrokenCondition)
PGR_SBG_DEFINE_OBSERVATION_HOOK(hook_open_challenge, 23, kObsOpenChallenge)
PGR_SBG_DEFINE_OBSERVATION_HOOK(hook_complete_battle, 24, kObsCompleteBattle)
PGR_SBG_DEFINE_OBSERVATION_HOOK(hook_submit_challenge, 25, kObsSubmitChallenge)
PGR_SBG_DEFINE_OBSERVATION_HOOK(hook_wait_opponent, 26, kObsWaitForOpponent)
PGR_SBG_DEFINE_OBSERVATION_HOOK(hook_get_leagues, 27, kObsGetLeagues)
PGR_SBG_DEFINE_OBSERVATION_HOOK(hook_verify_eligibility, 28, kObsVerifyEligibility)
PGR_SBG_DEFINE_OBSERVATION_HOOK(hook_move2_purified, 29, kObsMove2Purified)
PGR_SBG_DEFINE_OBSERVATION_HOOK(hook_set_attack, 30, kObsSetAttack)
PGR_SBG_DEFINE_OBSERVATION_HOOK(hook_set_shield, 31, kObsSetShield)

#undef PGR_SBG_DEFINE_LIFECYCLE_HOOK
#undef PGR_SBG_DEFINE_OBSERVATION_HOOK
#undef PGR_SBG_ARGS
#undef PGR_SBG_PASS

void *const kHookReplacements[kHookCount] = {
    reinterpret_cast<void *>(&hook_combat_start),
    reinterpret_cast<void *>(&hook_combat_sync),
    reinterpret_cast<void *>(&hook_combat_end),
    reinterpret_cast<void *>(&hook_combat_vnext_sync),
    reinterpret_cast<void *>(&hook_combat_exit),
    reinterpret_cast<void *>(&hook_shield_open),
    reinterpret_cast<void *>(&hook_shield_dismiss),
    reinterpret_cast<void *>(&hook_energy_maybe_changed),
    reinterpret_cast<void *>(&hook_enter_state),
    reinterpret_cast<void *>(&hook_update_actor),
    reinterpret_cast<void *>(&hook_remaining_shields),
    reinterpret_cast<void *>(&hook_update_pokemon),
    reinterpret_cast<void *>(&hook_move1),
    reinterpret_cast<void *>(&hook_move2),
    reinterpret_cast<void *>(&hook_move3),
    reinterpret_cast<void *>(&hook_special_move),
    reinterpret_cast<void *>(&hook_disable_fast_inputs),
    reinterpret_cast<void *>(&hook_is_input_blocked),
    reinterpret_cast<void *>(&hook_update_ui_mode),
    reinterpret_cast<void *>(&hook_refresh_swap_widget),
    reinterpret_cast<void *>(&hook_fade_side_swap),
    reinterpret_cast<void *>(&hook_suppress_fast_attack),
    reinterpret_cast<void *>(&hook_first_broken),
    reinterpret_cast<void *>(&hook_open_challenge),
    reinterpret_cast<void *>(&hook_complete_battle),
    reinterpret_cast<void *>(&hook_submit_challenge),
    reinterpret_cast<void *>(&hook_wait_opponent),
    reinterpret_cast<void *>(&hook_get_leagues),
    reinterpret_cast<void *>(&hook_verify_eligibility),
    reinterpret_cast<void *>(&hook_move2_purified),
    reinterpret_cast<void *>(&hook_set_attack),
    reinterpret_cast<void *>(&hook_set_shield),
};

}  // namespace

// ----- Seqlock -----------------------------------------------------------------
void publish_snapshot(const CombatSnapshot &snapshot) noexcept {
    CombatSnapshot copy = snapshot;
    copy.frame_seq = g_frame_counter.fetch_add(1, std::memory_order_relaxed) + 1;
    const uint64_t seq = g_seq.load(std::memory_order_relaxed);
    g_seq.store(seq + 1, std::memory_order_relaxed);  // odd: writer active
    std::atomic_thread_fence(std::memory_order_release);
    write_snapshot_fields(copy);
    std::atomic_thread_fence(std::memory_order_release);
    g_seq.store(seq + 2, std::memory_order_release);  // even: stable
}

bool try_read_snapshot(CombatSnapshot &out, int max_attempts) noexcept {
    if (max_attempts < 1) max_attempts = 1;
    for (int attempt = 0; attempt < max_attempts; ++attempt) {
        const uint64_t before = g_seq.load(std::memory_order_acquire);
        if (before & 1u) continue;
        CombatSnapshot copy{};
        std::memcpy(&copy, &g_snapshot, sizeof(copy));
        std::atomic_thread_fence(std::memory_order_acquire);
        const uint64_t after = g_seq.load(std::memory_order_acquire);
        if (before == after) {
            std::memcpy(&out, &copy, sizeof(out));
            return true;
        }
    }
    return false;
}

uint64_t current_frame_seq() noexcept {
    return g_frame_counter.load(std::memory_order_acquire);
}

void reset_for_test() noexcept {
    g_seq.store(0, std::memory_order_relaxed);
    std::memset(&g_snapshot, 0, sizeof(g_snapshot));
    g_frame_counter.store(0, std::memory_order_relaxed);
    g_hooks_armed.store(false, std::memory_order_release);
    g_install_attempted.store(false, std::memory_order_release);
    std::memset(g_originals, 0, sizeof(g_originals));
    std::memset(&g_report, 0, sizeof(g_report));
    for (uint8_t i = 0; i < kHookCount; ++i) {
        g_hook_hits[i].store(0, std::memory_order_release);
        g_hook_logged_hits[i].store(0, std::memory_order_release);
    }
    reset_init_once();
    reset_combat_trace_for_test();
    reset_match_foe_predictor();
    reset_match_ledger();
    g_ledger_external_turns.store(0, std::memory_order_release);
    g_ledger_external_cmp_wins.store(0, std::memory_order_release);
    clear_lifecycle_reset_callbacks_for_test();
    g_reward_status.store(kRewardUnset, std::memory_order_release);
    g_post_match_continue_pref.store(false, std::memory_order_release);
}

// ----- Combat trace (lock-free observation copy) --------------------------------
void reset_combat_trace_for_test() noexcept {
    g_trace_state_enter_ms.store(0, std::memory_order_relaxed);
    g_trace_state_end_ms.store(0, std::memory_order_relaxed);
    g_trace_state_exit_ms.store(0, std::memory_order_relaxed);
    g_trace_wait_opponent_since_ms.store(0, std::memory_order_relaxed);
    g_trace_wait_opponent_last_ms.store(0, std::memory_order_relaxed);
    g_trace_submit_last_ms.store(0, std::memory_order_relaxed);
    g_trace_complete_last_ms.store(0, std::memory_order_relaxed);
    g_trace_cinematic_until_ms.store(0, std::memory_order_relaxed);
    g_trace_input_blocked_until_ms.store(0, std::memory_order_relaxed);
    g_trace_verify_eligibility_ms.store(0, std::memory_order_relaxed);
    g_trace_broken_condition_ms.store(0, std::memory_order_relaxed);
    g_trace_wait_opponent_hits.store(0, std::memory_order_relaxed);
    g_trace_submit_hits.store(0, std::memory_order_relaxed);
    g_trace_complete_hits.store(0, std::memory_order_relaxed);
    g_trace_open_challenge_hits.store(0, std::memory_order_relaxed);
    g_trace_get_leagues_hits.store(0, std::memory_order_relaxed);
    g_trace_ui_mode.store(0, std::memory_order_relaxed);
    g_trace_verify_eligibility.store(0, std::memory_order_relaxed);
    g_trace_broken_condition.store(0, std::memory_order_relaxed);
    g_trace_remaining_shields.store(-1, std::memory_order_relaxed);
    g_trace_current_shields.store(-1, std::memory_order_relaxed);
    g_trace_current_turn.store(0, std::memory_order_relaxed);
    g_trace_swap_available_turn.store(0, std::memory_order_relaxed);
    g_trace_party_id.store(0, std::memory_order_relaxed);
    g_trace_input_blocked.store(0, std::memory_order_relaxed);
    g_trace_fast_attack_disabled.store(0, std::memory_order_relaxed);
    g_trace_suppress_fast_attack.store(0, std::memory_order_relaxed);
    g_trace_swap_widget_ready.store(0, std::memory_order_relaxed);
    g_trace_battle_state.store(0, std::memory_order_relaxed);
    g_trace_move2_purified.store(0, std::memory_order_relaxed);
}

CombatTrace read_combat_trace() noexcept {
    CombatTrace t{};
    t.state_enter_ms = g_trace_state_enter_ms.load(std::memory_order_acquire);
    t.state_end_ms = g_trace_state_end_ms.load(std::memory_order_acquire);
    t.state_exit_ms = g_trace_state_exit_ms.load(std::memory_order_acquire);
    t.wait_opponent_since_ms = g_trace_wait_opponent_since_ms.load(std::memory_order_acquire);
    t.wait_opponent_last_ms = g_trace_wait_opponent_last_ms.load(std::memory_order_acquire);
    t.submit_last_ms = g_trace_submit_last_ms.load(std::memory_order_acquire);
    t.complete_last_ms = g_trace_complete_last_ms.load(std::memory_order_acquire);
    t.cinematic_until_ms = g_trace_cinematic_until_ms.load(std::memory_order_acquire);
    t.input_blocked_until_ms = g_trace_input_blocked_until_ms.load(std::memory_order_acquire);
    t.verify_eligibility_ms = g_trace_verify_eligibility_ms.load(std::memory_order_acquire);
    t.broken_condition_ms = g_trace_broken_condition_ms.load(std::memory_order_acquire);
    t.wait_opponent_hits = g_trace_wait_opponent_hits.load(std::memory_order_acquire);
    t.submit_hits = g_trace_submit_hits.load(std::memory_order_acquire);
    t.complete_hits = g_trace_complete_hits.load(std::memory_order_acquire);
    t.open_challenge_hits = g_trace_open_challenge_hits.load(std::memory_order_acquire);
    t.get_leagues_hits = g_trace_get_leagues_hits.load(std::memory_order_acquire);
    t.ui_mode = g_trace_ui_mode.load(std::memory_order_acquire);
    t.verify_eligibility = g_trace_verify_eligibility.load(std::memory_order_acquire);
    t.broken_condition = g_trace_broken_condition.load(std::memory_order_acquire);
    t.remaining_shields = g_trace_remaining_shields.load(std::memory_order_acquire);
    t.current_shields = g_trace_current_shields.load(std::memory_order_acquire);
    t.current_turn = g_trace_current_turn.load(std::memory_order_acquire);
    t.swap_available_turn = g_trace_swap_available_turn.load(std::memory_order_acquire);
    t.party_id = g_trace_party_id.load(std::memory_order_acquire);
    t.input_blocked = g_trace_input_blocked.load(std::memory_order_acquire);
    t.fast_attack_inputs_disabled = g_trace_fast_attack_disabled.load(std::memory_order_acquire);
    t.suppress_fast_attack_on_charge = g_trace_suppress_fast_attack.load(std::memory_order_acquire);
    t.swap_widget_ready = g_trace_swap_widget_ready.load(std::memory_order_acquire);
    t.battle_state = g_trace_battle_state.load(std::memory_order_acquire);
    t.move2_purified_exclusive = g_trace_move2_purified.load(std::memory_order_acquire);
    return t;
}

bool combat_state_stuck(uint64_t now_ms, const CombatTrace &trace, int32_t &out_state) noexcept {
    out_state = 0;
    if (!now_ms) return false;
    const uint64_t wait_since = trace.wait_opponent_since_ms;
    if (wait_since && now_ms >= wait_since && now_ms - wait_since >= kWaitOpponentStuckMs) {
        out_state = 1;  // WaitForOpponentVNext stuck
        return true;
    }
    if (trace.battle_state == 1) {
        uint64_t ref = trace.state_enter_ms;
        if (trace.wait_opponent_last_ms > ref) ref = trace.wait_opponent_last_ms;
        if (ref && now_ms >= ref && now_ms - ref >= kBattleStateStuckMs) {
            out_state = 2;  // entered CombatVNextBattleState stuck
            return true;
        }
    }
    return false;
}

bool is_combat_state_stuck(uint64_t now_ms, int32_t &out_state) noexcept {
    const CombatTrace trace = read_combat_trace();
    return combat_state_stuck(now_ms, trace, out_state);
}

void clear_wait_opponent_trace() noexcept {
    g_trace_wait_opponent_since_ms.store(0, std::memory_order_release);
    g_trace_wait_opponent_last_ms.store(0, std::memory_order_release);
}

// ----- POD foe move predictor ---------------------------------------------------
void reset_foe_move_predictor(FoeMovePredictor &p) noexcept {
    std::memset(&p, 0, sizeof(p));
    p.last_observed_energy = -1;
    p.last_predicted_slot = -1;
    for (int i = 0; i < kFoePredictorCandidates; ++i) {
        p.candidate_move_ids[i] = 0;
        p.candidate_costs[i] = 0;
        p.candidate_power[i] = 0;
        p.candidate_turns[i] = 0;
        p.prior_weights[i] = 500;
        p.buff_activation_chance[i] = 0;
        p.candidate_buff_mask[i] = 0;
    }
    p.last_bait_weight = 500;
    p.last_nuke_weight = 500;
    p.last_role = kFoeRoleUnknown;
}

bool set_foe_move_candidate(FoeMovePredictor &p, int slot, int32_t move_id, int32_t energy_cost,
                            int32_t power, int32_t duration_turns,
                            int32_t prior_weight) noexcept {
    if (slot < 0 || slot >= kFoePredictorCandidates || move_id <= 0) return false;
    int target = -1;
    for (int i = 0; i < kFoePredictorCandidates; ++i) {
        if (p.candidate_move_ids[i] == move_id) { target = i; break; }
    }
    if (target < 0) {
        if (p.candidate_move_ids[slot] == 0) target = slot;
        else {
            for (int i = 0; i < kFoePredictorCandidates; ++i) {
                if (p.candidate_move_ids[i] == 0) { target = i; break; }
            }
        }
    }
    if (target < 0) target = slot;
    const bool move_changed = p.candidate_move_ids[target] != move_id;
    p.candidate_move_ids[target] = move_id;
    p.candidate_costs[target] = energy_cost > 0 ? energy_cost : 0;
    p.candidate_power[target] = power > 0 ? power : 0;
    p.candidate_turns[target] = duration_turns > 0 ? duration_turns : 0;
    // Refreshing the same move keeps its cold-seeded move_buffs mask/chance; only a
    // changed candidate clears them so a stale move's buffs never leak across slots.
    if (move_changed) {
        p.buff_activation_chance[target] = 0;
        p.candidate_buff_mask[target] = 0;
    }
    if (prior_weight > 0) {
        p.prior_weights[target] = prior_weight;
    } else {
        const bool is_bait = (energy_cost > 0 && energy_cost <= 40) || (power > 0 && power < 70);
        p.prior_weights[target] = is_bait ? 600 : 500;
    }
    int count = 0;
    for (int i = 0; i < kFoePredictorCandidates; ++i) {
        if (p.candidate_move_ids[i] > 0) ++count;
    }
    p.candidate_count = static_cast<uint8_t>(count);
    p.valid = count > 0 ? 1 : 0;
    // Keep the narrowing history for the other slots; only the refreshed slot's mask
    // bits are reset so a changed move set is re-evaluated from scratch.
    p.seen_mask &= ~(1u << target);
    p.ruled_out_mask &= ~(1u << target);
    return true;
}

void observe_foe_energy_pod(FoeMovePredictor &p, int32_t energy, int32_t fast_energy,
                            int32_t foe_shields, int32_t foe_hp, int32_t my_hp) noexcept {
    (void)fast_energy;
    if (energy < 0) energy = 0;
    if (p.valid && p.last_observed_energy >= 0 && energy < p.last_observed_energy) {
        const int32_t delta = p.last_observed_energy - energy;
        if (delta > 0) {
            ++p.observed_casts;
            int32_t matched_slot = -1;
            for (int i = 0; i < kFoePredictorCandidates; ++i) {
                if (!p.candidate_move_ids[i]) continue;
                const int32_t cost = p.candidate_costs[i];
                const uint32_t bit = 1u << i;
                if (cost > 0 && cost == delta) {
                    p.seen_mask |= bit;
                    p.ruled_out_mask &= ~bit;
                    if (matched_slot < 0) matched_slot = i;
                } else if (cost > 0 && cost != delta) {
                    p.ruled_out_mask |= bit;
                }
            }
            if (matched_slot >= 0) {
                if (p.last_predicted_slot == matched_slot) ++p.pred_hits;
                else if (p.last_predicted_slot >= 0) ++p.pred_misses;
            }
        }
    }
    p.last_observed_energy = energy;
    if (!p.valid) {
        p.last_bait_weight = 0;
        p.last_nuke_weight = 0;
        p.last_role = kFoeRoleUnknown;
        return;
    }
    const bool low_hp = my_hp > 0 && my_hp <= 45;
    const bool shield_pressure = foe_shields == 0;
    const bool bait_window = foe_shields >= 2 && !low_hp && foe_hp > 45;
    int32_t best_slot = -1;
    int32_t best_score = -1;
    int32_t total_bait = 0;
    int32_t total_nuke = 0;
    for (int i = 0; i < kFoePredictorCandidates; ++i) {
        const int32_t id = p.candidate_move_ids[i];
        if (!id) continue;
        const uint32_t bit = 1u << i;
        int32_t weight = p.prior_weights[i] > 0 ? p.prior_weights[i] : 500;
        const bool is_bait = (p.candidate_costs[i] > 0 && p.candidate_costs[i] <= 40) ||
                             (p.candidate_power[i] > 0 && p.candidate_power[i] < 70);
        if (p.ruled_out_mask & bit) weight = 0;
        if (p.seen_mask & bit) weight += 300;
        if (is_bait) {
            weight += bait_window ? 200 : -150;
            if (p.buff_activation_chance[i] > 0) weight += 50;
        } else {
            weight += (low_hp || shield_pressure) ? 250 : -50;
            if (low_hp) weight += 100;
        }
        if (weight < 0) weight = 0;
        if (is_bait) total_bait += weight;
        else total_nuke += weight;
        if (weight > best_score) {
            best_score = weight;
            best_slot = i;
        }
    }
    p.last_bait_weight = total_bait;
    p.last_nuke_weight = total_nuke;
    if (best_slot >= 0) {
        p.last_predicted_slot = best_slot;
        const bool is_bait =
            (p.candidate_costs[best_slot] > 0 && p.candidate_costs[best_slot] <= 40) ||
            (p.candidate_power[best_slot] > 0 && p.candidate_power[best_slot] < 70);
        p.last_role = is_bait ? kFoeRoleBait : kFoeRoleNuke;
    } else {
        p.last_predicted_slot = -1;
        p.last_role = kFoeRoleUnknown;
    }
}

void record_foe_prediction_result(FoeMovePredictor &p, int32_t observed_move_id) noexcept {
    if (!p.valid || observed_move_id <= 0) return;
    bool matched = false;
    for (int i = 0; i < kFoePredictorCandidates; ++i) {
        if (p.candidate_move_ids[i] != observed_move_id) continue;
        const uint32_t bit = 1u << i;
        p.seen_mask |= bit;
        p.ruled_out_mask &= ~bit;
        if (p.last_predicted_slot == i) matched = true;
        break;
    }
    if (p.last_predicted_slot < 0) return;
    if (matched) ++p.pred_hits;
    else ++p.pred_misses;
}

int32_t foe_predictor_bait_x100(const FoeMovePredictor &p) noexcept {
    if (!p.valid || p.last_role == kFoeRoleUnknown) return 100;
    return p.last_role == kFoeRoleBait ? 150 : 60;
}

void read_match_foe_predictor(FoeMovePredictor &out) noexcept {
    out = g_foe_predictor;
}

void reset_match_foe_predictor() noexcept {
    reset_foe_move_predictor(g_foe_predictor);
}

void reset_match_foe_predictor_candidates() noexcept {
    const int32_t hits = g_foe_predictor.pred_hits;
    const int32_t misses = g_foe_predictor.pred_misses;
    reset_foe_move_predictor(g_foe_predictor);
    g_foe_predictor.pred_hits = hits;
    g_foe_predictor.pred_misses = misses;
}

void read_match_ledger(MatchLedger &out) noexcept {
    out = g_match_ledger;
}

void reset_match_ledger() noexcept {
    g_match_ledger = MatchLedger{};
}

void note_match_ledger(int32_t turns, int32_t cmp_wins) noexcept {
    if (turns > 0) g_ledger_external_turns.store(turns, std::memory_order_release);
    if (cmp_wins > 0) g_ledger_external_cmp_wins.store(cmp_wins, std::memory_order_release);
    if (turns > g_match_ledger.turns) g_match_ledger.turns = turns;
    if (cmp_wins > g_match_ledger.cmp_wins) g_match_ledger.cmp_wins = cmp_wins;
}

// Copies the live POD predictor/trace stats into the persistent per-match ledger BEFORE
// the predictor is cleared by EndCombatBattle (0x96EB83C) / ExitState (0x96EBB60).
void finalize_match_ledger() noexcept {
    if (g_foe_predictor.pred_hits > g_match_ledger.pred_hits)
        g_match_ledger.pred_hits = g_foe_predictor.pred_hits;
    if (g_foe_predictor.pred_misses > g_match_ledger.pred_misses)
        g_match_ledger.pred_misses = g_foe_predictor.pred_misses;
    const int32_t party = g_trace_party_id.load(std::memory_order_acquire);
    if (party > 0) g_match_ledger.party_id = party;
    int32_t turns = g_trace_current_turn.load(std::memory_order_acquire);
    const int32_t ext_turns = g_ledger_external_turns.load(std::memory_order_acquire);
    if (ext_turns > turns) turns = ext_turns;
    if (turns > g_match_ledger.turns) g_match_ledger.turns = turns;
    const int32_t ext_cmp = g_ledger_external_cmp_wins.load(std::memory_order_acquire);
    if (ext_cmp > g_match_ledger.cmp_wins) g_match_ledger.cmp_wins = ext_cmp;
    if (g_match_ledger.valid) g_match_ledger.ended = 1;
}

bool register_lifecycle_reset_callback(LifecycleResetCallback cb) noexcept {
    if (!cb) return false;
    for (int i = 0; i < kMaxLifecycleCallbacks; ++i) {
        LifecycleResetCallback expected = nullptr;
        if (g_reset_callbacks[i].compare_exchange_strong(expected, cb,
                                                        std::memory_order_release)) {
            return true;
        }
    }
    return false;
}

void clear_lifecycle_reset_callbacks_for_test() noexcept {
    for (int i = 0; i < kMaxLifecycleCallbacks; ++i) {
        g_reset_callbacks[i].store(nullptr, std::memory_order_release);
    }
}

void dispatch_lifecycle_reset(LifecycleResetKind kind) noexcept {
    for (int i = 0; i < kMaxLifecycleCallbacks; ++i) {
        LifecycleResetCallback cb = g_reset_callbacks[i].load(std::memory_order_acquire);
        if (cb) cb(kind);
    }
}

void apply_observation_result(LifecycleEvent event, uintptr_t result, uint64_t now_ms) noexcept {
    if (event == kLifecycleVerifyEligibility) {
        g_trace_verify_eligibility.store(static_cast<int32_t>(result & 0xFFu),
                                         std::memory_order_relaxed);
        g_trace_verify_eligibility_ms.store(now_ms, std::memory_order_relaxed);
    } else if (event == kLifecycleGetFirstBrokenCondition) {
        g_trace_broken_condition.store(static_cast<int32_t>(result),
                                       std::memory_order_relaxed);
        g_trace_broken_condition_ms.store(now_ms, std::memory_order_relaxed);
    }
}

// ----- Lifecycle ---------------------------------------------------------------
void apply_lifecycle_event(CombatSnapshot &snap, LifecycleEvent event, void *instance,
                           uint64_t now_ms) noexcept {
    switch (event) {
        case kLifecycleEnterState: {
            const uint8_t armed = snap.hooks_armed;
            const uint32_t version = snap.game_version_code ? snap.game_version_code : kTargetVersionCode;
            const int32_t reward = snap.reward_status;
            snap = empty_snapshot();
            snap.hooks_armed = armed;
            snap.game_version_code = version;
            snap.reward_status = reward;
            snap.valid = 1;
            snap.in_battle = 1;
            snap.shield_modal_open = 0;
            snap.combat_instance = reinterpret_cast<uint64_t>(instance);
            snap.tick_ms = now_ms;
            g_trace_state_enter_ms.store(now_ms, std::memory_order_relaxed);
            g_trace_battle_state.store(1, std::memory_order_relaxed);
            g_trace_wait_opponent_since_ms.store(0, std::memory_order_release);
            g_trace_remaining_shields.store(-1, std::memory_order_relaxed);
            g_trace_current_shields.store(-1, std::memory_order_relaxed);
            g_trace_current_turn.store(0, std::memory_order_relaxed);
            g_trace_swap_available_turn.store(0, std::memory_order_relaxed);
            g_trace_party_id.store(0, std::memory_order_relaxed);
            g_match_ledger = MatchLedger{};
            g_match_ledger.valid = 1;
            g_ledger_external_turns.store(0, std::memory_order_release);
            g_ledger_external_cmp_wins.store(0, std::memory_order_release);
            reset_match_foe_predictor();
            dispatch_lifecycle_reset(kResetEnterState);
            return;
        }
        case kLifecycleCombatStart: {
            const uint8_t armed = snap.hooks_armed;
            const uint32_t version = snap.game_version_code ? snap.game_version_code : kTargetVersionCode;
            const int32_t reward = snap.reward_status;
            snap = empty_snapshot();
            snap.hooks_armed = armed;
            snap.game_version_code = version;
            snap.reward_status = reward;
            snap.valid = 1;
            snap.in_battle = 1;
            snap.shield_modal_open = 0;
            snap.combat_instance = reinterpret_cast<uint64_t>(instance);
            snap.tick_ms = now_ms;
            return;
        }
        case kLifecycleCombatSync:
        case kLifecycleVNextSync: {
            if (!snap.combat_instance && instance) {
                snap.combat_instance = reinterpret_cast<uint64_t>(instance);
            }
            snap.in_battle = 1;
            snap.valid = 1;
            snap.tick_ms = now_ms;
            return;
        }
        case kLifecycleCombatEnd: {
            snap.in_battle = 0;
            snap.shield_modal_open = 0;
            snap.valid = 1;
            snap.tick_ms = now_ms;
            g_trace_state_end_ms.store(now_ms, std::memory_order_relaxed);
            g_trace_battle_state.store(2, std::memory_order_relaxed);
            g_trace_wait_opponent_since_ms.store(0, std::memory_order_release);
            finalize_match_ledger();
            reset_match_foe_predictor();
            dispatch_lifecycle_reset(kResetEndCombatBattle);
            return;
        }
        case kLifecycleCombatExit: {
            // ExitState: reset in_battle and shield_modal_open and drop every actor tag so a
            // finished match cannot bleed energy/boosts into the next one.
            const uint8_t armed = snap.hooks_armed;
            const uint32_t version = snap.game_version_code ? snap.game_version_code : kTargetVersionCode;
            snap = empty_snapshot();
            snap.hooks_armed = armed;
            snap.game_version_code = version;
            snap.valid = 1;
            snap.in_battle = 0;
            snap.shield_modal_open = 0;
            snap.combat_instance = 0;
            snap.current_turn = 0;
            snap.actor_side = SIDE_UNKNOWN;
            snap.actor_side_resolved = 0;
            snap.tick_ms = now_ms;
            g_trace_state_exit_ms.store(now_ms, std::memory_order_relaxed);
            g_trace_battle_state.store(3, std::memory_order_relaxed);
            g_trace_wait_opponent_since_ms.store(0, std::memory_order_release);
            finalize_match_ledger();
            reset_match_foe_predictor();
            dispatch_lifecycle_reset(kResetExitState);
            return;
        }
        case kLifecycleSubmitCombatChallenge:
            g_trace_submit_hits.fetch_add(1, std::memory_order_relaxed);
            g_trace_submit_last_ms.store(now_ms, std::memory_order_relaxed);
            g_trace_wait_opponent_since_ms.store(0, std::memory_order_release);
            return;
        case kLifecycleWaitForOpponent: {
            uint64_t since = g_trace_wait_opponent_since_ms.load(std::memory_order_relaxed);
            if (!since || now_ms < since) {
                g_trace_wait_opponent_since_ms.store(now_ms, std::memory_order_release);
            }
            g_trace_wait_opponent_last_ms.store(now_ms, std::memory_order_relaxed);
            g_trace_wait_opponent_hits.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        case kLifecycleCompleteBattle:
            g_trace_complete_hits.fetch_add(1, std::memory_order_relaxed);
            g_trace_complete_last_ms.store(now_ms, std::memory_order_relaxed);
            g_trace_wait_opponent_since_ms.store(0, std::memory_order_release);
            return;
        case kLifecycleOpenChallenge:
            g_trace_open_challenge_hits.fetch_add(1, std::memory_order_relaxed);
            return;
        case kLifecycleShieldOpen: {
            snap.shield_modal_open = 1;
            snap.valid = 1;
            snap.tick_ms = now_ms;
            return;
        }
        case kLifecycleShieldDismiss: {
            snap.shield_modal_open = 0;
            snap.valid = 1;
            snap.tick_ms = now_ms;
            return;
        }
        case kLifecycleEnergyMaybeChanged: {
            if (snap.in_battle) {
                snap.valid = 1;
                snap.tick_ms = now_ms;
            }
            return;
        }
        default:
            return;
    }
}

void publish_combat_lifecycle(bool in_battle, bool shield_modal_open, void *instance,
                              uint64_t now_ms) noexcept {
    CombatSnapshot snap;
    if (!try_read_snapshot(snap)) snap = empty_snapshot();
    snap.in_battle = in_battle ? 1 : 0;
    snap.shield_modal_open = shield_modal_open ? 1 : 0;
    if (instance) snap.combat_instance = reinterpret_cast<uint64_t>(instance);
    snap.valid = 1;
    snap.tick_ms = now_ms;
    publish_snapshot(snap);
}

void publish_shield_modal(bool open, uint64_t now_ms) noexcept {
    CombatSnapshot snap;
    if (!try_read_snapshot(snap)) snap = empty_snapshot();
    snap.shield_modal_open = open ? 1 : 0;
    snap.valid = 1;
    snap.tick_ms = now_ms;
    publish_snapshot(snap);
}

void publish_actor_side(uint8_t side, const CombatSide &data) noexcept {
    if (!valid_side(side)) return;
    CombatSnapshot snap;
    if (!try_read_snapshot(snap)) snap = empty_snapshot();
    snap.sides[side] = data;
    snap.sides[side].side = side;
    snap.sides[side].present = 1;
    if (side == SIDE_PLAYER) {
        snap.actor_side = SIDE_PLAYER;
        snap.actor_side_resolved = 1;
    }
    snap.valid = 1;
    publish_snapshot(snap);
}

void clear_actor_sides() noexcept {
    CombatSnapshot snap;
    if (!try_read_snapshot(snap)) snap = empty_snapshot();
    for (int i = 0; i < kActorSideCount; ++i) {
        snap.sides[i] = CombatSide{};
        snap.sides[i].side = uint8_t(i);
    }
    snap.actor_side = SIDE_UNKNOWN;
    snap.actor_side_resolved = 0;
    publish_snapshot(snap);
}

// ----- Staleness ---------------------------------------------------------------
bool is_snapshot_stale(const CombatSnapshot &snap, uint64_t current_tick_ms,
                       uint64_t max_age_ms) noexcept {
    if (!snap.valid || snap.tick_ms == 0 || current_tick_ms == 0) return true;
    if (current_tick_ms < snap.tick_ms) return true;  // clock reset or future telemetry
    return current_tick_ms - snap.tick_ms > max_age_ms;
}

bool is_current_snapshot_stale(uint64_t current_tick_ms, uint64_t max_age_ms) noexcept {
    CombatSnapshot snap;
    if (!try_read_snapshot(snap)) return true;
    return is_snapshot_stale(snap, current_tick_ms, max_age_ms);
}

// ----- Actor side tagging ------------------------------------------------------
bool valid_side(uint8_t side) noexcept {
    return side == SIDE_PLAYER || side == SIDE_OPPONENT;
}

uint8_t side_of_actor(const CombatSnapshot &snap, uint64_t actor_id) noexcept {
    if (actor_id != 0) {
        for (int i = 1; i < kActorSideCount; ++i) {
            if (snap.sides[i].present && snap.sides[i].side == uint8_t(i) &&
                snap.sides[i].actor_id == actor_id) {
                return uint8_t(i);
            }
        }
        return SIDE_UNKNOWN;
    }
    const uint8_t local = static_cast<uint8_t>(snap.actor_side);
    return valid_side(local) ? local : static_cast<uint8_t>(SIDE_UNKNOWN);
}

bool can_issue_fast_action(const CombatSnapshot &snap, uint8_t side) noexcept {
    if (!snap.valid || !snap.in_battle || snap.shield_modal_open) return false;
    if (!valid_side(side)) return false;
    const CombatSide &actor = snap.sides[side];
    if (!actor.present || actor.side != side) return false;
    if (actor.active_fainted || actor.current_health <= 0) return false;
    return actor.can_issue_fast_action != 0;
}

bool player_can_issue_fast_action(const CombatSnapshot &snap) noexcept {
    // Only the player side entry is consulted; opponent energy/boosts are never read.
    return can_issue_fast_action(snap, SIDE_PLAYER);
}

bool can_auto_tap(const CombatSnapshot &snap, uint64_t now_ms, uint64_t max_age_ms) noexcept {
    if (is_snapshot_stale(snap, now_ms, max_age_ms)) return false;
    return player_can_issue_fast_action(snap);
}

// ----- Forced-switch / KO latch ------------------------------------------------
void clear_swap_latch(SwapLatch &latch) noexcept {
    std::memset(&latch, 0, sizeof(latch));
    latch.side = SIDE_UNKNOWN;
}

void update_swap_latch(SwapLatch &latch, const CombatSnapshot &snap, uint8_t side) noexcept {
    clear_swap_latch(latch);
    latch.side = valid_side(side) ? side : static_cast<uint8_t>(SIDE_UNKNOWN);
    latch.current_turn = snap.current_turn;
    if (!valid_side(side)) return;
    const CombatSide &actor = snap.sides[side];
    latch.swap_available_turn = actor.swap_available_turn;
    const bool present = actor.present && actor.side == side;
    latch.ko = (present && (actor.active_fainted || actor.current_health <= 0)) ? 1 : 0;
    const bool turn_gate = present && actor.swap_available_turn <= snap.current_turn;
    latch.forced = (latch.ko || turn_gate) ? 1 : 0;
    // Active-faint guard: a fainted active Pokemon is replaced by the game itself, so no
    // voluntary swap is issued against stale faint telemetry.
    latch.legal = (present && !latch.ko && turn_gate) ? 1 : 0;
}

bool forced_switch_pending(const SwapLatch &latch) noexcept {
    return latch.ko != 0 || latch.forced != 0;
}

bool latch_allows_auto_swap(const SwapLatch &latch, const CombatSnapshot &snap, uint64_t now_ms,
                            uint64_t max_age_ms) noexcept {
    if (!valid_side(latch.side) || latch.side != SIDE_PLAYER) return false;
    if (is_snapshot_stale(snap, now_ms, max_age_ms)) return false;
    if (!snap.in_battle || snap.shield_modal_open) return false;
    if (latch.ko) return false;
    const CombatSide &actor = snap.sides[SIDE_PLAYER];
    if (!actor.present || actor.side != SIDE_PLAYER) return false;
    if (actor.active_fainted || actor.current_health <= 0) return false;
    return actor.swap_available_turn <= snap.current_turn;
}

// ----- Post-match --------------------------------------------------------------
bool set_post_match_continue(bool enabled) noexcept {
    g_post_match_continue_pref.store(enabled, std::memory_order_release);
    return enabled;
}

bool get_post_match_continue() noexcept {
    return g_post_match_continue_pref.load(std::memory_order_acquire);
}

void set_reward_status(int reward_status) noexcept {
    if (reward_status < kRewardUnset || reward_status > kRewardsEligible) reward_status = kRewardUnset;
    g_reward_status.store(reward_status, std::memory_order_release);
}

int current_reward_status() noexcept {
    return g_reward_status.load(std::memory_order_acquire);
}

PostMatchDecision post_match_decision(int reward_status) noexcept {
    if (!get_post_match_continue()) return kPostMatchHalt;
    switch (reward_status) {
        case kRewardsGranted:
        case kNoRewards:
        case kRewardsEligible:
            return kPostMatchContinue;
        case kMaxRewardsReceived:
        case kPlayerBagFull:
            return kPostMatchBackoff;
        default:
            return kPostMatchHalt;
    }
}

bool can_auto_continue_post_match(int reward_status) noexcept {
    return post_match_decision(reward_status) == kPostMatchContinue;
}

bool can_auto_continue_post_match(const CombatSnapshot &snap) noexcept {
    return can_auto_continue_post_match(snap.reward_status);
}

bool read_rematch_proto(const void *combat_rematch_proto, RematchProtoView &out) noexcept {
    out = RematchProtoView{};
    if (!combat_rematch_proto) return false;
    const uint8_t *bytes = static_cast<const uint8_t *>(combat_rematch_proto);
    int32_t status = 0;
    uint64_t rematch = 0;
    std::memcpy(&status, bytes + kRematchProtoRewardStatus, sizeof(status));
    std::memcpy(&rematch, bytes + kRematchProtoCombatRematch, sizeof(rematch));
    out.present = 1;
    out.reward_status = status;
    out.reward_status_valid = (status >= kRewardUnset && status <= kRewardsEligible) ? 1 : 0;
    out.has_combat_rematch = rematch != 0 ? 1 : 0;
    return true;
}

bool read_actor_swap_available_turn(const void *battle_actor_state, int32_t &out) noexcept {
    if (!battle_actor_state) return false;
    int32_t turn = 0;
    std::memcpy(&turn, static_cast<const uint8_t *>(battle_actor_state) + off::BattleActorState::kSwapAvailableTurn,
                sizeof(turn));
    out = turn;
    return true;
}

bool read_actor_proto_swap_available_turn(const void *actor_proto, int32_t &out) noexcept {
    if (!actor_proto) return false;
    int32_t turn = 0;
    std::memcpy(&turn, static_cast<const uint8_t *>(actor_proto) + kProtoSwapAvailableTurn, sizeof(turn));
    out = turn;
    return true;
}

// ----- Hook registration -------------------------------------------------------
bool hooks_armed() noexcept {
    return g_hooks_armed.load(std::memory_order_acquire);
}

const HookReport &hook_report() noexcept {
    return g_report;
}

size_t hook_rva_count() noexcept {
    return kHookCount;
}

const uint64_t *hook_rvas() noexcept {
    return kHookRvas;
}

bool resolve_libil2cpp_mapping(uintptr_t &base, uintptr_t &end) noexcept {
    FILE *maps = std::fopen("/proc/self/maps", "re");
    if (!maps) return false;
    char line[512];
    uintptr_t lowest = UINTPTR_MAX;
    uintptr_t highest = 0;
    while (std::fgets(line, sizeof(line), maps)) {
        unsigned long long start = 0, finish = 0, offset = 0;
        char perms[8] = {};
        char dev[16] = {};
        unsigned long long inode = 0;
        char path[256] = {};
        const int fields = std::sscanf(line, "%llx-%llx %7s %llx %15s %llu %255[^\n]", &start, &finish,
                                       perms, &offset, dev, &inode, path);
        if (fields < 4 || finish <= start) continue;
        const char *name = path;
        while (*name == ' ' || *name == '\t') ++name;
        if (fields < 7 || !*name) continue;
        const char *slash = std::strrchr(name, '/');
        const char *base_name = slash ? slash + 1 : name;
        if (std::strcmp(base_name, "libil2cpp.so") != 0) continue;
        const uintptr_t s = static_cast<uintptr_t>(start);
        const uintptr_t e = static_cast<uintptr_t>(finish);
        if (s < lowest) lowest = s;
        if (e > highest) highest = e;
    }
    std::fclose(maps);
    if (lowest == UINTPTR_MAX || highest <= lowest) return false;
    base = lowest;
    end = highest;
    return true;
}

void validate_hook_table(uintptr_t base, uint64_t module_size, HookReport &report) noexcept {
    report.hook_count = kHookCount;
    report.armed_count = 0;
    report.out_of_range_count = 0;
    report.module_found = (base != 0 && module_size != 0) ? 1 : 0;
    for (uint8_t i = 0; i < kHookCount; ++i) {
        const uint64_t rva = kHookRvas[i];
        if (rva_in_module(rva, base, module_size)) continue;
        ++report.out_of_range_count;
        if (__android_log_print) {
            char line[192];
            std::snprintf(line, sizeof(line),
                          "SMART_BATTLE_GEN out of range hook=%s rva=0x%llx base=0x%llx size=%llu",
                          kHookNames[i], static_cast<unsigned long long>(rva),
                          static_cast<unsigned long long>(base),
                          static_cast<unsigned long long>(module_size));
            __android_log_print(5, kTag, "%s", line);
        }
    }
    report.hooks_armed = 0;
}

void install_hooks_once() noexcept {
    g_install_attempted.store(true, std::memory_order_release);
    HookReport report{};
    report.hook_count = kHookCount;
    uintptr_t base = 0, end = 0;
    if (!resolve_libil2cpp_mapping(base, end)) {
        g_report = report;
        log_warn("SMART_BATTLE_GEN mapping libil2cpp.so not found");
        return;
    }
    report.module_base = base;
    report.module_end = end;
    report.module_size = uint64_t(end - base);
    report.module_found = 1;
    validate_hook_table(base, report.module_size, report);
    if (!dobby_available()) {
        report.backend_available = 0;
        g_report = report;
        log_warn("SMART_BATTLE_GEN Dobby backend unavailable; hooks not armed");
        return;
    }
    report.backend_available = 1;
    int failed_rc = 0;
    for (uint8_t i = 0; i < kHookCount; ++i) {
        // Per-hook bounds gate: an out-of-range RVA is skipped, never allowed to abort
        // the remaining hooks (ExitState cleanup stays installable on its own).
        if (!rva_in_module(kHookRvas[i], base, report.module_size)) continue;
        void *original = nullptr;
        void *target = reinterpret_cast<void *>(base + kHookRvas[i]);
        const int rc = DobbyHook(target, kHookReplacements[i], &original);
        if (rc == 0 && original != nullptr) {
            g_originals[i] = original;
            ++report.armed_count;
            char line[224];
            std::snprintf(line, sizeof(line),
                          "SMART_BATTLE_GEN hook=DobbyHook name=%s rva=0x%llx rc=0 armed=1",
                          kHookNames[i], static_cast<unsigned long long>(kHookRvas[i]));
            log_info(line);
        } else {
            // Roll back a half-installed hook (rc == 0 but no trampoline) so the game
            // method keeps its original entry instead of entering a null trampoline.
            if (rc == 0 && original == nullptr) DobbyDestroy(target);
            if (failed_rc == 0) failed_rc = rc != 0 ? rc : -1;
            char line[256];
            std::snprintf(line, sizeof(line),
                          "SMART_BATTLE_GEN hook failed hook=DobbyHook name=%s rva=0x%llx rc=%d armed=0",
                          kHookNames[i], static_cast<unsigned long long>(kHookRvas[i]), rc);
            log_warn(line);
        }
    }
    report.hooks_armed = (report.armed_count == report.hook_count) ? 1 : 0;
    g_report = report;
    const bool armed = report.hooks_armed != 0;
    g_hooks_armed.store(armed, std::memory_order_release);
    // Reflect the armed gate in the snapshot readers observe.
    CombatSnapshot snap;
    if (!try_read_snapshot(snap)) snap = empty_snapshot();
    snap.hooks_armed = armed ? 1 : 0;
    publish_snapshot(snap);
    const int summary_rc = armed ? 0 : (failed_rc != 0 ? failed_rc : -1);
    char line[288];
    std::snprintf(line, sizeof(line),
                  "SMART_BATTLE_GEN mapping libil2cpp.so base=0x%llx end=0x%llx size=%llu",
                  static_cast<unsigned long long>(report.module_base),
                  static_cast<unsigned long long>(report.module_end),
                  static_cast<unsigned long long>(report.module_size));
    log_info(line);
    std::snprintf(line, sizeof(line),
                  "SMART_BATTLE_GEN hooks armed=%u total=%u outOfRange=%u rc=%d backend=dobby",
                  report.armed_count, report.hook_count, report.out_of_range_count, summary_rc);
    log_info(line);
}

bool register_dobby_hooks() noexcept {
    if (g_hooks_armed.load(std::memory_order_acquire)) return true;
    // Exactly one installer runs for a process; failed attempts stay failed until reset.
    std::call_once(g_init_once, []() noexcept { install_hooks_once(); });
    return g_hooks_armed.load(std::memory_order_acquire);
}

void unregister_hooks() noexcept {
    if (dobby_available()) {
        const uintptr_t base = g_report.module_base;
        if (base) {
            for (uint8_t i = 0; i < kHookCount; ++i) {
                if (!g_originals[i]) continue;
                DobbyDestroy(reinterpret_cast<void *>(base + kHookRvas[i]));
            }
        }
    }
    std::memset(g_originals, 0, sizeof(g_originals));
    g_hooks_armed.store(false, std::memory_order_release);
    std::memset(&g_report, 0, sizeof(g_report));
    g_install_attempted.store(false, std::memory_order_release);
    reset_init_once();
}

// ----- Owner-thread telemetry snapshot -----------------------------------------
namespace {

void fill_side_from_telemetry(CombatSnapshot &snap, uint8_t side, const pgr_gbl::Telemetry &t,
                              bool opponent) noexcept {
    CombatSide &s = snap.sides[side];
    s = CombatSide{};
    s.side = side;
    s.present = 1;
    s.current_turn = snap.current_turn;
    if (!opponent) {
        s.remaining_shields = t.remaining_shields >= 0 ? t.remaining_shields : t.shields;
        s.max_shields = -1;
        s.current_health = t.hp;
        s.max_health = t.max_hp;
        s.current_energy = t.energy;
        s.max_energy = -1;
        s.current_shields = t.current_shields >= 0 ? t.current_shields : t.shields;
        s.max_shields_pokemon = -1;
        s.species_id = t.active_dex;
        s.type[0] = t.active_type[0];
        s.type[1] = t.active_type[1];
        s.attack_stat = t.active_attack;
        s.defense_stat = t.active_defense;
        s.attack_boosts_to_broadcast = t.attack_boosts;
        s.attack_boost_watermark = t.boost_watermark;
        s.party_id = t.party_id;
        s.fast.id = t.active_fast_id;
        s.fast.type = t.active_fast_type;
        s.fast.power = t.active_fast_power;
        s.fast.energy_delta = t.active_fast_energy;
        s.fast.duration_ms = t.active_fast_ms;
        s.fast.duration_turns = t.active_fast_turns > 0
                                    ? t.active_fast_turns
                                    : (t.active_fast_ms > 0 ? (t.active_fast_ms + 250) / 500 : 0);
        s.fast.known = t.active_fast_type != 0 ? 1 : 0;
        for (int i = 0; i < 2; ++i) {
            s.charged[i].id = t.active_charge_id[i];
            s.charged[i].type = t.active_charge_type[i];
            s.charged[i].power = t.active_charge_power[i];
            s.charged[i].energy_delta = t.active_charge_energy[i];
            s.charged[i].duration_ms = t.active_charge_ms[i];
            s.charged[i].buff_mask = t.active_charge_buff[i];
            s.charged[i].buff_known = t.active_charge_buff[i] != 0 ? 1 : 0;
            s.charged[i].charged = 1;
            s.charged[i].known = t.active_charge_type[i] != 0 ? 1 : 0;
        }
        s.swap_available_turn = t.swap_available_turn > 0
                                    ? t.swap_available_turn
                                    : (snap.current_turn + (t.switch_timer_ms > 0 ? 1 : 0));
        // Player action gate reads only player fields; opponent values never enter here.
        s.can_issue_fast_action =
            (t.valid && t.combat_active && t.hp > 0 && !snap.shield_modal_open) ? 1 : 0;
    } else {
        // Opponent telemetry is tagged as the opponent side; actor ids stay 0 because the
        // read-only telemetry does not expose GameplayActor ids.
        s.remaining_shields = t.foe_shields;
        s.max_shields = -1;
        s.current_health = t.foe_hp;
        s.max_health = t.foe_max_hp;
        s.current_energy = t.foe_energy;
        s.max_energy = -1;
        s.current_shields = t.foe_shields;
        s.max_shields_pokemon = -1;
        s.species_id = t.foe_dex;
        s.type[0] = t.foe_type[0];
        s.type[1] = t.foe_type[1];
        // Read-only telemetry does not expose opponent stats; keep them unknown instead
        // of copying player stats across the side boundary.
        s.attack_stat = t.foe_attack > 0 ? double(t.foe_attack) : 0.0;
        s.defense_stat = 0.0;
        s.fast.id = t.foe_fast_id;
        s.fast.type = t.foe_fast_type;
        s.fast.power = t.foe_fast_power;
        s.fast.energy_delta = t.foe_fast_energy;
        s.fast.duration_ms = t.foe_fast_ms;
        s.fast.duration_turns = t.foe_fast_ms > 0 ? (t.foe_fast_ms + 250) / 500 : 0;
        s.fast.known = t.foe_fast_type != 0 ? 1 : 0;
        for (int i = 0; i < 2; ++i) {
            s.charged[i].id = t.foe_charge_id[i];
            s.charged[i].type = t.foe_charge_type[i];
            s.charged[i].power = t.foe_charge_power[i];
            s.charged[i].energy_delta = t.foe_charge_energy[i];
            s.charged[i].duration_ms = t.foe_charge_ms[i];
            s.charged[i].buff_mask = t.foe_charge_buff[i];
            s.charged[i].buff_known = t.foe_charge_buff[i] != 0 ? 1 : 0;
            s.charged[i].charged = 1;
            s.charged[i].known = t.foe_charge_type[i] != 0 ? 1 : 0;
        }
        s.swap_available_turn = snap.current_turn;
        s.can_issue_fast_action = 0;
    }
    s.active_fainted = (s.current_health <= 0) ? 1 : 0;
}

}  // namespace

void pgr_sbg_tick(uint64_t owner_tid, const PgrSharedMetadataOutput *metadata) noexcept {
    if (!owner_tid) return;
    (void)metadata;
    if (!g_install_attempted.load(std::memory_order_acquire)) register_dobby_hooks();
    const pgr_gbl::Telemetry t = pgr_gbl::last_telemetry();
    const uint64_t now = clock_ms();
    CombatSnapshot snap;
    if (!try_read_snapshot(snap)) snap = empty_snapshot();
    snap.hooks_armed = g_hooks_armed.load(std::memory_order_acquire) ? 1 : 0;
    snap.game_version_code = kTargetVersionCode;
    const bool hook_in_battle = snap.in_battle != 0;
    const bool live_combat = t.valid && t.combat_active;
    snap.in_battle = (hook_in_battle || live_combat) ? 1 : 0;
    if (!snap.in_battle) snap.shield_modal_open = 0;
    const CombatTrace trace = read_combat_trace();
    snap.input_blocked = (trace.input_blocked || (now && trace.input_blocked_until_ms > now)) ? 1 : 0;
    snap.fast_attack_disabled = trace.fast_attack_inputs_disabled;
    snap.suppress_fast_attack_charge = trace.suppress_fast_attack_on_charge;
    snap.swap_widget_ready = trace.swap_widget_ready;
    if (trace.party_id > 0) {
        snap.party_id = trace.party_id;
        g_match_ledger.party_id = trace.party_id;  // owner thread only
    }
    if (trace.current_turn > snap.current_turn) snap.current_turn = trace.current_turn;
    if (trace.current_turn > g_match_ledger.turns) g_match_ledger.turns = trace.current_turn;
    if (t.valid) {
        snap.valid = 1;
        snap.tick_ms = now;
        if (t.current_turn > 0) snap.current_turn = t.current_turn;
        if (t.current_turn > g_match_ledger.turns) g_match_ledger.turns = t.current_turn;
        fill_side_from_telemetry(snap, SIDE_PLAYER, t, false);
        fill_side_from_telemetry(snap, SIDE_OPPONENT, t, true);
        snap.actor_side = SIDE_PLAYER;
        snap.actor_side_resolved = 1;
        if (snap.in_battle) {
            observe_foe_energy_pod(g_foe_predictor, t.foe_energy, t.foe_fast_energy,
                                   t.foe_shields, t.foe_hp, t.hp);
        }
    } else if (snap.hooks_armed) {
        // Keep the watchdog fed while the lifecycle hooks are the only telemetry source.
        snap.valid = 1;
        snap.tick_ms = now;
    }
    publish_snapshot(snap);
}

// Internal C-linkage bridge for the Auto PvP cold reader (weakly bound there so focused
// host tests stay linkable). Reads the POD snapshot/trace/predictor without allocating
// and reports the rate-limited hook hit counters for diagnostics.
extern "C" bool pgraz_sbg_try_read_snapshot(void *out, int max_attempts) noexcept {
    if (!out) return false;
    return try_read_snapshot(*static_cast<CombatSnapshot *>(out), max_attempts);
}

extern "C" uint32_t pgraz_sbg_hook_hit_count(uint8_t index) noexcept {
    if (index >= kHookCount) return 0;
    return g_hook_hits[index].load(std::memory_order_acquire);
}

extern "C" bool pgraz_sbg_read_combat_trace(void *out, int size) noexcept {
    if (!out || size != static_cast<int>(sizeof(CombatTrace))) return false;
    const CombatTrace trace = read_combat_trace();
    std::memcpy(out, &trace, sizeof(trace));
    return true;
}

extern "C" bool pgraz_sbg_combat_state_stuck(uint64_t now_ms, int32_t *state_out) noexcept {
    int32_t state = 0;
    const bool stuck = is_combat_state_stuck(now_ms, state);
    if (state_out) *state_out = state;
    return stuck;
}

extern "C" void pgraz_sbg_clear_wait_opponent() noexcept {
    clear_wait_opponent_trace();
}

extern "C" bool pgraz_sbg_foe_predictor_read(void *out, int size) noexcept {
    if (!out || size != static_cast<int>(sizeof(FoeMovePredictor))) return false;
    std::memcpy(out, &g_foe_predictor, sizeof(g_foe_predictor));
    return true;
}

extern "C" void pgraz_sbg_foe_predictor_reset() noexcept {
    reset_match_foe_predictor();
}

extern "C" void pgraz_sbg_foe_predictor_reset_candidates() noexcept {
    reset_match_foe_predictor_candidates();
}

extern "C" bool pgraz_sbg_read_match_ledger(void *out, int size) noexcept {
    if (!out || size != static_cast<int>(sizeof(MatchLedger))) return false;
    const MatchLedger ledger = g_match_ledger;
    std::memcpy(out, &ledger, sizeof(ledger));
    return true;
}

extern "C" void pgraz_sbg_match_ledger_reset() noexcept {
    reset_match_ledger();
}

extern "C" void pgraz_sbg_match_ledger_note(int32_t turns, int32_t cmp_wins) noexcept {
    note_match_ledger(turns, cmp_wins);
}

extern "C" void pgraz_sbg_foe_predictor_observe(int32_t foe_energy, int32_t fast_energy,
                                               int32_t foe_shields, int32_t foe_hp,
                                               int32_t my_hp) noexcept {
    observe_foe_energy_pod(g_foe_predictor, foe_energy, fast_energy, foe_shields, foe_hp, my_hp);
}

extern "C" bool pgraz_sbg_foe_predictor_set_candidate(int slot, int32_t move_id, int32_t cost,
                                                      int32_t power, int32_t turns,
                                                      int32_t prior_weight) noexcept {
    return set_foe_move_candidate(g_foe_predictor, slot, move_id, cost, power, turns,
                                  prior_weight);
}

extern "C" int32_t pgraz_sbg_foe_predictor_bait_x100() noexcept {
    return foe_predictor_bait_x100(g_foe_predictor);
}

}  // namespace pgr_sbg
