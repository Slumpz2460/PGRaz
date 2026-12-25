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

constexpr const char *kTag = "pgraz_smart_battle";
constexpr uint8_t kHookCount = 8;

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
// Hook table and reports.
// ---------------------------------------------------------------------------
constexpr uint64_t kHookRvas[kHookCount] = {
    rva::CombatVNext::kStart,
    rva::CombatVNext::kSync,
    rva::CombatVNext::kEnd,
    rva::CombatVNext::kVNextSync,
    rva::CombatVNext::kExit,
    rva::ShieldModal::kOpen,
    rva::ShieldModal::kDismiss,
    rva::Visuals::kEnergyMaybeChanged,
};

const char *const kHookNames[kHookCount] = {
    "CombatVNext.Start",
    "CombatVNext.Sync",
    "CombatVNext.End",
    "CombatVNext.VNextSync",
    "CombatVNext.Exit",
    "ShieldModal.Open",
    "ShieldModal.Dismiss",
    "EnergyMaybeChanged",
};

std::atomic<bool> g_hooks_armed{false};
std::atomic<bool> g_install_attempted{false};
std::once_flag g_init_once;
void *g_originals[kHookCount] = {};
HookReport g_report{};
std::atomic<uint32_t> g_hook_hits[kHookCount]{};
std::atomic<uint32_t> g_hook_logged_hits[kHookCount]{};

// Rate-limited hit-count breadcrumbs for the lifecycle hooks that drive combat state:
// CombatVNext.Start (0), ShieldModal.Open (5) and EnergyMaybeChanged (7).
// Logs the first 3 hits and then every 25th hit; stays allocation-free and noexcept.
void record_hook_hit(int index) noexcept {
    if (index < 0 || index >= kHookCount) return;
    if (index != 0 && index != 5 && index != 7) return;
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

#define PGR_SBG_DEFINE_HOOK(fn_name, index_value, lifecycle_value)                       \
    uintptr_t fn_name(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3,           \
                      uintptr_t a4, uintptr_t a5, uintptr_t a6, uintptr_t a7,           \
                      double v0, double v1, double v2, double v3,                       \
                      double v4, double v5, double v6, double v7) noexcept {            \
        return call_and_record(index_value, a0, a1, a2, a3, a4, a5, a6, a7, v0, v1, v2, \
                               v3, v4, v5, v6, v7, lifecycle_value);                     \
    }

PGR_SBG_DEFINE_HOOK(hook_combat_start, 0, kLifecycleCombatStart)
PGR_SBG_DEFINE_HOOK(hook_combat_sync, 1, kLifecycleCombatSync)
PGR_SBG_DEFINE_HOOK(hook_combat_end, 2, kLifecycleCombatEnd)
PGR_SBG_DEFINE_HOOK(hook_combat_vnext_sync, 3, kLifecycleVNextSync)
PGR_SBG_DEFINE_HOOK(hook_combat_exit, 4, kLifecycleCombatExit)
PGR_SBG_DEFINE_HOOK(hook_shield_open, 5, kLifecycleShieldOpen)
PGR_SBG_DEFINE_HOOK(hook_shield_dismiss, 6, kLifecycleShieldDismiss)
PGR_SBG_DEFINE_HOOK(hook_energy_maybe_changed, 7, kLifecycleEnergyMaybeChanged)

#undef PGR_SBG_DEFINE_HOOK

void *const kHookReplacements[kHookCount] = {
    reinterpret_cast<void *>(&hook_combat_start),
    reinterpret_cast<void *>(&hook_combat_sync),
    reinterpret_cast<void *>(&hook_combat_end),
    reinterpret_cast<void *>(&hook_combat_vnext_sync),
    reinterpret_cast<void *>(&hook_combat_exit),
    reinterpret_cast<void *>(&hook_shield_open),
    reinterpret_cast<void *>(&hook_shield_dismiss),
    reinterpret_cast<void *>(&hook_energy_maybe_changed),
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
    g_reward_status.store(kRewardUnset, std::memory_order_release);
    g_post_match_continue_pref.store(false, std::memory_order_release);
}

// ----- Lifecycle ---------------------------------------------------------------
void apply_lifecycle_event(CombatSnapshot &snap, LifecycleEvent event, void *instance,
                           uint64_t now_ms) noexcept {
    switch (event) {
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
            return;
        }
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
        s.remaining_shields = t.shields;
        s.max_shields = -1;
        s.current_health = t.hp;
        s.max_health = t.max_hp;
        s.current_energy = t.energy;
        s.max_energy = -1;
        s.current_shields = t.shields;
        s.max_shields_pokemon = -1;
        s.species_id = t.active_dex;
        s.type[0] = t.active_type[0];
        s.type[1] = t.active_type[1];
        s.attack_stat = t.active_attack;
        s.defense_stat = t.active_defense;
        s.fast.type = t.active_fast_type;
        s.fast.power = t.active_fast_power;
        s.fast.energy_delta = t.active_fast_energy;
        s.fast.duration_ms = t.active_fast_ms;
        s.fast.known = t.active_fast_type != 0 ? 1 : 0;
        for (int i = 0; i < 2; ++i) {
            s.charged[i].type = t.active_charge_type[i];
            s.charged[i].power = t.active_charge_power[i];
            s.charged[i].energy_delta = t.active_charge_energy[i];
            s.charged[i].duration_ms = t.active_charge_ms[i];
            s.charged[i].charged = 1;
            s.charged[i].known = t.active_charge_type[i] != 0 ? 1 : 0;
        }
        s.swap_available_turn = snap.current_turn + (t.switch_timer_ms > 0 ? 1 : 0);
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
        s.attack_stat = 0.0;
        s.defense_stat = 0.0;
        s.fast.type = t.foe_fast_type;
        s.fast.power = t.foe_fast_power;
        s.fast.energy_delta = t.foe_fast_energy;
        s.fast.duration_ms = t.foe_fast_ms;
        s.fast.known = t.foe_fast_type != 0 ? 1 : 0;
        for (int i = 0; i < 2; ++i) {
            s.charged[i].type = t.foe_charge_type[i];
            s.charged[i].power = t.foe_charge_power[i];
            s.charged[i].energy_delta = t.foe_charge_energy[i];
            s.charged[i].duration_ms = t.foe_charge_ms[i];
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
    if (t.valid) {
        snap.valid = 1;
        snap.tick_ms = now;
        fill_side_from_telemetry(snap, SIDE_PLAYER, t, false);
        fill_side_from_telemetry(snap, SIDE_OPPONENT, t, true);
        snap.actor_side = SIDE_PLAYER;
        snap.actor_side_resolved = 1;
    } else if (snap.hooks_armed) {
        // Keep the watchdog fed while the lifecycle hooks are the only telemetry source.
        snap.valid = 1;
        snap.tick_ms = now;
    }
    publish_snapshot(snap);
}

// Internal C-linkage bridge for the Auto PvP cold reader (weakly bound there so focused
// host tests stay linkable). Reads the POD snapshot without allocating and reports the
// rate-limited hook hit counters for diagnostics.
extern "C" bool pgraz_sbg_try_read_snapshot(void *out, int max_attempts) noexcept {
    if (!out) return false;
    return try_read_snapshot(*static_cast<CombatSnapshot *>(out), max_attempts);
}

extern "C" uint32_t pgraz_sbg_hook_hit_count(uint8_t index) noexcept {
    if (index >= kHookCount) return 0;
    return g_hook_hits[index].load(std::memory_order_acquire);
}

}  // namespace pgr_sbg
