#include "gbl_autopvp.h"

#include "combat_host.h"
#include "gbl_combat_policy.h"
#include "gbl_league.h"
#include "gbl_predict.h"
#include "gbl_switch.h"
#include "battle_tactics.h"
#include "safe_text.h"
#include "runtime_bootstrap.h"
#include "runtime_metadata.h"
#include "scene_cache.h"
#include "shared_metadata.h"
#include "smart_battle.h"
#include "smart_battle_gen/smart_battle.hpp"
#include "smart_battle_gen/pvp_team_picker_cold.hpp"
#include "pvp_rank.h"
#include "pokemon_dump.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <exception>
#include <map>
#include <mutex>
#include <string>
#include <time.h>
#include <type_traits>
#include <utility>
#include <vector>

// Optional runtime symbols keep the focused host tests linkable without the full game core.
extern "C" const void *pgrazor_runtime_bootstrap_api(uint32_t) __attribute__((weak));
extern "C" const void *pgrazor_runtime_metadata_api(uint32_t) __attribute__((weak));

// Weak reference keeps focused host tests linkable without liblog. The game
// core links liblog, so the production symbol resolves normally.
extern "C" int __android_log_print(int, const char *, const char *, ...)
    __attribute__((weak, format(printf, 3, 4)));

// Optional strong symbol supplied by batch_gbl.cpp. The weak reference keeps this
// translation unit usable in focused host tests without the full batch engine.
extern "C" void pgr_gbl_report_match_end(int result) __attribute__((weak));

// Weak Dobby CombatSnapshot bridge supplied by smart_battle_gen/smart_battle.cpp.
// Focused host tests that compile gbl_autopvp.cpp without smart_battle_gen leave it null.
extern "C" bool pgraz_sbg_try_read_snapshot(void *, int) __attribute__((weak));
extern "C" uint32_t pgraz_sbg_hook_hit_count(uint8_t) __attribute__((weak));
extern "C" bool pgraz_sbg_read_combat_trace(void *, int) __attribute__((weak));
extern "C" bool pgraz_sbg_combat_state_stuck(uint64_t, int32_t *) __attribute__((weak));
extern "C" void pgraz_sbg_clear_wait_opponent() __attribute__((weak));
extern "C" bool pgraz_sbg_foe_predictor_read(void *, int) __attribute__((weak));
extern "C" void pgraz_sbg_foe_predictor_reset() __attribute__((weak));
extern "C" void pgraz_sbg_foe_predictor_reset_candidates() __attribute__((weak));
extern "C" bool pgraz_sbg_read_match_ledger(void *, int) __attribute__((weak));
extern "C" void pgraz_sbg_match_ledger_reset() __attribute__((weak));
extern "C" void pgraz_sbg_match_ledger_note(int32_t, int32_t) __attribute__((weak));
extern "C" void pgraz_sbg_foe_predictor_observe(int32_t, int32_t, int32_t, int32_t, int32_t)
    __attribute__((weak));
extern "C" bool pgraz_sbg_foe_predictor_set_candidate(int, int32_t, int32_t, int32_t, int32_t, int32_t)
    __attribute__((weak));
extern "C" int32_t pgraz_sbg_foe_predictor_bait_x100() __attribute__((weak));

// Weak Smart Battle Gen post-match gate (strong definitions in smart_battle_gen).
namespace pgr_sbg {
bool get_post_match_continue() noexcept __attribute__((weak));
PostMatchDecision post_match_decision(int) noexcept __attribute__((weak));
int current_reward_status() noexcept __attribute__((weak));
}  // namespace pgr_sbg

namespace pgr_gbl {
namespace {

using namespace pgr_shared_meta;

constexpr uint64_t kTickMinMs = 100;
constexpr uint64_t kTapCooldownMs = 240;
constexpr uint64_t kChargeCooldownMs = 900;
constexpr uint64_t kChargeAttemptCooldownMs = 1500;  // dailies.cpp: re-check/pause window after a charged press
constexpr uint64_t kChargeRecheckMs = 1500;
constexpr uint64_t kFastTapPauseMs = 5000;
constexpr uint64_t kShieldCooldownMs = 1600;
constexpr uint64_t kQuitFirstDelayMs = 450;
constexpr uint64_t kQuitRetryMinMs = 1800;
constexpr uint64_t kQuitRetryMaxMs = 8000;
constexpr uint64_t kClaimCooldownMs = 900;
constexpr uint64_t kEndGraceMs = 3500;
constexpr uint64_t kPartyStateGraceMs = 3000;
constexpr uint64_t kPartyClickRetryWindowMs = 8000;
// Re-run party ranking after a non-transient pause once the box/state may have refreshed.
constexpr uint64_t kPartyRankRetryMs = 1500;
// Clear a stale input_blocked latch when a fresh Dobby snapshot is in battle with no modal.
constexpr uint64_t kInputBlockedGraceMs = 1200;
// AUTO (rotation) with all discovered league panels locked/disabled: retry bounded scrolls,
// then navigate back to the Battle hub / VsSeeker instead of spinning on league_no_panels.
constexpr int kLeagueNoPanelsHubAfter = 2;
constexpr uint64_t kLeagueNoPanelsMinGapMs = 1000;
constexpr uint64_t kLeagueHubBackholdMs = 900;
constexpr uint64_t kWatchdogMs = 180000;
constexpr uint64_t kGuardHeartbeatMs = 15000;
constexpr uint64_t kTickThrottleLogMs = 5000;
constexpr uint64_t kUiActionMs = 650;
constexpr uint64_t kChargeSwitchLockMs = 2000;
// GBL switch timer is 45 seconds after a switch. A live timer from the game overrides this lock
// when it is available; fainted forced switches and 0-turn post-charge windows bypass it.
constexpr uint64_t kSwitchCooldownMs = 45000;
constexpr uint64_t kDecisionLogMs = 800;
constexpr uint64_t kSwapOpenGiveUpMs = 4500;
constexpr uint64_t kSwapRetryMs = 350;
constexpr uint64_t kSwapFailBackoffMs = 4000;
constexpr uint64_t kBankedSwapTtlMs = 10000;
// Post-charge/banked swap commit verification: retry a bounded number of times while the
// active Pokemon has not changed, then stop and keep the banked swap for the next legal window.
constexpr uint64_t kSwapCommitVerifyMs = 2000;
constexpr int kSwapCommitMaxAttempts = 3;
static_assert(kChargeSwitchLockMs == pgr_gbl_switch::kChargeSwitchLockMs,
              "charge switch lock must match gbl_switch Policy");
static_assert(kSwitchCooldownMs == pgr_gbl_switch::kSwitchCooldownMs,
              "switch cooldown must match gbl_switch Policy");

// Shared charged-press timing predicates (dailies.cpp parity). A charged press
// arms charge_ms; the 1500 ms re-check waits for energy to be spent, and the
// 5000 ms fast-tap pause only suppresses fast taps (never charged/shield actions).
inline bool charge_recheck_due_ms(uint64_t charge_ms, uint64_t now) noexcept {
    return charge_ms != 0 && now >= charge_ms && now - charge_ms >= kChargeRecheckMs;
}
inline bool charge_recheck_wait_ms(uint64_t charge_ms, uint64_t now) noexcept {
    return charge_ms != 0 && now >= charge_ms && now - charge_ms < kChargeRecheckMs;
}
inline bool fast_tap_paused_ms(uint64_t charge_ms, uint64_t now) noexcept {
    return charge_ms != 0 && now >= charge_ms && now - charge_ms < kFastTapPauseMs;
}
// League hub back recovery: bounded exponential backoff, latch reset/re-query, then a long pause.
constexpr int kLeagueHubRecoverAfter = 3;
constexpr int kLeagueHubMaxRecoveries = 2;
constexpr uint64_t kLeagueHubBackoffMaxMs = 12000;
constexpr uint64_t kLeagueHubPausedBackoffMs = 30000;
constexpr int kPartySlotCount = 5;
// Short gate after a scene-changing click while Unity loads the black screen.
constexpr uint64_t kSceneTransitionCooldownMs = 900;
// Grace hold for transient battle-state gaps (switch/charge/KO frames) before telemetry
// is treated as invalid, so the MatchupCard never flickers or wipes valid data.
constexpr uint64_t kTelemetryHoldMs = 1500;
// Configurable overfarm energy cap aligned to fast-move EnergyDelta (+0x2C).
constexpr int kOverfarmCapEnergy = 80;
// Pre-queue gate backoff bounds before SubmitCombatChallengePokemon (0xABD4320).
constexpr uint64_t kPreQueueBackoffBaseMs = 800;
constexpr uint64_t kPreQueueBackoffMaxMs = 8000;
// Rate limit for repeated STAY/wait decision lines.
constexpr uint64_t kStayLogMs = 2500;

uint64_t clock_ms() {
    timespec t{};
    if (clock_gettime(CLOCK_BOOTTIME, &t) != 0) {
        if (clock_gettime(CLOCK_MONOTONIC, &t) != 0) return 0;
    }
    return uint64_t(t.tv_sec) * 1000 + uint64_t(t.tv_nsec) / 1000000;
}

struct MatchState {
    bool active = false;
    bool ended = false;
    bool reported = false;
    bool watchdog_quit = false;
    uint64_t started = 0;
    uint64_t last_combat = 0;
    uint64_t last_tick = 0;
    uint64_t last_tap = 0;
    uint64_t last_charge = 0;
    uint64_t charge_ms = 0;       // last charged-move press (dailies.cpp charge_ms)
    bool charge_check = false;    // 1500 ms re-check of the pressed display (dailies.cpp charge_check)
    uint64_t last_shield = 0;
    uint64_t last_switch = 0;
    uint64_t last_quit = 0;
    uint64_t last_claim = 0;
    int last_incoming = 0;
    int quit_attempts = 0;
    bool swap_pending = false;
    uint64_t swap_target = 0;
    int swap_slot = -1;
    uint64_t swap_since = 0;
    uint64_t swap_next = 0;
    uint64_t swap_fail_until = 0;  // short back-off after a swap UI timeout (never the 45s timer)
    // Monotonic deadline for the 0-turn post-charge swap window (0 when closed).
    uint64_t post_charge_window_until = 0;
    // Banked voluntary swap: decided during cooldown, executed at the next legal window.
    bool banked_swap = false;
    int banked_slot = -1;
    uint64_t banked_target = 0;
    uint64_t banked_since = 0;
    // Swap commit verification: a dispatch returned ok but telemetry has not yet shown the
    // active Pokemon change. Bounded retries continue while banked=1 and active is unchanged.
    bool swap_verify = false;
    bool swap_verify_voluntary = false;
    bool swap_voluntary = false;
    uint64_t swap_verify_target = 0;
    int swap_verify_slot = -1;
    uint64_t swap_verify_since = 0;
    uint64_t swap_verify_next = 0;
    int swap_verify_attempts = 0;
    int swap_verify_prev_dex = 0;
    // Read-only active identity/timer tracking across swaps and KOs.
    int last_active_dex = 0;
    bool game_timer_seen = false;
    // Outgoing-slot-only stat-stage banked state (never wiped on the incoming slot).
    int active_slot = -1;
    int atk_stage[kPartySlotCount] = {0};
    int def_stage[kPartySlotCount] = {0};
    pgr_tactics::MoveTracker foe_moves;  // read-only foe fast-move count / catch hint
    pgr_gbl_predict::MatchPredictor predictor;  // fixed-size zero-allocation prediction state
    // Compact match telemetry counters for the ONE match-end summary line.
    int turns = 0;
    int swaps_ok = 0;
    int swaps_blocked = 0;
    int cmp_wins = 0;
    int shields_spent = 0;
    int shields_start = 0;       // max shield count observed for this match
    int last_turn_seen = 0;
    bool summary_logged = false;
    // Set after QUIT_MATCH is dispatched or battle_over/EndCombatBattle ends the match:
    // stop op=Switch/STAY/Decision logging ticks while the post-match screen settles.
    bool post_match_silence = false;
    const char *last_swap_block = "";
    uint64_t last_swap_block_ms = 0;
    // POD foe predictor snapshot for this frame (read from smart_battle_gen).
    int pod_role = 0;
    int pod_bait_x100 = 100;
    int pod_candidate_dex = 0;
};

// Clears atk_stage/def_stage strictly on the outgoing party slot during a swap. The
// incoming slot may carry a banked stage state, which must survive the swap untouched.
void reset_outgoing_stat_stages_locked(MatchState &m, int outgoing_slot, int incoming_slot) noexcept {
    if (outgoing_slot < 0 || outgoing_slot >= kPartySlotCount) return;
    if (outgoing_slot == incoming_slot) return;
    m.atk_stage[outgoing_slot] = 0;
    m.def_stage[outgoing_slot] = 0;
}

// True when live telemetry proves the active Pokemon changed after a swap dispatch.
bool swap_commit_changed(const Telemetry &t, int prev_dex) noexcept {
    return t.valid && t.active_dex > 0 && prev_dex > 0 && t.active_dex != prev_dex;
}

// Keeps the local 45s switch lock aligned with the authoritative game switchTimerMs.
// When the timer is exposed, it fully replaces the local lock; when it later reads 0,
// the local lock is cleared instead of staying stale.
void sync_authoritative_switch_timer_locked(MatchState &m, const Telemetry &t, uint64_t now) noexcept {
    if (!t.valid) return;
    if (t.switch_timer_ms > 0) {
        uint64_t timer = uint64_t(t.switch_timer_ms);
        if (timer > kSwitchCooldownMs) timer = kSwitchCooldownMs;
        const uint64_t elapsed = kSwitchCooldownMs - timer;
        m.last_switch = now >= elapsed ? now - elapsed : 0;
        m.game_timer_seen = true;
    } else if (m.game_timer_seen) {
        m.game_timer_seen = false;
        m.last_switch = 0;
    }
}

// Verifies swap commits and reconciles stale local timers across swaps/KOs. Zero allocation,
// noexcept. Called on every live combat tick with a valid telemetry frame.
void reconcile_swap_state_locked(MatchState &m, const Telemetry &t, uint64_t now,
                                 bool &committed_now) noexcept {
    committed_now = false;
    if (!t.valid) return;
    sync_authoritative_switch_timer_locked(m, t, now);
    const int cur_dex = t.active_dex;
    const bool dex_changed = cur_dex > 0 && m.last_active_dex > 0 && cur_dex != m.last_active_dex;
    if (m.swap_verify && swap_commit_changed(t, m.swap_verify_prev_dex)) {
        committed_now = true;
        const bool voluntary = m.swap_verify_voluntary;
        const int incoming_slot = m.swap_verify_slot;
        m.swap_verify = false;
        m.swap_verify_voluntary = false;
        m.swap_verify_attempts = 0;
        m.swap_verify_next = 0;
        m.swap_verify_since = 0;
        m.swap_verify_target = 0;
        m.swap_verify_slot = -1;
        m.swap_pending = false;
        m.swap_target = 0;
        m.swap_slot = -1;
        m.swap_since = 0;
        m.swap_next = 0;
        m.swap_fail_until = 0;
        m.swap_voluntary = false;
        m.banked_swap = false;
        m.banked_slot = -1;
        m.banked_target = 0;
        m.banked_since = 0;
        m.post_charge_window_until = 0;
        // Reset atk_stage/def_stage strictly on the outgoing slot; never wipe
        // the incoming slot's banked stage state.
        reset_outgoing_stat_stages_locked(m, m.active_slot, incoming_slot);
        if (incoming_slot >= 0 && incoming_slot < kPartySlotCount) m.active_slot = incoming_slot;
        if (voluntary) {
            m.last_switch = now;
        } else {
            // Forced-KO replacement does not arm a local 45s switch timer.
            m.last_switch = 0;
            m.game_timer_seen = false;
        }
    } else if (m.swap_verify) {
        const bool expired = m.swap_verify_since && now >= m.swap_verify_since &&
                             now - m.swap_verify_since >= kSwapCommitVerifyMs;
        if (expired || m.swap_verify_attempts >= kSwapCommitMaxAttempts) {
            // Bounded retry budget spent: stop dispatching and back off. The banked swap
            // (if any) stays for the next legal window until its TTL expires.
            m.swap_verify = false;
            m.swap_verify_voluntary = false;
            m.swap_verify_attempts = 0;
            m.swap_verify_next = 0;
            m.swap_verify_since = 0;
            m.swap_verify_target = 0;
            m.swap_verify_slot = -1;
            m.swap_voluntary = false;
            m.swap_fail_until = now + kSwapFailBackoffMs;
            m.post_charge_window_until = 0;
        }
    }
    if (dex_changed && !committed_now) {
        // Active changed outside a verified swap (KO/forced replacement): drop stale
        // local switch/charge timers; authoritative telemetry still overrides next tick.
        m.last_switch = 0;
        m.game_timer_seen = false;
        m.post_charge_window_until = 0;
        m.last_charge = 0;
        m.charge_ms = 0;
        m.charge_check = false;
    }
    if (cur_dex > 0) m.last_active_dex = cur_dex;
}

// Reconciles the two shield sources (BattleActorState.get_RemainingCombatShields 0x964F350
// and BattlePokemonState.CurrentShields +0x6C) with the per-match shields_spent ledger.
// The max observed count at match start minus shields_spent is the remaining count, so a
// stale 0 from one source cannot make ShieldEV log shields=0 while MatchEnd reports
// shields_spent>0 (or vice versa). Zero allocation, owner thread only.
void reconcile_shields_locked(Telemetry &t, MatchState &m) noexcept {
    if (!t.valid) return;
    int observed = -1;
    if (t.remaining_shields >= 0) observed = t.remaining_shields;
    if (t.current_shields >= 0 && (observed < 0 || t.current_shields > observed))
        observed = t.current_shields;
    if (t.shields >= 0 && (observed < 0 || t.shields > observed)) observed = t.shields;
    if (observed > m.shields_start) m.shields_start = observed;
    int effective = observed;
    if (m.shields_start > 0) {
        if (m.shields_spent < 0) m.shields_spent = 0;
        if (m.shields_spent > m.shields_start) m.shields_spent = m.shields_start;
        if (m.shields_spent > 0) {
            // The per-match spend ledger gives the remaining count, so a stale 0 or
            // stale high count from one shield source cannot contradict MatchEnd.
            effective = m.shields_start - m.shields_spent;
        } else if (effective < 0) {
            effective = m.shields_start;
        }
    } else if (effective < 0) {
        return;
    }
    t.shields = effective;
    t.remaining_shields = effective;
    t.current_shields = effective;
}

std::mutex g_mu;
Mode g_mode = Mode::OFF;
uint64_t g_token = 0;
bool g_scheduled_win = true;
bool g_shield_policy = true;
ActionCallback g_callback = nullptr;
void *g_callback_user = nullptr;
MatchState g_match{};
Telemetry g_last_telemetry{};
std::atomic<uint64_t> g_last_valid_telemetry_ms{0};
std::atomic<bool> g_busy{false};
std::atomic<bool> g_in_callback{false};
// Latched after a match ends until no combat signal remains or a new EnterState fires,
// so lingering results-screen combat flags cannot re-latch a fake match and log STAY loops.
std::atomic<bool> g_post_match_hold{false};
uint64_t g_post_match_hold_enter_ms = 0;
std::vector<std::pair<Action, uint64_t>> g_matches_ended;
std::string g_last_guard;
uint64_t g_last_guard_ms = 0;
uint64_t g_last_tick_guard_ms = 0;
std::map<std::string, uint64_t> g_guard_seen_ms;
std::string g_league_summary;
std::string g_league_json;
std::string g_last_league_log;
pgr_gbl_league::LeagueInfo g_active_league;
bool g_active_league_valid = false;
pgr_gbl_league::LeagueTab g_league_tab = pgr_gbl_league::LeagueTab::AUTO;
pgr_gbl_league::TeamPrefs g_team_prefs;
int g_league_scroll_attempts = 0;
uint64_t g_league_scroll_ms = 0;
int g_league_no_panels_streak = 0;
uint64_t g_league_no_panels_ms = 0;
std::string g_league_pause_reason;
std::string g_matchup_last_log;
const void *g_party_widget = nullptr;
int64_t g_party_league_id = 0;
uint64_t g_party_rank_ms = 0;
uint64_t g_party_last_seen_ms = 0;
bool g_party_rank_done = false;
bool g_party_paused = false;
uint64_t g_party_pause_ms = 0;
std::string g_party_pause_reason;
// Pre-queue validation gate state with capped backoff.
int g_prequeue_fail_attempts = 0;
uint64_t g_prequeue_backoff_until = 0;
uint64_t g_stay_log_ms = 0;
char g_stay_log_key[96] = {};
// Cold-path TeamSelect candidate sync cache (never touched from hooks).
std::map<uint64_t, pgr_sbg::TeamPickerCandidateCache> g_party_picker_cache;
const PgrSharedMetadataOutput *g_metadata = nullptr;
int g_last_charge_skip_energy = -1;
std::string g_switch_log_key;
uint64_t g_switch_log_ms = 0;
// vNext GUI / CombatStateV2 availability signals used to quarantine speculative catch-swaps.
std::atomic<bool> g_vnext_gui_missing{false};
std::atomic<bool> g_combat_state_v2_available{true};
// vNext fast gesture disabled: the gesture guard blocks fast taps, but read-only telemetry
// and switch-gate diagnostics continue to run.
std::atomic<bool> g_gesture_disabled{false};
// Stale input_blocked grace timer + rate-limited clear counter.
std::atomic<uint64_t> g_input_blocked_since_ms{0};
std::atomic<uint32_t> g_input_blocked_cleared_count{0};
// Reader-source flags for CombatStateV2 / ICombatChallengeService logs.
enum : unsigned { kReaderVnext = 1u, kReaderDobby = 2u };
std::atomic<unsigned> g_combat_reader_flags{0};
std::atomic<unsigned> g_challenge_reader_flags{0};

// Observed opponent moves, latched only from real telemetry (never from display fallbacks).
// Keyed by opponent slot + species dex and deduped by move type; cleared on stop/new session
// and when a new match starts so stale opponents cannot leak across matches.
struct FoeMoveObs {
    int type = 0;
    int power = 0;
    int energy = 0;
};
struct FoeObservedMoves {
    bool used = false;
    int slot = 0;
    int dex = 0;
    FoeMoveObs fast;
    FoeMoveObs charged[2];
    int charge_count = 0;
};
constexpr int kFoeObservedMax = 8;
FoeObservedMoves g_foe_observed[kFoeObservedMax];

void clear_observed_foe_moves_locked() {
    for (int i = 0; i < kFoeObservedMax; ++i) g_foe_observed[i] = FoeObservedMoves{};
}

FoeObservedMoves *find_observed_foe_locked(int slot, int dex, bool create) {
    FoeObservedMoves *free_entry = nullptr;
    for (int i = 0; i < kFoeObservedMax; ++i) {
        FoeObservedMoves &e = g_foe_observed[i];
        if (e.used && e.slot == slot && e.dex == dex) return &e;
        if (!e.used && !free_entry) free_entry = &e;
    }
    if (!create || !free_entry) return nullptr;
    *free_entry = FoeObservedMoves{};
    free_entry->used = true;
    free_entry->slot = slot;
    free_entry->dex = dex;
    return free_entry;
}

void observe_foe_moves_locked(const Telemetry &t, int slot = 0) {
    if (!t.valid) return;
    FoeObservedMoves *e = find_observed_foe_locked(slot, t.foe_dex, true);
    if (!e) return;
    auto valid_type = [](int type) { return type >= 1 && type <= 18; };
    if (valid_type(t.foe_fast_type) && e->fast.type == 0) {
        e->fast.type = t.foe_fast_type;
        e->fast.power = t.foe_fast_power;
        e->fast.energy = t.foe_fast_energy;
    }
    auto add_charge = [&](int type, int power, int energy) {
        if (!valid_type(type)) return;
        for (int i = 0; i < e->charge_count; ++i) {
            if (e->charged[i].type == type) {
                if (e->charged[i].power <= 0 && power > 0) e->charged[i].power = power;
                if (e->charged[i].energy <= 0 && energy > 0) e->charged[i].energy = energy;
                return;
            }
        }
        if (e->charge_count < 2) {
            e->charged[e->charge_count++] = FoeMoveObs{type, power, energy};
        }
    };
    for (int i = 0; i < 2; ++i) {
        add_charge(t.foe_charge_type[i], t.foe_charge_power[i], t.foe_charge_energy[i]);
    }
}

const char *mode_name(Mode mode) {
    switch (mode) {
        case Mode::AUTO_WIN: return "AUTO_WIN";
        case Mode::AUTO_LOSS: return "AUTO_LOSS";
        case Mode::SCHEDULED: return "SCHEDULED";
        default: return "OFF";
    }
}

unsigned busy_flags_locked() {
    unsigned flags = 0;
    if (g_busy.load(std::memory_order_acquire)) flags |= 1u;
    if (g_in_callback.load(std::memory_order_acquire)) flags |= 2u;
    if (g_match.active) flags |= 4u;
    if (g_match.ended) flags |= 8u;
    if (g_mode != Mode::OFF) flags |= 16u;
    if (g_token != 0) flags |= 32u;
    return flags;
}

const char *combat_reader_label(unsigned flags) noexcept {
    switch (flags) {
        case kReaderVnext | kReaderDobby: return "dobby+vnext";
        case kReaderDobby: return "dobby";
        case kReaderVnext: return "vnext";
        default: return "n/a";
    }
}

const char *combat_state_reader_label_cstr() noexcept {
    return combat_reader_label(g_combat_reader_flags.load(std::memory_order_acquire));
}

const char *challenge_service_reader_label_cstr() noexcept {
    return combat_reader_label(g_challenge_reader_flags.load(std::memory_order_acquire));
}

// Converts a Dobby CombatSnapshot into the Telemetry shape used by decisions when the
// live VNext GUI reader is missing/disabled. Cold-path only (allocates nothing itself).
Telemetry telemetry_from_dobby_snapshot(const pgr_sbg::CombatSnapshot &snap) noexcept {
    Telemetry t;
    const pgr_sbg::CombatSide *me = snap.sides[pgr_sbg::SIDE_PLAYER].present
                                        ? &snap.sides[pgr_sbg::SIDE_PLAYER]
                                        : nullptr;
    if (!me && (snap.actor_side == pgr_sbg::SIDE_PLAYER || snap.actor_side == pgr_sbg::SIDE_OPPONENT) &&
        snap.sides[snap.actor_side].present) {
        me = &snap.sides[snap.actor_side];
    }
    if (!me) return t;
    const pgr_sbg::CombatSide *foe =
        me == &snap.sides[pgr_sbg::SIDE_PLAYER] ? &snap.sides[pgr_sbg::SIDE_OPPONENT]
                                                : &snap.sides[pgr_sbg::SIDE_PLAYER];
    if (!me->present || !foe->present) return t;
    t.valid = true;
    t.combat_active = true;
    t.hp = me->current_health;
    t.max_hp = me->max_health;
    t.energy = me->current_energy;
    // Actor-level get_RemainingCombatShields (0x964F350) is authoritative; +0x6C is the
    // fallback when the actor count is unavailable.
    t.shields = me->remaining_shields >= 0 ? me->remaining_shields : me->current_shields;
    t.foe_hp = foe->current_health;
    t.foe_max_hp = foe->max_health;
    t.foe_energy = foe->current_energy;
    t.foe_shields = foe->remaining_shields >= 0 ? foe->remaining_shields : foe->current_shields;
    t.active_dex = me->species_id;
    t.foe_dex = foe->species_id;
    t.active_type[0] = me->type[0] > 0 ? me->type[0] : 0;
    t.active_type[1] = me->type[1] > 0 ? me->type[1] : 0;
    t.foe_type[0] = foe->type[0] > 0 ? foe->type[0] : 0;
    t.foe_type[1] = foe->type[1] > 0 ? foe->type[1] : 0;
    t.active_attack = me->attack_stat > 0.0 ? me->attack_stat : 170.0;
    t.active_defense = me->defense_stat > 0.0 ? me->defense_stat : 170.0;
    t.active_fast_id = me->fast.id;
    t.active_fast_type = me->fast.known ? me->fast.type : 0;
    t.active_fast_power = me->fast.power;
    t.active_fast_energy = me->fast.energy_delta;
    t.active_fast_ms = me->fast.duration_ms;
    for (int i = 0; i < 2; ++i) {
        t.active_charge_id[i] = me->charged[i].id;
        t.active_charge_type[i] = me->charged[i].known ? me->charged[i].type : 0;
        t.active_charge_power[i] = me->charged[i].power;
        t.active_charge_energy[i] = me->charged[i].energy_delta;
        t.active_charge_ms[i] = me->charged[i].duration_ms;
        t.active_charge_buff[i] = me->charged[i].buff_known ? me->charged[i].buff_mask : 0;
    }
    t.foe_fast_id = foe->fast.id;
    t.foe_fast_type = foe->fast.known ? foe->fast.type : 0;
    t.foe_fast_power = foe->fast.power;
    t.foe_fast_energy = foe->fast.energy_delta;
    t.foe_fast_ms = foe->fast.duration_ms;
    for (int i = 0; i < 2; ++i) {
        t.foe_charge_id[i] = foe->charged[i].id;
        t.foe_charge_type[i] = foe->charged[i].known ? foe->charged[i].type : 0;
        t.foe_charge_power[i] = foe->charged[i].power;
        t.foe_charge_energy[i] = foe->charged[i].energy_delta;
        t.foe_charge_ms[i] = foe->charged[i].duration_ms;
        t.foe_charge_buff[i] = foe->charged[i].buff_known ? foe->charged[i].buff_mask : 0;
    }
    t.guaranteed_faint = (me->active_fainted || me->current_health <= 0) ? 1 : 0;
    t.current_turn = snap.current_turn;
    t.swap_available_turn = me->swap_available_turn;
    t.remaining_shields = me->remaining_shields;
    t.current_shields = me->current_shields;
    t.attack_boosts = me->attack_boosts_to_broadcast;
    t.boost_watermark = me->attack_boost_watermark;
    t.party_id = me->party_id > 0 ? me->party_id : snap.party_id;
    t.foe_attack = foe->attack_stat > 0.0 ? int(foe->attack_stat + 0.5) : 0;
    t.active_fast_turns = me->fast.duration_turns;
    t.overfarm_cap = kOverfarmCapEnergy;
    t.move2_purified_exclusive = me->move2_purified_exclusive;
    return t;
}

void log_entry(const char *op, Mode mode, uint64_t token, const char *guard_reason,
               unsigned busy_flags, int day = 0, int set = 0,
               const char *runtime_enabled = "unknown",
               const char *foreground_gate = "unknown") {
    if (!__android_log_print) return;
    char line[512];
    std::snprintf(line, sizeof(line),
                  "op=%s mode=%d(%s) day=%d set=%d sessionToken=%llu runtimeEnabled=%s "
                  "foregroundGate=%s busyFlags=0x%x guardReason=%s CombatStateV2=%s "
                  "ICombatChallengeService=%s",
                  op ? op : "GBL", int(mode), mode_name(mode), day, set,
                  static_cast<unsigned long long>(token),
                  runtime_enabled ? runtime_enabled : "unknown",
                  foreground_gate ? foreground_gate : "unknown", busy_flags,
                  guard_reason ? guard_reason : "none",
                  combat_state_reader_label_cstr(), challenge_service_reader_label_cstr());
    __android_log_print(4, "PGRazorGBL", "%s", line);
}

std::string guard_key(const char *reason, Mode mode, uint64_t token) {
    std::string text = reason ? reason : "none";
    // Drop dynamic stage suffixes after ui_error: and after guard:<name> so stage
    // oscillation cannot bypass the heartbeat throttle.
    const std::string ui_error = "ui_error:";
    size_t pos = text.find(ui_error);
    if (pos != std::string::npos) {
        if (pos > 0 && text[pos - 1] == ':') --pos;
        text.erase(pos);
    }
    pos = text.find("guard:");
    if (pos != std::string::npos) {
        const size_t name = pos + 6;
        const size_t end = text.find(':', name);
        if (end != std::string::npos) text.erase(end);
    }
    if (text.empty()) text = "ui_error";
    else if (text == "guard:") text = "guard";
    return std::to_string(int(mode)) + ":" + std::to_string(token) + ":" + text;
}

void clear_guard_state_locked() {
    g_last_guard.clear();
    g_last_guard_ms = 0;
    g_last_tick_guard_ms = 0;
    g_guard_seen_ms.clear();
    g_last_charge_skip_energy = -1;
    g_switch_log_key.clear();
    g_switch_log_ms = 0;
    g_stay_log_key[0] = '\0';
    g_stay_log_ms = 0;
}

void log_guard_locked(const char *reason, Mode mode, uint64_t token) {
    const std::string key = guard_key(reason, mode, token);
    const uint64_t now = clock_ms();
    auto it = g_guard_seen_ms.find(key);
    if (it != g_guard_seen_ms.end() && it->second && now >= it->second &&
        now - it->second < kGuardHeartbeatMs) {
        return;
    }
    if (g_guard_seen_ms.size() > 64) g_guard_seen_ms.clear();
    g_guard_seen_ms[key] = now;
    g_last_guard = reason ? reason : "none";
    g_last_guard_ms = now;
    log_entry("Guard", mode, token, reason, busy_flags_locked());
}
void log_action_locked(const char *action_name, const char *path, const char *detail,
                       Mode mode, uint64_t token) {
    if (!__android_log_print) return;
    const std::string key = "action:" + std::to_string(int(mode)) + ":" + std::to_string(token) +
                            ":" + action_name + ":" + detail;
    const uint64_t now = clock_ms();
    auto it = g_guard_seen_ms.find(key);
    if (it != g_guard_seen_ms.end() && it->second && now >= it->second &&
        now - it->second < kGuardHeartbeatMs) return;
    if (g_guard_seen_ms.size() > 64) g_guard_seen_ms.clear();
    g_guard_seen_ms[key] = now;
    char line[512];
    std::snprintf(line, sizeof(line),
                  "op=Action mode=%d(%s) sessionToken=%llu action=%s path=%s detail=%s "
                  "busyFlags=0x%x guardReason=%s CombatStateV2=%s ICombatChallengeService=%s",
                  int(mode), mode_name(mode), static_cast<unsigned long long>(token),
                  action_name ? action_name : "NONE", path ? path : "unknown",
                  detail ? detail : "unknown", busy_flags_locked(), "native_dispatch",
                  combat_state_reader_label_cstr(), challenge_service_reader_label_cstr());
    __android_log_print(4, "PGRazorGBL", "%s", line);
}

// Concise PGRazorGBL action log: every charged attack / Protect Shield trigger or skip,
// with the exact reason (energy, cooldown, shields=0, toggle off, button not found).
void log_gbl_action_locked(const char *action, const char *status, const char *reason,
                           const char *detail, Mode mode, uint64_t token) {
    if (!__android_log_print) return;
    const uint64_t now = clock_ms();
    const std::string key = std::string("gbllog:") + (action ? action : "?") + ":" +
                            (status ? status : "?") + ":" + (reason ? reason : "none");
    auto it = g_guard_seen_ms.find(key);
    const bool triggered = status && std::strcmp(status, "triggered") == 0;
    if (!triggered && it != g_guard_seen_ms.end() && it->second && now >= it->second &&
        now - it->second < 1200)
        return;
    if (g_guard_seen_ms.size() > 128) g_guard_seen_ms.clear();
    g_guard_seen_ms[key] = now;
    char line[320];
    pgr_text::format(line,
                     "op=GBLAction mode=%d(%s) sessionToken=%llu action=%s status=%s reason=%s detail=%s",
                     int(mode), mode_name(mode), static_cast<unsigned long long>(token),
                     action ? action : "NONE", status ? status : "unknown",
                     reason ? reason : "none", detail ? detail : "none");
    __android_log_print(4, "PGRazorGBL", "%s", line);
}

// Throttled PGRazorGBL decision log: energy, shield prompt, decision, switch timer and action path.
void log_decision_locked(const char *decision, int energy, int shield_prompt, int shield_choice,
                         uint64_t switch_timer_ms, const char *path, double swap_score,
                         int foe0, int foe1, uint64_t cooldown_ms, const char *detail,
                         Mode mode, uint64_t token) {
    if (!__android_log_print) return;
    const uint64_t now = clock_ms();
    const std::string key = std::string("decision:") + (decision ? decision : "?") + ":" +
                            (path ? path : "?") + ":" + std::to_string(shield_prompt) + ":" +
                            std::to_string(energy / 25) + ":" + std::to_string(int(swap_score * 4.0));
    auto it = g_guard_seen_ms.find(key);
    if (it != g_guard_seen_ms.end() && it->second && now >= it->second && now - it->second < kDecisionLogMs)
        return;
    if (g_guard_seen_ms.size() > 96) g_guard_seen_ms.clear();
    g_guard_seen_ms[key] = now;
    char line[640];
    std::snprintf(line, sizeof(line),
                  "op=Decision mode=%d(%s) sessionToken=%llu energy=%d shieldPrompt=%d shieldChoice=%d "
                  "decision=%s switchTimerMs=%llu path=%s swap_score=%.2f foe_types=%d/%d "
                  "cooldown_ms=%llu detail=%s CombatStateV2=%s ICombatChallengeService=%s",
                  int(mode), mode_name(mode), static_cast<unsigned long long>(token), energy,
                  shield_prompt, shield_choice, decision ? decision : "NONE",
                  static_cast<unsigned long long>(switch_timer_ms), path ? path : "unknown",
                  swap_score, foe0, foe1, static_cast<unsigned long long>(cooldown_ms),
                  detail ? detail : "none", combat_state_reader_label_cstr(),
                  challenge_service_reader_label_cstr());
    __android_log_print(4, "PGRazorGBL", "%s", line);
}

// Concise throttled switch audit line: decision, swap_score, foe_types and cooldown_ms.
void log_switch_decision_locked(const pgr_gbl_switch::Decision &decision,
                                const Telemetry &telemetry, const char *action,
                                bool swap_queued, Mode mode, uint64_t token) {
    if (!__android_log_print) return;
    const uint64_t now = clock_ms();
    const char *why = decision.why ? decision.why : "unknown";
    const char *name = decision.swap_index >= 0 ? (swap_queued ? "swap" : "swap_ready") : why;
    const std::string key = std::string(name) + ":" + std::to_string(decision.swap_index) + ":" +
                            std::to_string(int(decision.swap_score * 4.0)) + ":" + action;
    if (g_switch_log_key == key && now >= g_switch_log_ms && now - g_switch_log_ms < kDecisionLogMs)
        return;
    g_switch_log_key = key;
    g_switch_log_ms = now;
    char line[768];
    std::snprintf(line, sizeof(line),
                  "op=Switch mode=%d(%s) sessionToken=%llu decision=%s why=%s swap_score=%.2f "
                  "active_score=%.2f delta=%.2f foe_types=%d/%d cooldown_ms=%llu "
                  "switchTimerMs=%d fastPhase=%d postCharge=%d forceSwap=%d banked=%d voluntary=%d "
                  "gestureDisabled=%d swapKind=%d blockDetail=%s active_dex=%d foe_dex=%d hp=%d/%d "
                  "bench=%d turn=%d swapAvailTurn=%d action=%s",
                  int(mode), mode_name(mode), static_cast<unsigned long long>(token), name, why,
                  decision.swap_score, decision.active_score, decision.net_delta,
                  decision.foe_types[0], decision.foe_types[1],
                  static_cast<unsigned long long>(decision.cooldown_ms),
                  telemetry.switch_timer_ms, decision.fast_move_phase ? 1 : 0,
                  decision.post_charge_window ? 1 : 0, decision.force_swap ? 1 : 0,
                  decision.banked_switch ? 1 : 0, decision.voluntary_swap ? 1 : 0,
                  g_gesture_disabled.load(std::memory_order_acquire) ? 1 : 0,
                  int(decision.swap_kind),
                  decision.block_detail && decision.block_detail[0] ? decision.block_detail : "none",
                  telemetry.active_dex, telemetry.foe_dex, telemetry.hp, telemetry.max_hp,
                  telemetry.bench_count, telemetry.current_turn, telemetry.swap_available_turn,
                  action ? action : "NONE");
    __android_log_print(4, "PGRazorGBL", "%s", line);
}

// Concise throttled Shield-EV audit line: shield_ev, ko_prob, bait_ratio, shields, move_source
// and decision. Emitted on every shield evaluation (including blocked/skipped decisions).
void log_shield_ev_locked(const pgr_gbl_predict::ShieldEvResult &ev, const Telemetry &telemetry,
                          double bait_ratio, const char *decision, const char *move_source,
                          int shields_spent, Mode mode, uint64_t token) {
    if (!__android_log_print) return;
    const uint64_t now = clock_ms();
    const std::string key = std::string("shield_ev:") + (decision ? decision : "?") + ":" +
                            std::to_string(int(ev.net_ev * 100.0)) + ":" +
                            std::to_string(telemetry.shields) + ":" + std::to_string(telemetry.foe_shields) +
                            ":" + (move_source ? move_source : "unknown");
    auto it = g_guard_seen_ms.find(key);
    if (it != g_guard_seen_ms.end() && it->second && now >= it->second &&
        now - it->second < kDecisionLogMs)
        return;
    if (g_guard_seen_ms.size() > 128) g_guard_seen_ms.clear();
    g_guard_seen_ms[key] = now;
    char line[512];
    std::snprintf(line, sizeof(line),
                  "op=ShieldEV mode=%d(%s) sessionToken=%llu decision=%s shield_ev=%.2f "
                  "ko_prob=%.2f bait_ratio=%.2f shields=%d foe_shields=%d shields_spent=%d "
                  "move_source=%s prior=%d symmetry_penalty=%.2f",
                  int(mode), mode_name(mode), static_cast<unsigned long long>(token),
                  decision ? decision : "skip", ev.net_ev, ev.ko_prob, bait_ratio,
                  telemetry.shields, telemetry.foe_shields, shields_spent,
                  move_source ? move_source : "unknown",
                  ev.symmetry_penalty > 0.0 ? 1 : 0, ev.symmetry_penalty);
    __android_log_print(4, "PGRazorGBL", "%s", line);
}

void clear_pressed_charge();

void clear_match_locked() {
    g_match = MatchState{};
    g_post_match_hold.store(false, std::memory_order_release);
    g_post_match_hold_enter_ms = 0;
    g_matches_ended.clear();
    clear_observed_foe_moves_locked();
    clear_pressed_charge();
}

void clear_ui_stage_locked();

void report_result(int result) {
    if (pgr_gbl_report_match_end) pgr_gbl_report_match_end(result);
}

// Last-resort guard for UnityMain: log to PGRazorGBL and disarm instead of aborting.
// Safe to call from any entry point, including inside a catch handler.
void fault_disarm(const char *where, const char *detail) noexcept {
    Mode previous_mode = Mode::OFF;
    uint64_t previous_token = 0;
    unsigned flags = 0;
    char reason[256];
    std::snprintf(reason, sizeof(reason), "fault:%s", where ? where : "unknown");
    try {
        {
            std::lock_guard<std::mutex> lock(g_mu);
            previous_mode = g_mode;
            previous_token = g_token;
            g_mode = Mode::OFF;
            g_token = 0;
            clear_match_locked();
            g_last_telemetry = Telemetry{};
            g_last_valid_telemetry_ms.store(0, std::memory_order_release);
            g_busy.store(false, std::memory_order_release);
            g_in_callback.store(false, std::memory_order_release);
            clear_ui_stage_locked();
            clear_guard_state_locked();
            flags = busy_flags_locked();
        }
        log_entry("Guard", previous_mode, previous_token, reason, flags, 0, 0, "n/a", "n/a");
        if (__android_log_print) {
            __android_log_print(6, "PGRazorGBL",
                                "GBL disarmed after exception where=%s detail=%s",
                                where ? where : "unknown", detail ? detail : "unknown");
        }
    } catch (...) {
        // A guard must never terminate UnityMain.
    }
}

uint64_t retry_backoff(int attempts) {
    uint64_t delay = kQuitRetryMinMs;
    for (int i = 1; i < attempts && delay < kQuitRetryMaxMs; ++i) delay *= 2;
    return std::min(delay, kQuitRetryMaxMs);
}

// Builds live ShieldEvInput from telemetry + predictor state without mutating telemetry or
// the foe move pool. The incoming/queued charged move is preferred; otherwise the strongest
// known or observed foe charged move is used. Zero heap allocation, noexcept.
pgr_gbl_predict::ShieldEvInput make_shield_ev_input(
    const Telemetry &t, const pgr_gbl_predict::MatchPredictor &pred, bool want_win,
    int pod_role = 0, int pod_bait_x100 = 100) noexcept {
    pgr_gbl_predict::ShieldEvInput si;
    si.tanking = !want_win;
    int idx = -1;
    if (t.incoming_charged_id > 0) {
        for (int i = 0; i < 2; ++i) {
            if (t.foe_charge_type[i] > 0) { idx = i; break; }
        }
    }
    if (idx < 0) {
        int best_power = 0;
        for (int i = 0; i < 2; ++i) {
            if (t.foe_charge_type[i] > 0 && t.foe_charge_power[i] > best_power) {
                best_power = t.foe_charge_power[i];
                idx = i;
            }
        }
    }
    int type = idx >= 0 ? t.foe_charge_type[idx] : 0;
    int power = idx >= 0 ? t.foe_charge_power[idx] : 0;
    int energy = idx >= 0 ? t.foe_charge_energy[idx] : 0;
    if (type <= 0) {
        if (pred.foe_charged_pool.observed_types[0] > 0)
            type = pred.foe_charged_pool.observed_types[0];
        else if (pred.observed_charge_type[0] > 0)
            type = pred.observed_charge_type[0];
        else
            type = t.foe_type[0];
    }
    if (power <= 0 || energy <= 0) {
        for (int i = 0; i < pred.foe_charged_pool.count; ++i) {
            const pgr_gbl_predict::MoveBelief &mb = pred.foe_charged_pool.moves[i];
            if (mb.impossible || mb.type <= 0) continue;
            if (type > 0 && mb.type != type) continue;
            if (power <= 0 && mb.power > 0) power = mb.power;
            if (energy <= 0 && mb.energy > 0) energy = mb.energy;
            if (power > 0 || energy > 0) break;
        }
    }
    si.incoming_type = type;
    if (type > 0) {
        si.incoming_power = power > 0 ? power : 90;
        si.incoming_energy = energy > 0 ? energy : 50;
    }
    for (int i = 0; i < 2; ++i) {
        si.attacker_types[i] = t.foe_type[i];
        si.defender_types[i] = t.active_type[i];
    }
    si.attack = 170.0;
    si.defense = t.active_defense > 0.0 ? t.active_defense : 170.0;
    si.hp = t.hp > 0 ? t.hp : 1;
    si.max_hp = t.max_hp > 0 ? t.max_hp : 1;
    // Shield spend gates read both BattleActorState.get_RemainingCombatShields and
    // BattlePokemonState.CurrentShields (+0x6C); the lower known value wins.
    {
        const int rem = t.remaining_shields >= 0 ? t.remaining_shields : t.shields;
        const int cur = t.current_shields >= 0 ? t.current_shields : t.shields;
        si.shields = rem >= 0 && cur >= 0 ? std::min(rem, cur) : (rem >= 0 ? rem : cur);
    }
    si.foe_shields = t.foe_shields >= 0 ? t.foe_shields : 1;
    si.early_pivot = si.shields >= 2 && si.foe_shields >= 2;
    si.bait_ratio = pred.bait_ratio(t.foe_dex);
    // AttackBoostsToBroadcast (+0x50) / AttackBoostBroadcastSerialWatermark (+0x64):
    // pending boost broadcasts raise the incoming damage estimate before spending a shield.
    si.boost_pending = t.attack_boosts > 0 && t.boost_watermark < t.attack_boosts;
    // POD foe predictor role shifts bait vs nuke/KO weighting.
    if (pod_bait_x100 > 0 && pod_bait_x100 != 100) {
        si.bait_ratio *= double(pod_bait_x100) / 100.0;
    }
    if (pod_role == 1) si.bait_move = true;
    else if (pod_role == 2) si.bait_move = false;
    bool observed = false;
    for (int i = 0; i < pred.foe_charged_pool.count; ++i) {
        const pgr_gbl_predict::MoveBelief &mb = pred.foe_charged_pool.moves[i];
        if (mb.observed && (type <= 0 || mb.type == type)) { observed = true; break; }
    }
    si.foe_move_prior = !observed;
    return si;
}

// Read-only label for the source of the incoming move used in the Shield-EV decision.
const char *shield_move_source(const Telemetry &t, const pgr_gbl_predict::MatchPredictor &pred) noexcept {
    if (t.incoming_charged_id > 0) {
        for (int i = 0; i < 2; ++i) {
            if (t.foe_charge_type[i] > 0) return "incoming";
        }
    }
    for (int i = 0; i < 2; ++i) {
        if (t.foe_charge_type[i] > 0) return "telemetry";
    }
    if (pred.foe_charged_pool.observed_count() > 0 || pred.observed_charge_type[0] > 0)
        return "observed";
    if (t.foe_type[0] > 0 || t.foe_type[1] > 0) return "prior";
    return "unknown";
}

Action choose_action(const Telemetry &t, bool want_win, bool shield_policy,
                     const MatchState &m, uint64_t now, bool input_blocked, bool shield_prompt,
                     uint64_t &cooldown, std::string &why, std::string &shield_why,
                     bool paused = false, bool *shield_evaluated = nullptr,
                     pgr_gbl_predict::ShieldEvResult *shield_ev_out = nullptr,
                     const char **shield_move_source_out = nullptr,
                     const char **shield_decision_out = nullptr) {
    if (shield_evaluated) *shield_evaluated = false;
    if (shield_ev_out) *shield_ev_out = pgr_gbl_predict::ShieldEvResult{};
    if (shield_move_source_out) *shield_move_source_out = "unknown";
    if (shield_decision_out) *shield_decision_out = "skip";
    cooldown = 0;
    why.clear();
    shield_why.clear();
    if (!want_win) {
        // Tanking: forfeit once combat is confirmed, then retry with backoff.
        if (m.last_quit == 0) {
            cooldown = kQuitFirstDelayMs;
            if (now - m.started < kQuitFirstDelayMs) return Action::NONE;
            cooldown = retry_backoff(1);
            return Action::QUIT_MATCH;
        }
        const uint64_t wait = retry_backoff(std::max(1, m.quit_attempts));
        if (now - m.last_quit >= wait) {
            cooldown = wait;
            return Action::QUIT_MATCH;
        }
        return Action::NONE;
    }
    const bool charge_check_wait = charge_recheck_wait_ms(m.charge_ms, now);
    const bool fast_tap_pause = fast_tap_paused_ms(m.charge_ms, now);
    if (t.valid || shield_prompt) {
        // Protect Shield prompt: kPvp policy decides use/keep, the toggle must be ON.
        // A live prompt can be answered even when VNext telemetry is temporarily n/a.
        pgr_gbl_combat::ShieldInput si;
        si.want_win = want_win;
        si.shield_toggle = shield_policy;
        si.combat_valid = true;
        si.manual_leave = paused;
        si.prompt_active = shield_prompt;
        si.incoming_charged_id = t.incoming_charged_id;
        si.shield_choice = t.shield_choice;
        {
            const int rem = t.remaining_shields >= 0 ? t.remaining_shields : t.shields;
            const int cur = t.current_shields >= 0 ? t.current_shields : t.shields;
            si.shields = rem >= 0 && cur >= 0 ? std::min(rem, cur) : (rem >= 0 ? rem : cur);
        }
        si.last_incoming = m.last_incoming;
        si.cooldown = m.last_shield != 0 && now >= m.last_shield &&
                      now - m.last_shield < kShieldCooldownMs &&
                      t.incoming_charged_id == m.last_incoming;
        const auto shield = pgr_gbl_combat::decide_shield(si);
        // Every shield evaluation (legacy kPvp, fallback and prompt paths) goes through
        // should_shield_ev(...); no path can return SHIELD_YES without it. Hard overrides
        // stay authoritative: AUTO_LOSS/tanking is handled by the !want_win quit path, and
        // paused/toggle-off/0-shield/cooldown never shield. Shield-count symmetry and shrunk
        // bait_ratio are inside make_shield_ev_input/shield_ev; telemetry/pools stay read-only.
        const bool shield_opportunity = shield.trigger || t.incoming_charged_id > 0 || shield_prompt;
        if (shield_opportunity) {
            const pgr_gbl_predict::ShieldEvInput ev_in =
                make_shield_ev_input(t, m.predictor, want_win, m.pod_role, m.pod_bait_x100);
            const pgr_gbl_predict::ShieldEvResult ev = pgr_gbl_predict::shield_ev(ev_in);
            const char *source = shield_move_source(t, m.predictor);
            const bool gate_ok = want_win && shield_policy && !paused && !si.cooldown && si.shields > 0;
            const bool use = gate_ok && ev_in.incoming_type > 0 && pgr_gbl_predict::should_shield_ev(ev_in);
            const char *decision = use ? "use" : "tank";
            if (!want_win) decision = "skip:tanking";
            else if (paused) decision = "skip:paused";
            else if (!shield_policy) decision = "skip:toggle off";
            else if (si.shields <= 0) decision = "skip:shields=0";
            else if (si.cooldown) decision = "skip:cooldown";
            if (shield_evaluated) *shield_evaluated = true;
            if (shield_ev_out) *shield_ev_out = ev;
            if (shield_move_source_out) *shield_move_source_out = source;
            if (shield_decision_out) *shield_decision_out = decision;
            if (gate_ok) {
                cooldown = kShieldCooldownMs;
                why = use ? "shield_ev_use" : "shield_ev_tank";
                shield_why = why;
                return use ? Action::SHIELD_YES : Action::SHIELD_NO;
            }
            shield_why = shield.reason;
        } else if (t.incoming_charged_id > 0 || shield_prompt || !shield_policy) {
            shield_why = shield.reason;
        }
    }
    if (t.valid) {
        // Charged attack: trigger as soon as energy meets a known move cost (or a
        // charged button is ready while costs are unknown), then let the native
        // dispatcher choose the ready/interactable button via the shared helper.
        pgr_gbl_combat::ChargeInput ci;
        ci.want_win = want_win;
        ci.combat_valid = true;
        ci.input_blocked = input_blocked;
        ci.charge_check_wait = charge_check_wait;
        ci.fast_tap_pause = fast_tap_pause;
        ci.cooldown = m.last_charge != 0 && now >= m.last_charge &&
                      now - m.last_charge < kChargeAttemptCooldownMs;
        ci.energy = t.energy;
        ci.charge_choice = t.charge_choice;
        for (int i = 0; i < 2; ++i) ci.charge_cost[i] = t.active_charge_energy[i];
        const auto charge = pgr_gbl_combat::decide_charge(ci);
        if (charge.trigger) {
            cooldown = kChargeCooldownMs;
            why = charge.reason;
            return charge.wanted == 0 ? Action::CHARGE_1 : Action::CHARGE_2;
        }
        why = charge.reason;
    }
    // Tap the fast-attack zone when no charged move is selected (or the state is
    // not readable yet but combat is active). Never cut into the charged move
    // minigame for 5000 ms after a press (same as dailies.cpp / Rocket).
    if (!fast_tap_pause && now - m.last_tap >= kTapCooldownMs) {
        cooldown = kTapCooldownMs;
        if (why.empty()) why = "fast_tap";
        return Action::TAP_FAST;
    }
    if (why.empty()) why = "tap_cooldown";
    return Action::NONE;
}

// ---------------------------------------------------------------------------
// Auto-Rocket-style game UI navigation. Every step calls the game's own button
// handlers through metadata reflection (no hooks, no fixed addresses, no RPC).
// ---------------------------------------------------------------------------
struct UiFailure {
    const char *where;
};

void ui_require(bool ok, const char *where) {
    if (!ok) throw UiFailure{where};
}

template <class F>
F ui_fn(const void *p) {
    ui_require(p != nullptr, "missing runtime export");
    return reinterpret_cast<F>(const_cast<void *>(p));
}

PgrBootBinding g_boot{};
bool g_boot_ready = false;
std::mutex g_ui_mu;
uint64_t g_ui_last_action = 0;
std::atomic<uint64_t> g_scene_transition_until{0};
std::string g_ui_stage = "idle";
uint64_t g_ui_league_clicked = 0;
int g_ui_league_clicks = 0;
uint64_t g_ui_party_clicked = 0;
int g_ui_party_clicks = 0;
const void *g_party_click_widget = nullptr;
int64_t g_party_click_league_id = 0;
int g_ui_hub_attempts = 0;
// Bounded league hub back recovery state (dedicated, so hub entry attempts cannot desync it).
int g_league_hub_wait_attempts = 0;
int g_league_hub_recoveries = 0;
// Latched once a league has been accepted or clicked in this entry cycle. hub_back/Cancel
// stays blocked even if the league widget's id field is temporarily unreadable.
bool g_league_selected_latched = false;
std::string g_ui_status_log_key;
uint64_t g_ui_status_log_ms = 0;

// Throttled navigation/party status line so hub/party waits never spin silently.
void log_ui_status_throttled(const char *op, const char *status, const char *reason,
                             int a = -1, int b = -1) {
    if (!__android_log_print) return;
    const uint64_t now = clock_ms();
    const std::string key = std::string(op ? op : "GBL") + ":" + (status ? status : "") + ":" +
                            (reason ? reason : "") + ":" + std::to_string(a) + ":" + std::to_string(b);
    {
        std::lock_guard<std::mutex> lock(g_ui_mu);
        if (g_ui_status_log_key == key && now >= g_ui_status_log_ms &&
            now - g_ui_status_log_ms < 2000)
            return;
        g_ui_status_log_key = key;
        g_ui_status_log_ms = now;
    }
    if (a >= 0 && b >= 0)
        __android_log_print(4, "PGRazorGBL", "op=%s status=%s reason=%s a=%d b=%d",
                            op ? op : "GBL", status ? status : "unknown",
                            reason ? reason : "none", a, b);
    else if (a >= 0)
        __android_log_print(4, "PGRazorGBL", "op=%s status=%s reason=%s a=%d",
                            op ? op : "GBL", status ? status : "unknown",
                            reason ? reason : "none", a);
    else
        __android_log_print(4, "PGRazorGBL", "op=%s status=%s reason=%s",
                            op ? op : "GBL", status ? status : "unknown",
                            reason ? reason : "none");
}

void reset_party_state_locked() {
    g_ui_party_clicks = 0;
    g_ui_party_clicked = 0;
    g_party_click_widget = nullptr;
    g_party_click_league_id = 0;
    g_party_widget = nullptr;
    g_party_rank_done = false;
    g_party_paused = false;
    g_party_pause_reason.clear();
    g_party_league_id = 0;
    g_party_rank_ms = 0;
    g_party_last_seen_ms = 0;
    g_party_pause_ms = 0;
    g_prequeue_fail_attempts = 0;
    g_prequeue_backoff_until = 0;
    // g_party_picker_cache intentionally survives here: freshness metadata is keyed by
    // PokemonProto id and reset only by reset_for_test (or bounded at 4096 rows).
}

// Keeps party rank state across single-tick CombatPokemonPartyWidget flickers and only
// drops it after the widget has stayed absent for the grace window.
void prune_party_state_locked(uint64_t now) {
    if (!g_party_widget && !g_party_rank_done && !g_party_paused && !g_party_league_id &&
        !g_ui_party_clicks && !g_ui_party_clicked)
        return;
    if (g_party_last_seen_ms && now && now >= g_party_last_seen_ms &&
        now - g_party_last_seen_ms < kPartyStateGraceMs)
        return;
    reset_party_state_locked();
}

// Drops the league click retry budget after the retry window (or a clock reset) so
// AUTO/rotate league picking cannot stay wedged at the cap across transitions.
void prune_league_click_state_locked(uint64_t now) {
    constexpr uint64_t kLeagueClickRetryWindowMs = 8000;
    if (g_ui_league_clicks &&
        (!g_ui_league_clicked || !now || now < g_ui_league_clicked ||
         now - g_ui_league_clicked > kLeagueClickRetryWindowMs)) {
        g_ui_league_clicks = 0;
        g_ui_league_clicked = 0;
        g_league_pause_reason.clear();
    }
}

void reset_party_click_budget_locked() {
    g_ui_party_clicks = 0;
    g_ui_party_clicked = 0;
    g_party_click_widget = nullptr;
    g_party_click_league_id = 0;
}

// Resets the party confirm retry budget after the retry window (or a clock reset) so
// auto-submit cannot stall at party_wait across widget/league changes.
void prune_party_click_state_locked(uint64_t now) {
    if (g_ui_party_clicks &&
        (!g_ui_party_clicked || !now || now < g_ui_party_clicked ||
         now - g_ui_party_clicked > kPartyClickRetryWindowMs)) {
        reset_party_click_budget_locked();
    }
}

// Drops the party confirm retry budget when the party widget or league changes.
bool note_party_context_locked(const void *widget, int64_t league_id) {
    const bool changed = g_party_click_widget != widget ||
                         (league_id && g_party_click_league_id != league_id);
    if (changed) {
        g_ui_party_clicks = 0;
        g_ui_party_clicked = 0;
        g_party_click_widget = widget;
        g_party_click_league_id = league_id;
    }
    return changed;
}

void reset_league_entry_latches_locked() {
    g_ui_league_clicks = 0;
    g_ui_league_clicked = 0;
    g_league_scroll_attempts = 0;
    g_league_scroll_ms = 0;
    g_league_no_panels_streak = 0;
    g_league_no_panels_ms = 0;
    g_league_pause_reason.clear();
    g_league_hub_wait_attempts = 0;
    g_league_hub_recoveries = 0;
    g_league_selected_latched = false;
    reset_party_state_locked();
}

void clear_ui_stage_locked() {
    std::lock_guard<std::mutex> ui_lock(g_ui_mu);
    g_ui_stage = "idle";
    g_ui_last_action = 0;
    g_scene_transition_until.store(0, std::memory_order_release);
    g_ui_hub_attempts = 0;
    reset_league_entry_latches_locked();
    g_active_league = {};
    g_active_league_valid = false;
    g_league_summary.clear();
    g_league_json.clear();
    g_last_league_log.clear();
    g_matchup_last_log.clear();
}

std::string ui_set_stage(const std::string &stage) {
    std::lock_guard<std::mutex> lock(g_ui_mu);
    g_ui_stage = stage;
    return stage;
}

void ui_mark_scene_transition(uint64_t now, uint64_t hold_ms = kSceneTransitionCooldownMs) {
    if (!now || !hold_ms) return;
    const uint64_t until = now + hold_ms;
    uint64_t prev = g_scene_transition_until.load(std::memory_order_relaxed);
    while (prev < until &&
           !g_scene_transition_until.compare_exchange_weak(prev, until, std::memory_order_release,
                                                           std::memory_order_relaxed)) {
    }
}

bool ui_scene_transition_active(uint64_t now) {
    const uint64_t until = g_scene_transition_until.load(std::memory_order_acquire);
    return now && until && now < until;
}

void ui_ensure_boot() {
    if (g_boot_ready) return;
    ui_require(pgrazor_runtime_bootstrap_api != nullptr, "bootstrap API unavailable");
    const auto *api = static_cast<const PgrBootApi *>(pgrazor_runtime_bootstrap_api(1));
    PgrBootBinding out{};
    out.version = 1;
    out.size = sizeof(out);
    ui_require(api && api->snapshot && api->snapshot(&out) == 0, "Runtime unavailable");
    g_boot = out;
    g_boot_ready = true;
}

void *ui_exp(const char *name) {
    std::string full = "il2cpp_";
    full += name;
    void *p = dlsym(g_boot.handle, full.c_str());
    ui_require(p != nullptr, name);
    return p;
}

struct UiRoot {
    uintptr_t handle = 0;
    UiRoot() = default;
    explicit UiRoot(void *value) {
        if (value) {
            handle = ui_fn<uintptr_t (*)(void *, int)>(g_boot.runtime.gchandle_new)(value, 0);
            ui_require(handle != 0, "GC root");
        }
    }
    UiRoot(const UiRoot &) = delete;
    UiRoot &operator=(const UiRoot &) = delete;
    UiRoot(UiRoot &&other) noexcept : handle(other.handle) { other.handle = 0; }
    UiRoot &operator=(UiRoot &&other) noexcept {
        if (this != &other) {
            reset();
            handle = other.handle;
            other.handle = 0;
        }
        return *this;
    }
    ~UiRoot() { reset(); }
    void reset() {
        if (handle) {
            ui_fn<void (*)(uintptr_t)>(g_boot.runtime.gchandle_free)(handle);
            handle = 0;
        }
    }
    void *get() const {
        return handle ? ui_fn<void *(*)(uintptr_t)>(g_boot.runtime.gchandle_get_target)(handle) : nullptr;
    }
    explicit operator bool() const { return get() != nullptr; }
};

// Rooted charged-attack display pressed last, guarded by its own mutex so set/clear from the
// Unity owner tick and mode resets cannot free a handle that is in use.
std::mutex g_pressed_mu;
UiRoot g_pressed_charge;
void clear_pressed_charge() {
    std::lock_guard<std::mutex> lock(g_pressed_mu);
    g_pressed_charge.reset();
}

void *ui_klass(void *o) {
    ui_require(o != nullptr, "null object");
    return ui_fn<void *(*)(void *)>(g_boot.runtime.object_get_class)(o);
}

void *ui_cls(const char *ns, const char *name) {
    static std::map<std::string, void *> cache;
    const std::string key = std::string(ns) + "." + name;
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    ui_require(pgrazor_runtime_metadata_api != nullptr, "metadata API unavailable");
    const auto *api = static_cast<const PgrMetaApi *>(pgrazor_runtime_metadata_api(1));
    ui_require(api && api->resolve_class, "metadata API unavailable");
    PgrMetaClassQuery q{};
    q.version = 1;
    q.size = sizeof(q);
    q.name_space = ns;
    q.name = name;
    q.canonical_match = PGR_MD_MATCH_EXACT;
    PgrMetaClassResult out{};
    ui_require(api->resolve_class(&q, &out) == 0, name);
    void *klass = const_cast<void *>(out.klass);
    cache[key] = klass;
    return klass;
}
void *ui_cls_or_null(const char *ns, const char *name) {
    try {
        return ui_cls(ns, name);
    } catch (const UiFailure &) {
        return nullptr;
    } catch (...) {
        return nullptr;
    }
}
std::string ui_typename(void *type);
std::string ui_object_type_name(void *o) {
    if (!o) return "null";
    try {
        if (!g_boot_ready || !g_boot.runtime.object_get_class) return "unknown";
        void *k = ui_klass(o);
        if (!k) return "unknown";
        return ui_typename(ui_fn<void *(*)(void *)>(g_boot.meta.class_get_type)(k));
    } catch (...) {
        return "unknown";
    }
}

std::string ui_typename(void *type) {
    ui_require(type != nullptr, "null type");
    char *raw = ui_fn<char *(*)(void *)>(g_boot.meta.type_get_name)(type);
    ui_require(raw != nullptr, "type name");
    const size_t len = pgr_text::length_capped(raw, 256);
    std::string out(raw, len);
    ui_fn<void (*)(void *)>(g_boot.meta.mem_free)(raw);
    return out;
}

void *ui_find_field(void *k, const char *name) {
    if (!k) return nullptr;
    return ui_fn<void *(*)(void *, const char *)>(g_boot.meta.class_get_field_from_name)(k, name);
}

void *ui_field_info(void *k, const char *name) {
    void *f = ui_find_field(k, name);
    ui_require(f != nullptr, name);
    ui_require(!(ui_fn<int (*)(void *)>(g_boot.meta.field_get_flags)(f) & 0x10), name);
    return f;
}

// il2cpp_field_get_value writes the field's full value size. Check the runtime
// size first so a stale or mismatched field type cannot overwrite a stack slot.
bool ui_field_size(void *f, size_t &size, bool &is_value) {
    if (!f) return false;
    void *type = ui_fn<void *(*)(void *)>(g_boot.meta.field_get_type)(f);
    if (!type) return false;
    void *klass = ui_fn<void *(*)(void *)>(g_boot.meta.class_from_type)(type);
    if (!klass) return false;
    is_value = ui_fn<bool (*)(void *)>(g_boot.meta.class_is_valuetype)(klass);
    if (!is_value) {
        size = sizeof(void *);
        return true;
    }
    int align = 0;
    const int n = ui_fn<int (*)(void *, int *)>(g_boot.meta.class_value_size)(klass, &align);
    if (n <= 0 || n > 8) return false;
    size = static_cast<size_t>(n);
    return true;
}

template <class T>
T ui_read(void *o, void *f) {
    ui_require(o != nullptr && f != nullptr, "field read");
    size_t size = 0;
    bool is_value = true;
    ui_require(ui_field_size(f, size, is_value) && size <= sizeof(T), "field size");
    unsigned char raw[sizeof(T)]{};
    ui_fn<void (*)(void *, void *, void *)>(g_boot.runtime.field_get_value)(o, f, raw);
    T value{};
    if constexpr (std::is_same<T, bool>::value) {
        value = raw[0] != 0;
    } else {
        std::memcpy(&value, raw, size);
    }
    return value;
}

void *ui_method_or_null(void *k, const char *name, int argc) {
    if (!k) return nullptr;
    void *m = ui_fn<void *(*)(void *, const char *, int)>(g_boot.meta.class_get_method_from_name)(k, name, argc);
    if (!m) return nullptr;
    if (ui_fn<unsigned (*)(void *)>(g_boot.meta.method_get_param_count)(m) != unsigned(argc)) return nullptr;
    return m;
}

void *ui_method(void *k, const char *name, int argc) {
    void *m = ui_method_or_null(k, name, argc);
    ui_require(m != nullptr, name);
    return m;
}

void *ui_invoke(void *m, void *o, void **args = nullptr) {
    void *ex = nullptr;
    void *value = ui_fn<void *(*)(void *, void *, void **, void **)>(g_boot.runtime.runtime_invoke)(m, o, args, &ex);
    ui_require(ex == nullptr, "managed call failed");
    return value;
}

void *ui_call(void *o, const char *name, int argc = 0, void **args = nullptr) {
    return ui_invoke(ui_method(ui_klass(o), name, argc), o, args);
}

template <class T>
T ui_unbox(void *o) {
    ui_require(o != nullptr, "boxed value");
    void *p = ui_fn<void *(*)(void *)>(g_boot.runtime.object_unbox)(o);
    ui_require(p != nullptr, "boxed value");
    size_t size = sizeof(T);
    if (g_boot.runtime.object_get_class && g_boot.meta.class_get_type &&
        g_boot.meta.class_from_type && g_boot.meta.class_is_valuetype &&
        g_boot.meta.class_value_size) {
        void *k = ui_fn<void *(*)(void *)>(g_boot.runtime.object_get_class)(o);
        void *type = k ? ui_fn<void *(*)(void *)>(g_boot.meta.class_get_type)(k) : nullptr;
        void *boxed = type ? ui_fn<void *(*)(void *)>(g_boot.meta.class_from_type)(type) : nullptr;
        if (boxed && ui_fn<bool (*)(void *)>(g_boot.meta.class_is_valuetype)(boxed)) {
            int align = 0;
            const int n = ui_fn<int (*)(void *, int *)>(g_boot.meta.class_value_size)(boxed, &align);
            if (n <= 0 || n > 8) return T{};
            size = static_cast<size_t>(n);
        }
    }
    T value{};
    if constexpr (std::is_same<T, bool>::value) {
        value = p != nullptr && *static_cast<const unsigned char *>(p) != 0 && size > 0;
    } else {
        std::memcpy(&value, p, size < sizeof(T) ? size : sizeof(T));
    }
    return value;
}

std::string ui_text(void *s) {
    if (!s) return {};
    if (ui_scene_transition_active(clock_ms())) return {};
    try {
        ui_ensure_boot();
        if (!g_boot.runtime.object_get_class || !g_boot.runtime.string_chars) return {};
        void *k = ui_klass(s);
        if (!k) return {};
        static void *string_class = nullptr;
        if (!string_class) string_class = ui_cls_or_null("System", "String");
        if (!string_class || k != string_class) return {};
        const auto length_fn = ui_fn<int (*)(void *)>(ui_exp("string_length"));
        const auto chars_fn = ui_fn<const uint16_t *(*)(void *)>(g_boot.runtime.string_chars);
        // Bounds-checked: null chars, bad length (> 256) or oversize data return empty.
        return pgr_text::managed_string(s, length_fn, chars_fn, 256);
    } catch (const UiFailure &) {
        return {};
    } catch (...) {
        return {};
    }
}

bool ui_alive(void *o) {
    if (!o || !g_boot_ready) return false;
    try {
        static void *m = nullptr;
        if (!m) m = ui_method(ui_cls("UnityEngine", "Object"), "op_Implicit", 1);
        if (!m) return false;
        void *args[] = {o};
        return ui_unbox<bool>(ui_invoke(m, nullptr, args));
    } catch (...) {
        return false;
    }
}

void *ui_type_object(void *k) {
    return ui_fn<void *(*)(void *)>(ui_exp("type_get_object"))(
        ui_fn<void *(*)(void *)>(g_boot.meta.class_get_type)(k));
}

UiRoot ui_find_active(void *k) {
    if (!k || !g_boot_ready) return UiRoot();
    static void *find = nullptr;
    if (!find) find = ui_method(ui_cls("UnityEngine", "Object"), "FindObjectsOfType", 1);
    void *args[] = {ui_type_object(k)};
    return UiRoot(ui_invoke(find, nullptr, args));
}

size_t ui_array_length(void *a) {
    if (!a) return 0;
    static size_t (*length_fn)(void *) = nullptr;
    if (!length_fn) length_fn = ui_fn<size_t (*)(void *)>(ui_exp("array_length"));
    const size_t n = length_fn(a);
    return n > 65536 ? 0 : n;
}

void *ui_element(void *a, size_t i) {
    if (!a || i >= ui_array_length(a)) return nullptr;
    return reinterpret_cast<void **>(static_cast<char *>(a) + 32)[i];
}

int32_t ui_gui_state(void *gui) {
    static void *f = nullptr;
    if (!f) f = ui_field_info(ui_cls("Niantic.Holoholo.NUI", "GuiController"), "currentState");
    return ui_read<int32_t>(gui, f);
}

UiRoot ui_screen(void *k, bool opening_too = false) {
    if (!k || !g_boot_ready) return UiRoot();
    static void *find = nullptr;
    if (!find) find = ui_method(ui_cls("UnityEngine", "Resources"), "FindObjectsOfTypeAll", 1);
    void *args[] = {ui_type_object(k)};
    UiRoot arr(ui_invoke(find, nullptr, args));
    if (!arr) return UiRoot();
    const size_t n = ui_array_length(arr.get());
    for (size_t i = 0; i < n && i < 16; ++i) {
        void *o = ui_element(arr.get(), i);
        if (!o || !ui_alive(o)) continue;
        const int32_t state = ui_gui_state(o);
        if (state == 2 || (opening_too && state == 1)) return UiRoot(o);
    }
    return UiRoot();
}

UiRoot ui_live(void *k) {
    UiRoot arr = ui_find_active(k);
    if (!arr) return UiRoot();
    const size_t n = ui_array_length(arr.get());
    for (size_t i = 0; i < n && i < 16; ++i) {
        void *o = ui_element(arr.get(), i);
        if (o && ui_alive(o)) return UiRoot(o);
    }
    return UiRoot();
}

bool ui_parse_id_text(const std::string &text, int64_t &out) {
    int64_t value = 0;
    bool digits = false;
    for (char c : text) {
        if (c >= '0' && c <= '9') {
            if (value > 1000000000LL) return false;
            value = value * 10 + (c - '0');
            digits = true;
        } else if (digits) {
            break;
        } else if (c != ' ' && c != '\t' && c != '"') {
            return false;
        }
    }
    if (!digits) return false;
    out = value;
    return true;
}

bool ui_field_number(void *o, void *field, int64_t &out) {
    if (!o || !field) return false;
    void *type = ui_fn<void *(*)(void *)>(g_boot.meta.field_get_type)(field);
    const std::string type_name = ui_typename(type);
    void *klass = ui_fn<void *(*)(void *)>(g_boot.meta.class_from_type)(type);
    const bool is_value = klass && ui_fn<bool (*)(void *)>(g_boot.meta.class_is_valuetype)(klass);
    if (!is_value) {
        void *ptr = ui_read<void *>(o, field);
        if (!ptr) return false;
        if (type_name == "System.String") return ui_parse_id_text(ui_text(ptr), out);
        return false;
    }
    int align = 0;
    const int size = ui_fn<int (*)(void *, int *)>(g_boot.meta.class_value_size)(klass, &align);
    // Only fixed-width scalar fields fit the 8-byte staging slot; larger value types
    // would overwrite the caller's stack if passed straight to field_get_value.
    if (size <= 0 || size > 8) return false;
    uint64_t raw = 0;
    ui_fn<void (*)(void *, void *, void *)>(g_boot.runtime.field_get_value)(o, field, &raw);
    if (size <= 4) out = static_cast<int64_t>(raw & 0xFFFFFFFFu);
    else out = static_cast<int64_t>(raw);
    return true;
}

bool ui_boxed_number(void *object, int64_t &out) {
    if (!object) return false;
    void *k = ui_klass(object);
    const std::string name = ui_typename(ui_fn<void *(*)(void *)>(g_boot.meta.class_get_type)(k));
    if (name == "System.String") return ui_parse_id_text(ui_text(object), out);
    if (name == "System.Int32" || name == "System.UInt32") {
        out = name == "System.Int32" ? int64_t(ui_unbox<int32_t>(object)) : int64_t(ui_unbox<uint32_t>(object));
        return true;
    }
    if (name == "System.Int64" || name == "System.UInt64") {
        out = name == "System.Int64" ? ui_unbox<int64_t>(object) : int64_t(ui_unbox<uint64_t>(object));
        return true;
    }
    if (ui_fn<bool (*)(void *)>(g_boot.meta.class_is_enum)(k)) {
        out = int64_t(ui_unbox<int32_t>(object));
        return true;
    }
    return false;
}

bool ui_object_league_id(void *object, int64_t &out) {
    if (!object) return false;
    if (ui_boxed_number(object, out)) return true;
    void *k = ui_klass(object);
    const char *methods[] = {"get_LeagueId", "get_leagueId", "get_Id", "get_TemplateId", "get_LeagueTemplateId"};
    for (const char *name : methods) {
        try {
            void *m = ui_method_or_null(k, name, 0);
            if (!m) continue;
            if (ui_boxed_number(ui_invoke(m, object), out)) return true;
        } catch (const UiFailure &) {
        }
    }
    try {
        auto next = ui_fn<void *(*)(void *, void **)>(ui_exp("class_get_fields"));
        auto field_name = ui_fn<const char *(*)(void *)>(ui_exp("field_get_name"));
        void *iter = nullptr;
        while (void *f = next(k, &iter)) {
            const char *name = field_name(f);
            if (!name) continue;
            if (std::strcmp(name, "LeagueId") != 0 && std::strcmp(name, "leagueId") != 0 &&
                std::strcmp(name, "Id") != 0 && std::strcmp(name, "id") != 0 &&
                std::strcmp(name, "TemplateId") != 0 && std::strcmp(name, "templateId") != 0) {
                continue;
            }
            if (ui_fn<int (*)(void *)>(g_boot.meta.field_get_flags)(f) & 0x10) continue;
            if (ui_field_number(object, f, out)) return true;
        }
    } catch (const UiFailure &) {
    }
    return false;
}

void ui_invoke_delegate(void *target, const char *what) {
    ui_require(target != nullptr, what);
    if (void *m = ui_method_or_null(ui_klass(target), "Invoke", 0)) {
        ui_invoke(m, target);
        return;
    }
    if (void *field = ui_find_field(ui_klass(target), "onClick")) {
        if (void *event = ui_read<void *>(target, field)) {
            if (void *m = ui_method_or_null(ui_klass(event), "Invoke", 0)) {
                ui_invoke(m, event);
                return;
            }
        }
    }
    throw UiFailure{what};
}

void ui_click_panel(void *panel) {
    ui_require(panel != nullptr, "league panel");
    void *klass = ui_klass(panel);
    // Primary path: the panel's serialized OnClick delegate field.
    if (void *field = ui_find_field(klass, "OnClick")) {
        try {
            if (void *handler = ui_read<void *>(panel, field)) {
                ui_invoke_delegate(handler, "OnClick");
                return;
            }
        } catch (const UiFailure &) {
        } catch (...) {
        }
    }
    // Fallback: the panel's background button (dailies.cpp presses leagueBackgroundButton).
    if (void *button_field = ui_find_field(klass, "leagueBackgroundButton")) {
        try {
            void *button = ui_read<void *>(panel, button_field);
            if (button && ui_alive(button)) {
                void *bk = ui_klass(button);
                const char *methods[] = {"Press", "OnClick", "OnClicked", "Click"};
                for (const char *name : methods) {
                    if (void *m = ui_method_or_null(bk, name, 0)) {
                        ui_invoke(m, button);
                        return;
                    }
                }
                if (void *oc = ui_find_field(bk, "onClick")) {
                    if (void *handler = ui_read<void *>(button, oc)) {
                        ui_invoke_delegate(handler, "onClick");
                        return;
                    }
                }
            }
        } catch (const UiFailure &) {
        } catch (...) {
        }
    }
    // Last fallback: a direct 0-arg handler on the panel itself.
    const char *panel_methods[] = {"Press", "OnClick", "OnClicked", "Click"};
    for (const char *name : panel_methods) {
        try {
            if (void *m = ui_method_or_null(klass, name, 0)) {
                ui_invoke(m, panel);
                return;
            }
        } catch (const UiFailure &) {
        } catch (...) {
        }
    }
    throw UiFailure{"OnClick"};
}

std::string ui_text_component_value(void *component) {
    if (!component || !ui_alive(component)) return {};
    if (ui_scene_transition_active(clock_ms())) return {};
    try {
        return ui_text(ui_call(component, "get_text"));
    } catch (const UiFailure &) {
    } catch (...) {
    }
    return {};
}

// Text of a component or any UnityEngine.UI.Text / TextMeshPro child, like dailies.cpp
// component_text(). Game builds rename the panel fields, but the label text component stays.
std::string ui_component_text(void *component) {
    if (!component || !ui_alive(component)) return {};
    std::string direct = ui_text_component_value(component);
    if (!direct.empty()) return direct;
    try {
        void *go = ui_call(component, "get_gameObject");
        void *target = go ? go : component;
        static const char *text_classes[][2] = {
            {"UnityEngine.UI", "Text"},
            {"TMPro", "TMP_Text"},
            {"TMPro", "TextMeshProUGUI"}};
        for (const auto &pair : text_classes) {
            void *k = ui_cls_or_null(pair[0], pair[1]);
            if (!k) continue;
            try {
                UiRoot type(ui_type_object(k));
                bool inactive = false;
                void *args[] = {type.get(), &inactive};
                if (void *m = ui_method_or_null(ui_klass(target), "GetComponentInChildren", 2)) {
                    std::string value = ui_text_component_value(ui_invoke(m, target, args));
                    if (!value.empty()) return value;
                }
                if (void *m = ui_method_or_null(ui_klass(target), "GetComponentInChildren", 1)) {
                    std::string value = ui_text_component_value(ui_invoke(m, target, args));
                    if (!value.empty()) return value;
                }
                if (void *m = ui_method_or_null(ui_klass(target), "GetComponentsInChildren", 2)) {
                    UiRoot arr(ui_invoke(m, target, args));
                    if (arr) {
                        const size_t n = ui_array_length(arr.get());
                        for (size_t i = 0; i < n && i < 16; ++i) {
                            std::string value = ui_text_component_value(ui_element(arr.get(), i));
                            if (!value.empty()) return value;
                        }
                    }
                }
                if (void *m = ui_method_or_null(ui_klass(target), "GetComponentsInChildren", 1)) {
                    UiRoot arr(ui_invoke(m, target, args));
                    if (arr) {
                        const size_t n = ui_array_length(arr.get());
                        for (size_t i = 0; i < n && i < 16; ++i) {
                            std::string value = ui_text_component_value(ui_element(arr.get(), i));
                            if (!value.empty()) return value;
                        }
                    }
                }
            } catch (const UiFailure &) {
            } catch (...) {
            }
        }
    } catch (...) {
    }
    return {};
}

std::string ui_text_field_or_component(void *object, void *field) {
    if (!object || !field) return {};
    try {
        const std::string type =
            ui_typename(ui_fn<void *(*)(void *)>(g_boot.meta.field_get_type)(field));
        void *value = ui_read<void *>(object, field);
        if (!value) return {};
        if (type == "System.String") return ui_text(value);
        return ui_component_text(value);
    } catch (const UiFailure &) {
        return {};
    } catch (...) {
        return {};
    }
}

std::string ui_panel_text(void *panel) {
    if (!panel) return {};
    try {
        const char *field_names[] = {"Text", "text", "Label", "label", "Title", "title",
                                    "leagueName", "LeagueName", "displayName", "DisplayName",
                                    "nameText", "NameText", "name", "Name"};
        for (const char *name : field_names) {
            void *field = ui_find_field(ui_klass(panel), name);
            if (!field) continue;
            std::string value = ui_text_field_or_component(panel, field);
            if (!value.empty()) return value;
        }
        std::string component = ui_component_text(panel);
        if (!component.empty()) return component;
        if (void *data_field = ui_find_field(ui_klass(panel), "data")) {
            void *data = ui_read<void *>(panel, data_field);
            if (data) {
                const char *data_names[] = {"displayName", "DisplayName", "name", "Name", "title", "Title"};
                for (const char *name : data_names) {
                    void *field = ui_find_field(ui_klass(data), name);
                    if (!field) continue;
                    std::string value = ui_text_field_or_component(data, field);
                    if (!value.empty()) return value;
                }
            }
        }
    } catch (const UiFailure &) {
    } catch (...) {
    }
    return {};
}

bool ui_object_active(void *o);

bool ui_panel_future(void *panel) {
    if (!panel) return true;
    void *field = ui_find_field(ui_klass(panel), "FutureLeague");
    if (!field) return false;
    int64_t value = 0;
    if (!ui_field_number(panel, field, value)) return false;
    return value != 0;
}

// True when a league panel is drawn as the active/selected card (highlight flag, selected
// child object, or IsSelected getter). Read-only; used to accept an already selected league
// instead of clicking it again and exhausting the click budget.
bool ui_panel_selected(void *panel) {
    if (!panel) return false;
    try {
        void *k = ui_klass(panel);
        const char *fields[] = {"selected", "isSelected", "Selected", "IsSelected", "m_Selected",
                                "_selected", "isActive", "active"};
        for (const char *name : fields) {
            void *field = ui_find_field(k, name);
            if (!field) continue;
            int64_t value = 0;
            if (ui_field_number(panel, field, value)) return value != 0;
            try {
                void *obj = ui_read<void *>(panel, field);
                if (obj && ui_object_active(obj)) return true;
            } catch (const UiFailure &) {
            }
        }
        const char *methods[] = {"get_IsSelected", "IsSelected", "get_Selected"};
        for (const char *name : methods) {
            void *m = ui_method_or_null(k, name, 0);
            if (!m) continue;
            try {
                if (ui_unbox<bool>(ui_invoke(m, panel))) return true;
            } catch (const UiFailure &) {
            } catch (...) {
            }
        }
        const char *visuals[] = {"selectionHighlight", "selectedHighlight", "selectionBorder",
                                 "selectedBorder", "checkmark", "Checkmark", "selectedIcon",
                                 "SelectedIcon", "activeIndicator"};
        for (const char *name : visuals) {
            void *field = ui_find_field(k, name);
            if (!field) continue;
            try {
                void *obj = ui_read<void *>(panel, field);
                if (obj && ui_object_active(obj)) return true;
            } catch (const UiFailure &) {
            }
        }
    } catch (...) {
    }
    return false;
}

bool ui_party_present() {
    try {
        void *cls = ui_cls_or_null("Niantic.Holoholo.Combat.PokemonPartyState", "CombatPokemonPartyWidget");
        return cls && bool(ui_live(cls));
    } catch (...) {
        return false;
    }
}

// True when the league widget already has a selected league id. This is read-only and is
// used to hard-block hub_back/Cancel once a league is selected.
bool ui_league_widget_selected() {
    try {
        void *cls = ui_cls_or_null("Niantic.Holoholo.Combat.LeagueState", "CombatLeagueWidget");
        if (!cls || !g_boot_ready) return false;
        UiRoot widget = ui_live(cls);
        if (!widget) return false;
        void *k = ui_klass(widget.get());
        const char *names[] = {"leagueId", "selectedLeagueId", "currentLeagueId"};
        for (const char *name : names) {
            void *field = ui_find_field(k, name);
            if (!field) continue;
            int64_t id = 0;
            if (ui_field_number(widget.get(), field, id) && id > 0) return true;
            try {
                void *value = ui_read<void *>(widget.get(), field);
                if (value && ui_object_league_id(value, id) && id > 0) return true;
            } catch (const UiFailure &) {
            } catch (...) {
            }
        }
    } catch (...) {
    }
    return false;
}

bool ui_battle_present() {
    try {
        const uint64_t now = clock_ms();
        if (ui_scene_transition_active(now)) return false;
        ui_ensure_boot();
        if (!g_boot.runtime.object_get_class) return false;
        void *cls = ui_cls_or_null("Niantic.Holoholo.Combat.UI", "CombatVNextGuiController");
        if (!cls) return false;
        return bool(ui_live(cls));
    } catch (const UiFailure &) {
        return false;
    } catch (...) {
        return false;
    }
}

// A manual leave/back/quit prompt (any open GUI whose name says quit, leave, surrender,
// abandon, confirm or pause) pauses auto taps so the user can leave the battle cleanly.
bool ui_manual_leave_prompt() {
    static uint64_t checked_at = 0;
    static bool cached = false;
    const uint64_t now = clock_ms();
    if (ui_scene_transition_active(now)) {
        checked_at = now;
        cached = false;
        return false;
    }
    if (checked_at && now >= checked_at && now - checked_at < 400) return cached;
    checked_at = now;
    cached = false;
    try {
        ui_ensure_boot();
        if (!g_boot.runtime.object_get_class) return false;
        static void *gui = nullptr;
        if (!gui) gui = ui_cls_or_null("Niantic.Holoholo.NUI", "GuiController");
        if (!gui) return false;
        static void *find = nullptr;
        if (!find) find = ui_method_or_null(ui_cls_or_null("UnityEngine", "Object"), "FindObjectsOfTypeAll", 1);
        if (!find) return false;
        void *args[] = {ui_type_object(gui)};
        UiRoot arr(ui_invoke(find, nullptr, args));
        if (!arr) return false;
        const size_t n = ui_array_length(arr.get());
        for (size_t i = 0; i < n && i < 64; ++i) {
            void *o = ui_element(arr.get(), i);
            if (!o || !ui_alive(o)) continue;
            int32_t state = 0;
            try {
                state = ui_gui_state(o);
            } catch (...) {
                continue;
            }
            if (state != 2) continue;
            std::string name = ui_object_type_name(o);
            if (name == "unknown" || name == "null") continue;
            for (char &c : name) c = char(std::tolower(static_cast<unsigned char>(c)));
            if (name.find("quit") != std::string::npos || name.find("leave") != std::string::npos ||
                name.find("surrender") != std::string::npos || name.find("abandon") != std::string::npos ||
                name.find("confirm") != std::string::npos || name.find("pause") != std::string::npos) {
                cached = true;
                break;
            }
        }
    } catch (...) {
        cached = false;
    }
    return cached;
}

bool ui_object_active(void *o) {
    if (!o || !ui_alive(o)) return false;
    try {
        void *k = ui_klass(o);
        void *go_cls = ui_cls_or_null("UnityEngine", "GameObject");
        if (go_cls && ui_fn<bool (*)(void *, void *)>(g_boot.meta.class_is_assignable_from)(go_cls, k)) {
            if (void *m = ui_method_or_null(k, "get_activeInHierarchy", 0))
                return ui_unbox<bool>(ui_invoke(m, o));
        }
        if (void *go = ui_call(o, "get_gameObject")) {
            if (void *m = ui_method_or_null(ui_klass(go), "get_activeInHierarchy", 0))
                return ui_unbox<bool>(ui_invoke(m, go));
        }
    } catch (const UiFailure &) {
    } catch (...) {
    }
    try {
        if (void *m = ui_method_or_null(ui_klass(o), "get_activeSelf", 0))
            return ui_unbox<bool>(ui_invoke(m, o));
    } catch (const UiFailure &) {
    }
    // Unknown component state must never look active (that would mark unlocked leagues locked).
    return false;
}

bool ui_read_int_list(void *list, std::vector<int> &out) {
    if (!list || out.size() > 256) return false;
    void *count_m = ui_method_or_null(ui_klass(list), "get_Count", 0);
    if (!count_m) return false;
    int count = 0;
    try { count = int(ui_unbox<int32_t>(ui_invoke(count_m, list))); } catch (const UiFailure &) { return false; }
    if (count <= 0 || count > 256) return false;
    void *item_m = ui_method_or_null(ui_klass(list), "get_Item", 1);
    if (!item_m) return false;
    bool any = false;
    for (int i = 0; i < count; ++i) {
        void *args[] = {&i};
        int64_t value = 0;
        try {
            void *item = ui_invoke(item_m, list, args);
            if (!item || !ui_boxed_number(item, value)) continue;
        } catch (const UiFailure &) {
            continue;
        }
        if (value > 0 && value < 100000) { out.push_back(int(value)); any = true; }
    }
    return any;
}

uint32_t ui_list_type_mask(void *list) {
    uint32_t mask = 0;
    if (!list) return 0;
    void *count_m = ui_method_or_null(ui_klass(list), "get_Count", 0);
    if (!count_m) return 0;
    const int count = int(ui_unbox<int32_t>(ui_invoke(count_m, list)));
    if (count <= 0 || count > 32) return 0;
    for (int i = 0; i < count; ++i) {
        void *args[] = {&i};
        int64_t value = 0;
        try {
            void *item = ui_invoke(ui_method(ui_klass(list), "get_Item", 1), list, args);
            if (!item || !ui_boxed_number(item, value)) continue;
        } catch (const UiFailure &) {
            continue;
        }
        mask |= pgr_gbl_league::type_bit(int(value));
    }
    return mask;
}

// Reads live CombatLeague rule fields where exposed. Every field is optional: missing fields keep
// the fallback parser's answers.
void ui_read_rule_fields(void *object, pgr_gbl_league::LeagueInfo &info, int depth = 0) {
    if (!object || depth > 2) return;
    void *k = nullptr;
    try { k = ui_klass(object); } catch (const UiFailure &) { return; }
    auto next = reinterpret_cast<void *(*)(void *, void **)>(dlsym(g_boot.handle, "il2cpp_class_get_fields"));
    auto field_name = reinterpret_cast<const char *(*)(void *)>(dlsym(g_boot.handle, "il2cpp_field_get_name"));
    if (!next) {
        static bool warned = false;
        if (!warned && __android_log_print) {
            warned = true;
            __android_log_print(4, "PGRazorGBL", "op=LeagueDiscovery field-iteration-unavailable; using known-name probes");
        }
    }
    std::vector<void *> children;
    if (next) {
        void *iter = nullptr;
        try {
            while (void *f = next(k, &iter)) {
                if (ui_fn<int (*)(void *)>(g_boot.meta.field_get_flags)(f) & 0x10) continue;
                std::string name = field_name ? field_name(f) : "";
                if (name.empty()) continue;
                std::string lo = pgr_gbl_league::lower(name);
                void *type = ui_fn<void *(*)(void *)>(g_boot.meta.field_get_type)(f);
                std::string type_name;
                try { type_name = ui_typename(type); } catch (const UiFailure &) { continue; }
                const bool numeric = type_name == "System.Int32" || type_name == "System.UInt32" ||
                                     type_name == "System.Int64" || type_name == "System.UInt64" ||
                                     type_name == "System.Boolean";
                const bool list = type_name.find("List") != std::string::npos ||
                                  type_name.find("RepeatedField") != std::string::npos;
                void *type_class = nullptr;
                try { type_class = ui_fn<void *(*)(void *)>(g_boot.meta.class_from_type)(type); } catch (const UiFailure &) {}
                const bool value_type = type_class &&
                    ui_fn<bool (*)(void *)>(g_boot.meta.class_is_valuetype)(type_class);
                if (type_name == "System.String" || type_name == "System.Object") {
                    // Reference scalars are never rule containers.
                }
                int64_t number = 0;
                const bool have_number = numeric && ui_field_number(object, f, number);
                if ((lo.find("maxcp") != std::string::npos || lo.find("cpcap") != std::string::npos ||
                     lo.find("cplimit") != std::string::npos ||
                     (lo.find("cp") != std::string::npos &&
                      (lo.find("max") != std::string::npos || lo.find("cap") != std::string::npos ||
                       lo.find("limit") != std::string::npos))) && have_number && number > 0 && number <= 100000) {
                    info.cp_cap = int(number);
                    info.cp_cap_known = true;
                    info.rules_from_metadata = true;
                } else if (lo.find("mega") != std::string::npos &&
                           (lo.find("allow") != std::string::npos || lo.find("enable") != std::string::npos ||
                            lo.find("legal") != std::string::npos) && have_number) {
                    info.mega_allowed = number != 0;
                    info.rules_from_metadata = true;
                } else if (lo.find("unique") != std::string::npos && have_number) {
                    info.unique_species = number != 0;
                } else if ((lo.find("ban") != std::string::npos || lo.find("exclude") != std::string::npos ||
                            lo.find("forbid") != std::string::npos) &&
                           (lo.find("species") != std::string::npos || lo.find("pokemon") != std::string::npos ||
                            lo.find("dex") != std::string::npos || lo.find("form") != std::string::npos)) {
                    std::vector<int> &target = lo.find("form") != std::string::npos ? info.banned_forms : info.banned_species;
                    if (list) {
                        void *value = nullptr;
                        try { value = ui_read<void *>(object, f); } catch (const UiFailure &) {}
                        if (ui_read_int_list(value, target)) info.rules_from_metadata = true;
                    } else if (have_number && number > 0 && number < 100000) {
                        target.push_back(int(number));
                        info.rules_from_metadata = true;
                    }
                } else if (lo.find("allow") != std::string::npos && lo.find("type") != std::string::npos) {
                    if (list) {
                        void *value = ui_read<void *>(object, f);
                        const uint32_t mask = ui_list_type_mask(value);
                        if (mask) { info.allowed_mask = mask; info.rules_from_metadata = true; }
                    } else if (have_number) {
                        uint32_t mask = uint32_t(number);
                        // A compact enum list can be a repeating uint; accept it as a mask.
                        if (mask) { info.allowed_mask = mask; info.rules_from_metadata = true; }
                    }
                } else if ((lo.find("ban") != std::string::npos || lo.find("exclude") != std::string::npos) &&
                           lo.find("type") != std::string::npos) {
                    if (list) {
                        void *value = ui_read<void *>(object, f);
                        const uint32_t mask = ui_list_type_mask(value);
                        if (mask) { info.banned_mask = mask; info.rules_from_metadata = true; }
                    } else if (have_number) {
                        uint32_t mask = uint32_t(number);
                        if (mask) { info.banned_mask = mask; info.rules_from_metadata = true; }
                    }
                } else if (lo == "data" || lo == "league" || lo == "proto" || lo == "leaguedata" ||
                           lo == "leaguemeta" || lo == "rules" || type_name.find("CombatLeague") != std::string::npos) {
                    if (!numeric && !list && !value_type && type_name != "System.String") {
                        try { if (void *child = ui_read<void *>(object, f)) children.push_back(child); }
                        catch (const UiFailure &) {}
                    }
                }
            }
        } catch (const UiFailure &) {
        }
    }
    // Known-name probes for builds where field iteration fails.
    if (info.cp_cap <= 0) {
        const char *cp_names[] = {"maxCp", "maxCP", "MaxCp", "cpCap", "CpCap", "cpLimit", "CpLimit"};
        for (const char *name : cp_names) {
            void *f = ui_find_field(k, name);
            int64_t number = 0;
            if (f && ui_field_number(object, f, number) && number > 0 && number <= 100000) {
                info.cp_cap = int(number);
                info.rules_from_metadata = true;
                break;
            }
        }
    }
    if (!info.mega_allowed) {
        const char *mega_names[] = {"megaAllowed", "allowMega", "megaEnable", "MegaAllowed", "megaEvolvedAllowed"};
        for (const char *name : mega_names) {
            void *f = ui_find_field(k, name);
            int64_t number = 0;
            if (f && ui_field_number(object, f, number)) {
                info.mega_allowed = number != 0;
                info.rules_from_metadata = true;
                break;
            }
        }
    }
    if (info.banned_species.empty()) {
        const char *names[] = {"bannedSpecies", "bannedSpecies_", "bannedPokemon", "bannedPokemon_", "bannedDex", "bannedPokedex"};
        for (const char *name : names) {
            void *f = ui_find_field(k, name);
            if (!f) continue;
            try {
                const std::string type = ui_typename(ui_fn<void *(*)(void *)>(g_boot.meta.field_get_type)(f));
                if (type.find("List") != std::string::npos || type.find("RepeatedField") != std::string::npos ||
                    type.find("[]") != std::string::npos) {
                    void *value = ui_read<void *>(object, f);
                    if (ui_read_int_list(value, info.banned_species)) { info.rules_from_metadata = true; break; }
                } else {
                    int64_t number = 0;
                    if (ui_field_number(object, f, number) && number > 0) {
                        info.banned_species.push_back(int(number));
                        info.rules_from_metadata = true;
                        break;
                    }
                }
            } catch (const UiFailure &) {
            }
        }
    }
    if (info.banned_forms.empty()) {
        const char *names[] = {"bannedForms", "bannedForms_", "bannedForm", "bannedForm_", "excludedForms"};
        for (const char *name : names) {
            void *f = ui_find_field(k, name);
            if (!f) continue;
            try {
                const std::string type = ui_typename(ui_fn<void *(*)(void *)>(g_boot.meta.field_get_type)(f));
                if (type.find("List") != std::string::npos || type.find("RepeatedField") != std::string::npos ||
                    type.find("[]") != std::string::npos) {
                    void *value = ui_read<void *>(object, f);
                    if (ui_read_int_list(value, info.banned_forms)) { info.rules_from_metadata = true; break; }
                } else {
                    int64_t number = 0;
                    if (ui_field_number(object, f, number) && number > 0) {
                        info.banned_forms.push_back(int(number));
                        info.rules_from_metadata = true;
                        break;
                    }
                }
            } catch (const UiFailure &) {
            }
        }
    }
    for (void *child : children) ui_read_rule_fields(child, info, depth + 1);
}

std::string ui_json_escape(const std::string &text) {
    std::string out;
    for (char c : text) {
        if (c == '"' || c == '\\') out += '\\';
        if (c >= 32) out += c;
    }
    return out;
}

std::string ui_json_int_array(const std::vector<int> &values) {
    std::string out;
    for (size_t i = 0; i < values.size(); ++i) {
        if (i) out += ",";
        out += std::to_string(values[i]);
    }
    return out;
}

void ui_publish_leagues(const pgr_gbl_league::LeagueInfo *leagues, int count, int selected,
                        pgr_gbl_league::LeagueTab tab) {
    const std::string summary = pgr_gbl_league::leagues_summary(leagues, count, selected);
    std::string json = "{\"summary\":\"" + ui_json_escape(summary) + "\",\"selectedTab\":\"" +
                       pgr_gbl_league::league_tab_name(tab) + "\",\"leagues\":[";
    for (int i = 0; i < count; ++i) {
        if (i) json += ",";
        const auto &l = leagues[i];
        json += "{\"label\":\"" + ui_json_escape(l.label) + "\",\"id\":" +
                std::to_string(l.league_id) + ",\"cpCap\":" + std::to_string(l.cp_cap) +
                ",\"megaAllowed\":" + (l.mega_allowed ? "true" : "false") +
                ",\"allowedTypes\":" + std::to_string(l.allowed_mask) +
                ",\"bannedTypes\":" + std::to_string(l.banned_mask) +
                ",\"bannedSpecies\":[" + ui_json_int_array(l.banned_species) + "]" +
                ",\"bannedForms\":[" + ui_json_int_array(l.banned_forms) + "]" +
                ",\"uniqueSpecies\":" + (l.unique_species ? "true" : "false") +
                ",\"open\":" + ((!l.locked && l.interactable && !l.future) ? "true" : "false") +
                ",\"priority\":" + std::to_string(l.priority) +
                ",\"metadata\":" + (l.rules_from_metadata ? "true" : "false") + "}";
    }
    json += "]}";
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(g_ui_mu);
        if (g_league_summary != summary || g_league_json != json) {
            g_league_summary = summary;
            g_league_json = json;
            changed = g_last_league_log != summary;
            if (changed) g_last_league_log = summary;
        }
    }
    if (changed && __android_log_print) {
        __android_log_print(4, "PGRazorGBL", "op=LeagueDiscovery selected=%d leagues=%s", selected,
                            summary.c_str());
    }
}

// Bounded scroll of the visible league ScrollRect so off-screen cup/league cards can be found.
bool ui_scroll_leagues() {
    try {
        void *scroll_cls = ui_cls("UnityEngine.UI", "ScrollRect");
        UiRoot scroll = ui_live(scroll_cls);
        if (!scroll) return false;
        void *obj = scroll.get();
        void *klass = ui_klass(obj);
        const char *names[] = {"m_VerticalNormalizedPosition", "verticalNormalizedPosition"};
        for (const char *name : names) {
            void *field = nullptr;
            try {
                field = ui_find_field(klass, name);
            } catch (const UiFailure &) {
                field = nullptr;
            }
            if (field && g_boot.runtime.field_get_value && g_boot.runtime.field_set_value) {
                float cur = 0.0f;
                ui_fn<void (*)(void *, void *, void *)>(g_boot.runtime.field_get_value)(obj, field, &cur);
                float next = cur > 0.2f ? cur - 0.4f : 1.0f;
                ui_fn<void (*)(void *, void *, void *)>(g_boot.runtime.field_set_value)(obj, field, &next);
                return true;
            }
        }
        void *method = nullptr;
        try {
            method = ui_method_or_null(klass, "set_verticalNormalizedPosition", 1);
        } catch (const UiFailure &) {
            method = nullptr;
        }
        if (method) {
            float next = 0.0f;
            void *args[] = {&next};
            ui_invoke(method, obj, args);
            return true;
        }
    } catch (const UiFailure &) {
    } catch (...) {
    }
    return false;
}

struct LeagueFallbackPlan {
    const char *stage = "league_no_panels";
    bool scroll = false;
    bool hub_retry = false;
    bool reset_clicks = false;
};

// AUTO (rotation) with every discovered league panel locked/future/disabled: bounded scroll
// retries, then a Battle hub / VsSeeker re-entry instead of spinning on league_no_panels.
// Explicit lock/future checks stay intact: no disabled panel is ever clicked.
LeagueFallbackPlan plan_league_no_panels_locked(uint64_t now, int panels, int disabled) {
    LeagueFallbackPlan plan;
    if (panels <= 0 || disabled < panels) return plan;
    if (g_league_no_panels_ms && now >= g_league_no_panels_ms &&
        now - g_league_no_panels_ms < kLeagueNoPanelsMinGapMs)
        return plan;
    if (g_league_no_panels_streak < kLeagueNoPanelsHubAfter) {
        ++g_league_no_panels_streak;
        g_league_no_panels_ms = now;
        plan.reset_clicks = true;
        if (g_league_scroll_attempts < 6 &&
            (!g_league_scroll_ms || now < g_league_scroll_ms || now - g_league_scroll_ms >= 650)) {
            ++g_league_scroll_attempts;
            g_league_scroll_ms = now;
            plan.scroll = true;
            plan.stage = "league_no_open_scroll";
        }
        return plan;
    }
    g_league_no_panels_streak = 0;
    g_league_no_panels_ms = now;
    g_league_scroll_attempts = 0;
    g_league_scroll_ms = 0;
    g_league_pause_reason.clear();
    plan.reset_clicks = true;
    plan.hub_retry = true;
    plan.stage = "league_hub_retry";
    return plan;
}

std::string ui_setup_league(uint64_t now) {
    if (ui_scene_transition_active(now)) return {};
    void *widget_cls = ui_cls_or_null("Niantic.Holoholo.Combat.LeagueState", "CombatLeagueWidget");
    UiRoot widget = widget_cls ? ui_live(widget_cls) : UiRoot();
    if (!widget) {
        std::lock_guard<std::mutex> lock(g_ui_mu);
        g_ui_league_clicks = 0;
        g_ui_league_clicked = 0;
        g_league_no_panels_streak = 0;
        g_league_no_panels_ms = 0;
        return {};
    }
    int64_t current = 0;
    bool have_current = false;
    if (void *field = ui_find_field(ui_klass(widget.get()), "leagueId")) {
        have_current = ui_field_number(widget.get(), field, current);
        if (!have_current) {
            void *value = ui_read<void *>(widget.get(), field);
            have_current = ui_object_league_id(value, current);
        }
    }

    void *panel_cls = ui_cls_or_null("Niantic.Holoholo.Combat.LeagueState", "CombatLeaguePanel");
    UiRoot panels = panel_cls ? ui_find_active(panel_cls) : UiRoot();
    pgr_gbl_league::LeagueInfo leagues[16];
    void *panel_ptrs[16] = {nullptr};
    int count = 0;
    int selected = -1;
    int fallback_index = -1;
    bool preserve_current = false;
    bool used_fallback = false;
    pgr_gbl_league::LeagueTab tab = pgr_gbl_league::LeagueTab::AUTO;
    bool pinned_team = false;
    const char *pin_reason = "auto";
    pgr_gbl_league::LeagueInfo cached_active;
    bool have_cached_active = false;
    {
        std::lock_guard<std::mutex> lock(g_ui_mu);
        tab = g_league_tab;
        pinned_team = pgr_gbl_league::team_is_pinned(g_team_prefs);
        pin_reason = pgr_gbl_league::team_pin_reason(g_team_prefs);
        have_cached_active = g_active_league_valid;
        if (have_cached_active) cached_active = g_active_league;
    }
    if (panels) {
        const size_t n = ui_array_length(panels.get());
        for (size_t i = 0; i < n && i < 16 && count < 16; ++i) {
            void *panel = ui_element(panels.get(), i);
            if (!panel || !ui_alive(panel)) continue;
            pgr_gbl_league::LeagueInfo info;
            info.label = ui_panel_text(panel);
            if (info.label.empty()) {
                const char *name_fields[] = {"displayName", "DisplayName", "name", "Name", "title", "Title"};
                for (const char *name : name_fields) {
                    void *f = ui_find_field(ui_klass(panel), name);
                    if (!f) continue;
                    info.label = ui_text_field_or_component(panel, f);
                    if (!info.label.empty()) break;
                }
            }
            info.future = ui_panel_future(panel);
            info.selected = ui_panel_selected(panel);
            if (void *lock_icon = ui_find_field(ui_klass(panel), "leagueLockIcon")) {
                try {
                    void *icon = ui_read<void *>(panel, lock_icon);
                    if (icon && ui_object_active(icon)) info.locked = true;
                } catch (const UiFailure &) {
                }
            }
            if (void *button_field = ui_find_field(ui_klass(panel), "leagueBackgroundButton")) {
                try {
                    void *button = ui_read<void *>(panel, button_field);
                    if (!button || !ui_alive(button)) info.interactable = false;
                    else if (void *m = ui_method_or_null(ui_klass(button), "IsInteractable", 0))
                        info.interactable = ui_unbox<bool>(ui_invoke(m, button));
                } catch (const UiFailure &) {
                }
            }
            int64_t id = 0;
            if (void *data_field = ui_find_field(ui_klass(panel), "data")) {
                try {
                    void *data = ui_read<void *>(panel, data_field);
                    if (ui_object_league_id(data, id)) info.league_id = id;
                    if (data) ui_read_rule_fields(data, info);
                } catch (const UiFailure &) {
                }
            }
            if (void *id_field = ui_find_field(ui_klass(panel), "leagueId")) {
                int64_t palette_id = 0;
                if (ui_field_number(panel, id_field, palette_id)) {
                    if (!info.league_id) info.league_id = palette_id;
                } else {
                    try {
                        void *value = ui_read<void *>(panel, id_field);
                        if (!info.league_id && ui_object_league_id(value, palette_id)) info.league_id = palette_id;
                    } catch (const UiFailure &) {
                    }
                }
            }
            ui_read_rule_fields(panel, info);
            pgr_gbl_league::finalize(info);
            leagues[count] = info;
            panel_ptrs[count] = panel;
            ++count;
        }
        const pgr_gbl_league::LeagueTabPick pick =
            pgr_gbl_league::pick_league_panel(leagues, count, tab, have_current, current);
        selected = pick.index;
        preserve_current = pick.preserve_current;
        if (pick.fallback) {
            fallback_index = pick.index;
            selected = -1;  // try to reveal the chosen league before rotating
        }
        // Already active/selected guard: if the requested league/tab is already selected in
        // the game (by selected highlight, current widget id, or a matching label for zero-id
        // cup panels such as "*Great League: Mega Edition"), accept it and advance instead of
        // clicking the same card until the click budget pauses with "click retries exhausted".
        const int picked_index = selected >= 0 ? selected : fallback_index;
        const int active_panel = pgr_gbl_league::active_league_panel_index(
            leagues, count, tab, have_current, current, have_cached_active, cached_active);
        const bool accept_active =
            active_panel >= 0 &&
            (tab != pgr_gbl_league::LeagueTab::AUTO || picked_index < 0 ||
             active_panel == picked_index || !have_current ||
             (leagues[active_panel].selected && picked_index >= 0 &&
              pgr_gbl_league::league_label_matches(leagues[active_panel].label,
                                                   leagues[picked_index].label)));
        if (accept_active) {
            {
                std::lock_guard<std::mutex> lock(g_ui_mu);
                g_active_league = leagues[active_panel];
                g_active_league_valid = true;
                g_league_selected_latched = true;
                g_ui_league_clicks = 0;
                g_ui_league_clicked = 0;
                g_league_scroll_attempts = 0;
                g_league_scroll_ms = 0;
                g_league_no_panels_streak = 0;
                g_league_no_panels_ms = 0;
                g_league_pause_reason.clear();
            }
            if (__android_log_print)
                __android_log_print(4, "PGRazorGBL",
                                    "op=LeagueDiscovery status=already_selected tab=%s selected=%d "
                                    "label=%s id=%lld picked=%d clicks=0",
                                    pgr_gbl_league::league_tab_name(tab), active_panel,
                                    leagues[active_panel].label.c_str(),
                                    static_cast<long long>(leagues[active_panel].league_id),
                                    picked_index);
            return "league_selected";
        }
        if (count > 0) {
            ui_publish_leagues(leagues, count, selected >= 0 ? selected : fallback_index, tab);
            int active = selected >= 0 ? selected : fallback_index;
            if (have_current) {
                for (int i = 0; i < count; ++i) {
                    if (leagues[i].league_id && leagues[i].league_id == current) { active = i; break; }
                }
            }
            if (active >= 0) {
                std::lock_guard<std::mutex> lock(g_ui_mu);
                g_active_league = leagues[active];
                g_active_league_valid = true;
            }
        }
    }
    // Pre-made / pinned party: keep the league already selected in the game (no AUTO
    // rotation, no tab switch) and go straight to validating the current party. Only when
    // the hub has no league selected yet do the normal selection steps run below.
    if (pinned_team && have_current && current > 0) {
        {
            std::lock_guard<std::mutex> lock(g_ui_mu);
            g_league_selected_latched = true;
            g_ui_league_clicks = 0;
            g_ui_league_clicked = 0;
            g_league_scroll_attempts = 0;
            g_league_scroll_ms = 0;
            g_league_no_panels_streak = 0;
            g_league_no_panels_ms = 0;
            g_league_pause_reason.clear();
        }
        log_ui_status_throttled("LeagueDiscovery", "preserved", pin_reason, 0);
        return {};
    }
    // The chosen league is already selected: accept it and continue to party/queue
    // without clicking a different league/cup in the same tab. For an explicit standard
    // tab, also accept a selected edition variant (Mega/Holiday) whose normalized tier
    // or CP cap matches, even if its panel flips to disabled after selection.
    bool current_matches_tab = false;
    if (tab != pgr_gbl_league::LeagueTab::AUTO && have_current && current > 0) {
        for (int i = 0; i < count; ++i) {
            if (leagues[i].league_id && leagues[i].league_id == current &&
                pgr_gbl_league::matches_tab(leagues[i], tab)) {
                current_matches_tab = true;
                break;
            }
        }
        if (!current_matches_tab) {
            pgr_gbl_league::LeagueInfo cached;
            bool cached_ok = false;
            {
                std::lock_guard<std::mutex> lock(g_ui_mu);
                cached_ok = g_active_league_valid && g_active_league.league_id == current;
                if (cached_ok) cached = g_active_league;
            }
            if (cached_ok && pgr_gbl_league::matches_tab(cached, tab)) current_matches_tab = true;
        }
    }
    const bool selected_is_current = selected >= 0 && have_current && leagues[selected].league_id &&
                                     current == leagues[selected].league_id;
    if (preserve_current || (selected_is_current && tab == pgr_gbl_league::LeagueTab::AUTO) ||
        current_matches_tab) {
        std::lock_guard<std::mutex> lock(g_ui_mu);
        g_league_selected_latched = true;
        g_ui_league_clicks = 0;
        g_ui_league_clicked = 0;
        g_league_scroll_attempts = 0;
        g_league_scroll_ms = 0;
        g_league_no_panels_streak = 0;
        g_league_no_panels_ms = 0;
        g_league_pause_reason.clear();
        return {};
    }
    if (count == 0 && !have_current) return "league_loading";
    if (count == 0 && have_current) {
        if (tab == pgr_gbl_league::LeagueTab::AUTO) return {};  // keep current
        // Explicit choice with no panels exposed: accept the currently selected league only
        // when the last discovery proves it matches the chosen tab; otherwise wait for load.
        pgr_gbl_league::LeagueInfo cached;
        bool cached_ok = false;
        {
            std::lock_guard<std::mutex> lock(g_ui_mu);
            cached_ok = g_active_league_valid && g_active_league.league_id == current;
            if (cached_ok) cached = g_active_league;
        }
        if (cached_ok && pgr_gbl_league::league_is_open(cached) &&
            pgr_gbl_league::matches_tab(cached, tab)) {
            std::lock_guard<std::mutex> lock(g_ui_mu);
            g_league_scroll_attempts = 0;
            g_league_scroll_ms = 0;
            g_league_pause_reason.clear();
            return {};
        }
        return "league_loading";
    }

    if (selected < 0) {
        if (tab != pgr_gbl_league::LeagueTab::AUTO) {
            // Chosen league/cup card is not visible: try one bounded scroll to reveal an
            // off-screen card, then fall back to an open rotation pick (the chosen tab
            // preference stays stored) instead of pausing on the chosen tab.
            int attempt = 0;
            bool scroll_allowed = false;
            {
                std::lock_guard<std::mutex> lock(g_ui_mu);
                if (g_league_scroll_ms && now >= g_league_scroll_ms &&
                    now - g_league_scroll_ms < 650)
                    return "league_scroll_wait";
                if (g_league_scroll_attempts < 2) {
                    ++g_league_scroll_attempts;
                    g_league_scroll_ms = now;
                    attempt = g_league_scroll_attempts;
                    scroll_allowed = true;
                }
            }
            if (scroll_allowed) {
                const bool scrolled = ui_scroll_leagues();
                if (__android_log_print)
                    __android_log_print(4, "PGRazorGBL",
                                        "op=LeagueDiscovery status=scroll tab=%s attempt=%d visible=%d scrolled=%d",
                                        pgr_gbl_league::league_tab_name(tab), attempt, count,
                                        scrolled ? 1 : 0);
                if (scrolled) return "league_scroll";
            }
            if (fallback_index >= 0 && fallback_index < count &&
                pgr_gbl_league::league_is_open(leagues[fallback_index])) {
                selected = fallback_index;
                used_fallback = true;
                {
                    std::lock_guard<std::mutex> lock(g_ui_mu);
                    g_league_scroll_attempts = 0;
                    g_league_pause_reason.clear();
                }
                if (__android_log_print)
                    __android_log_print(4, "PGRazorGBL",
                                        "op=LeagueDiscovery status=fallback tab=%s reason=chosen_unavailable "
                                        "selected=%d label=%s id=%lld",
                                        pgr_gbl_league::league_tab_name(tab), selected,
                                        leagues[selected].label.c_str(),
                                        static_cast<long long>(leagues[selected].league_id));
            } else if (count > 0) {
                // No open league at all: bounded scroll + hub re-entry (same safe path as
                // AUTO) instead of stalling silently on the chosen tab.
                LeagueFallbackPlan plan;
                {
                    std::lock_guard<std::mutex> lock(g_ui_mu);
                    prune_league_click_state_locked(now);
                    plan = plan_league_no_panels_locked(now, count, count);
                }
                if (plan.scroll) {
                    const bool scrolled = ui_scroll_leagues();
                    if (__android_log_print)
                        __android_log_print(4, "PGRazorGBL",
                                            "op=LeagueDiscovery status=no_open_retry tab=%s panels=%d "
                                            "disabled=%d scroll=%d",
                                            pgr_gbl_league::league_tab_name(tab), count, count,
                                            scrolled ? 1 : 0);
                    return scrolled ? plan.stage : "league_no_panels";
                }
                if (plan.hub_retry) {
                    if (have_current && current > 0) {
                        // A league is already selected: never invoke hub_back/Cancel. Fall through
                        // so the party screen and Battle/queue button path can run.
                        {
                            std::lock_guard<std::mutex> lock(g_ui_mu);
                            g_league_selected_latched = true;
                        }
                        log_ui_status_throttled("LeagueDiscovery", "hub_back_blocked",
                                                "league_selected", 0);
                        return {};
                    }
                    if (__android_log_print)
                        __android_log_print(4, "PGRazorGBL",
                                            "op=LeagueDiscovery status=hub_retry tab=%s panels=%d disabled=%d",
                                            pgr_gbl_league::league_tab_name(tab), count, count);
                    return "league_hub_retry";
                }
                return plan.stage;
            } else {
                return "league_loading";
            }
        }
        if (tab == pgr_gbl_league::LeagueTab::AUTO && have_current && count == 0) return {};
        // AUTO rotation with discovered panels but none open (all locked/future/disabled):
        // bounded scroll + hub re-entry path instead of spinning on league_no_panels.
        if (tab == pgr_gbl_league::LeagueTab::AUTO && count > 0) {
            int disabled = 0;
            for (int i = 0; i < count; ++i) {
                if (leagues[i].locked || leagues[i].future || !leagues[i].interactable) ++disabled;
            }
            if (disabled >= count) {
                LeagueFallbackPlan plan;
                {
                    std::lock_guard<std::mutex> lock(g_ui_mu);
                    prune_league_click_state_locked(now);
                    plan = plan_league_no_panels_locked(now, count, disabled);
                }
                if (plan.scroll) {
                    const bool scrolled = ui_scroll_leagues();
                    if (__android_log_print)
                        __android_log_print(4, "PGRazorGBL",
                                            "op=LeagueDiscovery status=no_open_retry tab=auto panels=%d "
                                            "disabled=%d scroll=%d",
                                            count, disabled, scrolled ? 1 : 0);
                    return scrolled ? "league_no_open_scroll" : "league_no_panels";
                }
                if (plan.hub_retry) {
                    if (have_current && current > 0) {
                        {
                            std::lock_guard<std::mutex> lock(g_ui_mu);
                            g_league_selected_latched = true;
                        }
                        log_ui_status_throttled("LeagueDiscovery", "hub_back_blocked",
                                                "league_selected", 0);
                        return {};
                    }
                    if (__android_log_print)
                        __android_log_print(4, "PGRazorGBL",
                                            "op=LeagueDiscovery status=hub_retry tab=auto panels=%d disabled=%d",
                                            count, disabled);
                    return "league_hub_retry";
                }
                if (__android_log_print)
                    __android_log_print(4, "PGRazorGBL",
                                        "op=LeagueDiscovery status=no_open_panels tab=auto panels=%d "
                                        "disabled=%d unlimited_wait=0",
                                        count, disabled);
                return plan.stage;
            }
        }
    }

    bool can_click = true;
    {
        std::lock_guard<std::mutex> lock(g_ui_mu);
        prune_league_click_state_locked(now);
        if (g_ui_league_clicked && now >= g_ui_league_clicked && now - g_ui_league_clicked < 1200) {
            return "league_pick_pending";
        }
        if (g_ui_league_clicks >= 3) can_click = false;
    }
    if (!can_click) {
        std::lock_guard<std::mutex> lock(g_ui_mu);
        if (g_league_pause_reason.empty()) {
            g_league_pause_reason = "league click retries exhausted";
            if (__android_log_print)
                __android_log_print(4, "PGRazorGBL",
                                    "op=LeagueDiscovery status=paused tab=%s reason=click retries exhausted clicks=%d",
                                    pgr_gbl_league::league_tab_name(tab), g_ui_league_clicks);
        }
        return "league_paused";
    }
    void *chosen = selected >= 0 ? panel_ptrs[selected] : nullptr;
    if (!chosen && tab == pgr_gbl_league::LeagueTab::AUTO) {
        for (int i = 0; i < count; ++i) {
            if (!leagues[i].locked && leagues[i].interactable && !leagues[i].future) {
                chosen = panel_ptrs[i];
                break;
            }
        }
    }
    if (!chosen) return tab == pgr_gbl_league::LeagueTab::AUTO ? "league_no_panels" : "league_paused";
    if (selected >= 0) {
        std::lock_guard<std::mutex> lock(g_ui_mu);
        g_active_league = leagues[selected];
        g_active_league_valid = true;
        g_league_scroll_attempts = 0;
        g_league_pause_reason.clear();
    }
    try {
        ui_click_panel(chosen);
    } catch (const UiFailure &failure) {
        const char *where = failure.where ? failure.where : "OnClick";
        {
            std::lock_guard<std::mutex> lock(g_ui_mu);
            if (g_ui_league_clicks < 3) ++g_ui_league_clicks;
            g_ui_league_clicked = now;
            g_league_pause_reason.clear();
        }
        if (__android_log_print)
            __android_log_print(4, "PGRazorGBL",
                                "op=LeagueDiscovery status=click_error tab=%s reason=%s selected=%d",
                                pgr_gbl_league::league_tab_name(tab), where, selected);
        return "league_click_retry";
    } catch (...) {
        {
            std::lock_guard<std::mutex> lock(g_ui_mu);
            if (g_ui_league_clicks < 3) ++g_ui_league_clicks;
            g_ui_league_clicked = now;
            g_league_pause_reason.clear();
        }
        if (__android_log_print)
            __android_log_print(4, "PGRazorGBL",
                                "op=LeagueDiscovery status=click_error tab=%s reason=exception selected=%d",
                                pgr_gbl_league::league_tab_name(tab), selected);
        return "league_click_retry";
    }
    ui_mark_scene_transition(now);
    {
        std::lock_guard<std::mutex> lock(g_ui_mu);
        ++g_ui_league_clicks;
        g_ui_league_clicked = now;
        g_league_no_panels_streak = 0;
        g_league_no_panels_ms = 0;
        g_league_selected_latched = true;
        reset_party_click_budget_locked();
    }
    if (__android_log_print) {
        const char *label = selected >= 0 ? leagues[selected].label.c_str() : "fallback";
        const long long id = selected >= 0 ? static_cast<long long>(leagues[selected].league_id) : 0;
        __android_log_print(4, "PGRazorGBL",
                            "op=LeagueDiscovery status=click tab=%s selected=%d label=%s id=%lld",
                            pgr_gbl_league::league_tab_name(tab), selected, label, id);
    }
    return selected >= 0 ? "league_selected" : "league_fallback_selected";
}


// Bounded recovery plan when no league back method can be invoked. Resets discovery latches
// for a clean re-query after an exponential backoff, and pauses after repeated recovery
// cycles so `no_back_method` can never spin indefinitely. Caller holds g_ui_mu.
struct LeagueHubWaitPlan {
    uint64_t backoff_ms = kLeagueHubBackholdMs;
    int attempts = 0;
    int recoveries = 0;
    bool recover = false;
    bool paused = false;
    const char *stage = "league_hub_wait";
};

LeagueHubWaitPlan plan_league_hub_wait_locked(bool back_method_found) {
    LeagueHubWaitPlan plan;
    if (back_method_found) {
        g_league_hub_wait_attempts = 0;
        g_league_hub_recoveries = 0;
        return plan;
    }
    if (g_league_hub_wait_attempts < 32) ++g_league_hub_wait_attempts;
    plan.attempts = g_league_hub_wait_attempts;
    // Exponential backoff: 900, 1800, 3600, 7200, capped at 12000 ms.
    uint64_t delay = kLeagueHubBackholdMs;
    for (int i = 1; i < plan.attempts && delay < kLeagueHubBackoffMaxMs; ++i) delay *= 2;
    plan.backoff_ms = std::min(delay, kLeagueHubBackoffMaxMs);
    if (g_league_hub_wait_attempts >= kLeagueHubRecoverAfter) {
        // Recovery: reset discovery/click latches so the next query starts fresh.
        g_league_no_panels_streak = 0;
        g_league_no_panels_ms = 0;
        g_league_scroll_attempts = 0;
        g_league_scroll_ms = 0;
        g_league_pause_reason.clear();
        g_ui_league_clicks = 0;
        g_ui_league_clicked = 0;
        g_league_hub_wait_attempts = 0;
        ++g_league_hub_recoveries;
        plan.recover = true;
        plan.stage = "league_recovery";
        if (g_league_hub_recoveries > kLeagueHubMaxRecoveries) {
            // Bounded: long pause before allowing another re-query cycle.
            plan.paused = true;
            plan.stage = "league_hub_paused";
            plan.backoff_ms = kLeagueHubPausedBackoffMs;
            g_league_hub_recoveries = 0;
            g_league_pause_reason = "hub back unavailable";
        }
    }
    plan.recoveries = g_league_hub_recoveries;
    return plan;
}

// Hard guard for league hub back/Cancel navigation. Back/Cancel must never run once a
// league is already selected, while the party/team screen is open, or during battle.
struct HubBackGuardState {
    bool league_selected = false;
    bool on_party_screen = false;
    bool in_battle = false;
};

bool hub_back_allowed(const HubBackGuardState &state) noexcept {
    return !state.league_selected && !state.on_party_screen && !state.in_battle;
}

const char *hub_back_block_reason(const HubBackGuardState &state) noexcept {
    if (state.in_battle) return "battle";
    if (state.on_party_screen) return "party_screen";
    if (state.league_selected) return "league_selected";
    return "allowed";
}

// Explicit back/close allow-list. Cancel/Dismiss/OnEscape are never used as a generic
// hub reset: CombatLeagueWidget.Cancel() pops the game's "Exit the Trainer Battle?" dialog.
bool hub_back_method_allowed(const char *target, const char *method) noexcept {
    (void)target;
    if (!method || !*method) return false;
    static const char *const allowed[] = {
        "OnBackButtonPressed", "BackButtonPressed", "OnBackPressed", "OnBackButton",
        "OnBackClicked", "BackPressed", "Back", "OnBack", "Close", "OnClose",
        "OnCloseButtonClicked", "OnCloseClicked", "CloseButtonPressed"
    };
    for (const char *name : allowed) {
        if (std::strcmp(method, name) == 0) return true;
    }
    return false;
}

bool contains_ci(const char *text, const char *needle) noexcept {
    if (!text || !needle || !*needle) return false;
    for (const char *p = text; *p; ++p) {
        const char *a = p;
        const char *b = needle;
        while (*a && *b) {
            const unsigned char ca = static_cast<unsigned char>(*a);
            const unsigned char cb = static_cast<unsigned char>(*b);
            const char la = char(ca >= 'A' && ca <= 'Z' ? ca + ('a' - 'A') : ca);
            const char lb = char(cb >= 'A' && cb <= 'Z' ? cb + ('a' - 'A') : cb);
            if (la != lb) break;
            ++a;
            ++b;
        }
        if (!*b) return true;
    }
    return false;
}

// Classification for the stray "Exit the Trainer Battle?" confirmation dialog. Outside an
// intentional AUTO_LOSS/forfeit, dismiss it with NO and never press YES/OK.
struct ExitDialogDecision {
    bool exit_dialog = false;
    bool dismiss_no = false;
    bool allow_yes = false;
};

ExitDialogDecision classify_exit_dialog(const char *title, bool intentional_forfeit) noexcept {
    ExitDialogDecision decision;
    if (!title || !*title) return decision;
    if (!(contains_ci(title, "exit") || contains_ci(title, "leave") ||
          contains_ci(title, "forfeit") || contains_ci(title, "quit")))
        return decision;
    if (!(contains_ci(title, "battle") || contains_ci(title, "trainer"))) return decision;
    decision.exit_dialog = true;
    decision.dismiss_no = !intentional_forfeit;
    decision.allow_yes = false;  // this path never presses YES/OK
    return decision;
}

// Bounded fallback when AUTO rotation finds every visible league panel locked/disabled:
// leave the stalled league screen through its own safe back/close handler so the normal
// Battle hub / VsSeeker entry runs again. Never clicks a disabled panel, never calls
// Cancel() on CombatLeagueWidget, and never navigates back on party/battle/selected states.
std::string ui_hub_retry(uint64_t token, uint64_t now) {
    HubBackGuardState guard;
    guard.in_battle = ui_battle_present();
    guard.on_party_screen = ui_party_present();
    guard.league_selected = ui_league_widget_selected();
    {
        std::lock_guard<std::mutex> lock(g_ui_mu);
        if (g_league_selected_latched || g_ui_stage == "league_selected" ||
            g_ui_stage == "league_fallback_selected" || g_ui_stage == "league_selected_wait" ||
            g_ui_stage == "league_click_retry" || g_ui_stage.rfind("party_", 0) == 0 ||
            g_ui_stage == "exit_dialog_no") {
            guard.league_selected = true;
        }
    }
    if (!hub_back_allowed(guard)) {
        log_ui_status_throttled("LeagueDiscovery", "hub_back_blocked",
                                hub_back_block_reason(guard), 0);
        return "league_hub_wait";
    }
    struct Target {
        const char *ns;
        const char *name;
    };
    static const Target targets[] = {
        {"Niantic.Holoholo.Combat.LeagueState", "CombatLeagueWidget"},
        {"Niantic.Holoholo.Combat.VsSeeker", "GoBattleLeagueEntryGuiController"},
        {"Niantic.Holoholo.Combat.VsSeeker", "VsSeekerGuiController"},
    };
    static const char *methods[] = {"OnBackButtonPressed", "BackButtonPressed", "OnBackPressed",
                                    "OnBackButton", "OnBackClicked", "BackPressed",
                                    "Back", "OnBack", "Close", "OnClose",
                                    "OnCloseButtonClicked", "OnCloseClicked", "CloseButtonPressed"};
    int objects_seen = 0;
    int methods_seen = 0;
    int invoke_failures = 0;
    for (const auto &target : targets) {
        void *cls = ui_cls_or_null(target.ns, target.name);
        if (!cls) continue;
        UiRoot obj = ui_screen(cls, true);
        if (!obj) obj = ui_live(cls);
        if (!obj) continue;
        ++objects_seen;
        for (const char *mname : methods) {
            if (!hub_back_method_allowed(target.name, mname)) continue;
            void *m = nullptr;
            try { m = ui_method_or_null(ui_klass(obj.get()), mname, 0); }
            catch (const UiFailure &) { m = nullptr; }
            if (!m) continue;
            ++methods_seen;
            bool invoked = false;
            try {
                ui_invoke(m, obj.get());
                invoked = true;
            } catch (const UiFailure &) {
                invoked = false;
            } catch (...) {
                invoked = false;
            }
            if (!invoked) {
                ++invoke_failures;
                continue;
            }
            ui_mark_scene_transition(now, 1400);
            {
                std::lock_guard<std::mutex> lock(g_ui_mu);
                reset_league_entry_latches_locked();
                plan_league_hub_wait_locked(true);
                if (++g_ui_hub_attempts >= 3) {
                    g_ui_hub_attempts = 0;
                    g_scene_transition_until.store(now + 2800, std::memory_order_release);
                }
            }
            if (__android_log_print)
                __android_log_print(4, "PGRazorGBL",
                                    "op=LeagueDiscovery status=hub_back target=%s method=%s",
                                    target.name, mname);
            (void)token;
            return "league_hub_back";
        }
    }
    const char *reason = objects_seen == 0 ? "no_controller" :
                         methods_seen == 0 ? "no_back_method" : "back_invoke_failed";
    LeagueHubWaitPlan plan;
    {
        std::lock_guard<std::mutex> lock(g_ui_mu);
        plan = plan_league_hub_wait_locked(false);
    }
    // Never spin silently when no matching controller/0-arg back method exists.
    log_ui_status_throttled("LeagueDiscovery", "hub_wait", reason, plan.attempts, invoke_failures);
    if (plan.recover && __android_log_print) {
        __android_log_print(4, "PGRazorGBL",
                            "op=LeagueDiscovery status=hub_recover reason=%s attempts=%d "
                            "recoveries=%d backoff_ms=%llu re-query=1",
                            reason, plan.attempts, plan.recoveries,
                            static_cast<unsigned long long>(plan.backoff_ms));
    }
    if (plan.paused && __android_log_print) {
        __android_log_print(4, "PGRazorGBL",
                            "op=LeagueDiscovery status=paused reason=%s retries=%d "
                            "recoveries=%d backoff_ms=%llu",
                            reason, plan.attempts, plan.recoveries,
                            static_cast<unsigned long long>(plan.backoff_ms));
    }
    ui_mark_scene_transition(now, plan.backoff_ms);
    return plan.stage;
}

// ----- Dynamic GBL team selection -----------------------------------------------------------
bool ui_current_league(pgr_gbl_league::LeagueInfo &out) {
    std::lock_guard<std::mutex> lock(g_ui_mu);
    if (!g_active_league_valid) return false;
    out = g_active_league;
    return true;
}

bool ui_read_int_field(void *o, const char *name, int &out) {
    if (!o) return false;
    try {
        void *f = ui_find_field(ui_klass(o), name);
        if (!f) return false;
        int64_t v = 0;
        if (!ui_field_number(o, f, v)) return false;
        out = int(v);
        return true;
    } catch (const UiFailure &) {
        return false;
    } catch (...) {
        return false;
    }
}

bool ui_read_bool_field(void *o, const char *name, bool &out) {
    int v = 0;
    if (!ui_read_int_field(o, name, v)) return false;
    out = v != 0;
    return true;
}

bool ui_read_u64_field(void *o, const char *name, uint64_t &out) {
    if (!o) return false;
    try {
        void *f = ui_find_field(ui_klass(o), name);
        if (!f) return false;
        out = ui_read<uint64_t>(o, f);
        return true;
    } catch (...) {
        return false;
    }
}

// Resolves a live game service interface from the scene context, exactly as the Purify and
// Smart Battle modules do. Uses the optional metadata handles provided by feature 56.
UiRoot ui_resolve_service(const char *ns, const char *name) {
    ui_ensure_boot();
    if (!g_metadata || g_metadata->version != 2u || g_metadata->size != sizeof(PgrSharedMetadataOutput))
        return {};
    void *map_class = const_cast<void *>(g_metadata->opt_handles[pgr_shared_meta::H_IL_MAP]);
    void *find_method = const_cast<void *>(g_metadata->opt_handles[pgr_shared_meta::H_IL_FIND_M]);
    void *container_method = const_cast<void *>(g_metadata->opt_handles[pgr_shared_meta::H_IL_CONTAINER_M]);
    void *resolve_method = const_cast<void *>(g_metadata->opt_handles[pgr_shared_meta::H_IL_RESOLVE_M]);
    if (!map_class || !find_method || !container_method || !resolve_method) return {};
    UiRoot map(pgr_scene_map(map_class, find_method));
    if (!map) return {};
    void *container_ex = nullptr;
    UiRoot container(ui_fn<void *(*)(void *, void *, void **, void **)>(g_boot.runtime.runtime_invoke)(
        container_method, map.get(), nullptr, &container_ex));
    if (container_ex || !container) return {};
    void *contract = ui_cls_or_null(ns, name);
    if (!contract) return {};
    UiRoot target(contract ? ui_type_object(contract) : nullptr);
    if (!target) return {};
    void *args[] = {target.get()};
    void *ex = nullptr;
    void *value = ui_fn<void *(*)(void *, void *, void **, void **)>(g_boot.runtime.runtime_invoke)(
        resolve_method, container.get(), args, &ex);
    if (ex || !value) return {};
    return UiRoot(value);
}

std::string ui_norm_key(const char *raw) {
    std::string out;
    if (!raw) return out;
    for (const char *c = raw; *c; ++c) {
        const unsigned char ch = static_cast<unsigned char>(*c);
        if (std::isalnum(ch)) out += char(std::tolower(ch));
    }
    return out;
}

const std::map<int, std::string> &ui_form_names() {
    static bool loaded = false;
    static std::map<int, std::string> names;
    if (!loaded) {
        loaded = true;
        void *display = ui_cls_or_null("Holoholo.Rpc", "PokemonDisplayProto");
        if (display) {
            try {
                void *form_field = ui_find_field(display, "Form");
                if (form_field) {
                    void *enum_class = ui_fn<void *(*)(void *)>(g_boot.meta.class_from_type)(
                        ui_fn<void *(*)(void *)>(g_boot.meta.field_get_type)(form_field));
                    if (enum_class) {
                        auto next = ui_fn<void *(*)(void *, void **)>(ui_exp("class_get_fields"));
                        auto fname = ui_fn<const char *(*)(void *)>(ui_exp("field_get_name"));
                        void *iter = nullptr;
                        while (void *f = next(enum_class, &iter)) {
                            const int flags = ui_fn<int (*)(void *)>(g_boot.meta.field_get_flags)(f);
                            if ((flags & 0x8050) != 0x8050) continue;
                            const char *raw = fname(f);
                            if (!raw) continue;
                            int value = 0;
                            ui_fn<void (*)(void *, void *)>(g_boot.runtime.field_static_get_value)(f, &value);
                            if (value > 0) names[value] = ui_norm_key(raw);
                        }
                    }
                }
            } catch (...) {
            }
        }
    }
    return names;
}

bool ui_mega_form(int form) {
    if (form <= 0) return false;
    const auto &names = ui_form_names();
    const auto it = names.find(form);
    return it != names.end() && it->second.find("mega") != std::string::npos;
}

int pvp_species_for_dex(int dex, int form) {
    int fallback = -1;
    const int n = pgr_pvp::species_count();
    std::string form_key;
    if (form > 0) {
        const auto &names = ui_form_names();
        const auto it = names.find(form);
        if (it != names.end()) form_key = it->second;
    }
    for (int i = 0; i < n; ++i) {
        if (pgr_pvp::species_dex(i) != dex) continue;
        if (!form_key.empty() && ui_norm_key(pgr_pvp::species_key(i)) == form_key) return i;
        if (pgr_pvp::species_base(i) && fallback < 0) fallback = i;
    }
    if (fallback >= 0) return fallback;
    for (int i = 0; i < n; ++i) {
        if (pgr_pvp::species_dex(i) == dex) return i;
    }
    return -1;
}

bool ui_species_types(void *gm, void *proto, int species, int form, int &type1, int &type2) {
    static std::map<int64_t, std::pair<int, int>> cache;
    const int64_t key = (int64_t(species) << 16) | (int64_t(form) & 0xffff);
    const auto hit = cache.find(key);
    if (hit != cache.end()) {
        type1 = hit->second.first;
        type2 = hit->second.second;
        return type1 > 0;
    }
    type1 = 0;
    type2 = 0;
    if (!gm || !proto) return false;
    try {
        void *m = ui_method_or_null(ui_klass(proto), "GetPokemonSettings", 2);
        if (!m) return false;
        bool flag = false;
        void *args[] = {gm, &flag};
        void *settings = ui_invoke(m, proto, args);
        if (!settings) return false;
        int a = 0, b = 0;
        ui_read_int_field(settings, "type1_", a);
        ui_read_int_field(settings, "type2_", b);
        if (a > 0) cache[key] = {a, b};
        type1 = a;
        type2 = b;
        return a > 0;
    } catch (...) {
        return false;
    }
}

// Finds a reflectively exposed party-selection method on the party widget that takes one
// PokemonProto. If the game exposes such a method, invoke it for the ranked picks.
int ui_apply_party_picks(void *party, const std::vector<uint64_t> &ids,
                         const std::vector<void *> &protos, std::string &detail) {
    detail = "no-selection-method";
    if (!party || ids.empty() || ids.size() != protos.size()) return 0;
    void *k = nullptr;
    try { k = ui_klass(party); } catch (const UiFailure &) { return 0; }
    if (!k) return 0;
    void *selected_method = nullptr;
    std::string method_name;
    try {
        auto next = ui_fn<void *(*)(void *, void **)>(ui_exp("class_get_methods"));
        void *iter = nullptr;
        while (void *m = next(k, &iter)) {
            const char *raw = ui_fn<const char *(*)(void *)>(g_boot.meta.method_get_name)(m);
            if (!raw) continue;
            const std::string name = pgr_gbl_league::lower(raw);
            if (name.find("select") == std::string::npos && name.find("choose") == std::string::npos &&
                name.find("setparty") == std::string::npos)
                continue;
            if (ui_fn<unsigned (*)(void *)>(g_boot.meta.method_get_param_count)(m) != 1) continue;
            void *param = ui_fn<void *(*)(void *, uint32_t)>(g_boot.meta.method_get_param)(m, 0);
            if (!param) continue;
            if (ui_typename(param).find("PokemonProto") == std::string::npos) continue;
            selected_method = m;
            method_name = raw;
            break;
        }
    } catch (...) {
    }
    int applied = 0;
    if (selected_method) {
        for (size_t i = 0; i < protos.size(); ++i) {
            if (!protos[i]) continue;
            try {
                void *args[] = {protos[i]};
                ui_invoke(selected_method, party, args);
                ++applied;
            } catch (const UiFailure &) {
            }
        }
        if (applied) detail = method_name;
        return applied;
    }
    // Fallback: party slot buttons often live in a List/array field on the widget. Match a
    // button's UInt64 id (or nested PokemonProto id) to a ranked pick and press its Select/Click
    // method only when the button reports itself interactable.
    try {
        auto next = ui_fn<void *(*)(void *, void **)>(ui_exp("class_get_fields"));
        void *iter = nullptr;
        for (int fi = 0; fi < 96; ++fi) {
            void *field = next(k, &iter);
            if (!field) break;
            if (ui_fn<int (*)(void *)>(g_boot.meta.field_get_flags)(field) & 0x10) continue;
            const std::string ftype = ui_typename(ui_fn<void *(*)(void *)>(g_boot.meta.field_get_type)(field));
            const bool list_like = (ftype.find("List") != std::string::npos || ftype.find("[]") != std::string::npos) &&
                                   ftype.find("System.String") == std::string::npos &&
                                   ftype.find("System.Byte") == std::string::npos;
            if (!list_like) continue;
            void *list = nullptr;
            try { list = ui_read<void *>(party, field); } catch (const UiFailure &) { continue; }
            if (!list) continue;
            void *lk = nullptr;
            try { lk = ui_klass(list); } catch (const UiFailure &) { continue; }
            void *cm = ui_method_or_null(lk, "get_Count", 0);
            void *im = ui_method_or_null(lk, "get_Item", 1);
            if (!cm || !im) continue;
            int count = 0;
            try { count = int(ui_unbox<int32_t>(ui_invoke(cm, list))); } catch (const UiFailure &) { continue; }
            if (count <= 0 || count > 16) continue;
            for (int i = 0; i < count; ++i) {
                void *args[] = {&i};
                void *el = nullptr;
                try { el = ui_invoke(im, list, args); } catch (const UiFailure &) { continue; }
                if (!el) continue;
                bool alive = true;
                try { alive = ui_alive(el); } catch (...) { alive = true; }
                if (!alive) continue;
                void *ek = nullptr;
                try { ek = ui_klass(el); } catch (const UiFailure &) { continue; }
                uint64_t el_id = 0;
                bool found_id = false;
                for (const char *name : {"id_", "pokemonId_", "PokemonId", "pokemon", "pokemonProto", "proto"}) {
                    void *idf = ui_find_field(ek, name);
                    if (!idf) continue;
                    const std::string t = ui_typename(ui_fn<void *(*)(void *)>(g_boot.meta.field_get_type)(idf));
                    try {
                        if (t == "System.UInt64") {
                            const uint64_t v = ui_read<uint64_t>(el, idf);
                            if (v) { el_id = v; found_id = true; break; }
                        } else if (t.find("PokemonProto") != std::string::npos) {
                            void *proto = ui_read<void *>(el, idf);
                            if (proto) {
                                uint64_t pid = 0;
                                if (ui_read_u64_field(proto, "id_", pid) && pid) { el_id = pid; found_id = true; break; }
                            }
                        }
                    } catch (...) {
                    }
                }
                if (!found_id) continue;
                bool wanted = false;
                for (uint64_t pick : ids) wanted = wanted || pick == el_id;
                if (!wanted) continue;
                bool ok = true;
                try {
                    if (void *im2 = ui_method_or_null(ek, "get_Interactable", 0))
                        ok = ui_unbox<bool>(ui_invoke(im2, el));
                } catch (const UiFailure &) {
                }
                if (!ok) continue;
                for (const char *mname : {"Select", "Choose", "OnSelect", "Toggle", "OnClicked", "OnClick"}) {
                    try {
                        if (void *m = ui_method_or_null(ek, mname, 0)) {
                            ui_invoke(m, el);
                            ++applied;
                            break;
                        }
                    } catch (const UiFailure &) {
                    }
                }
            }
        }
    } catch (...) {
    }
    if (applied) detail = "party-list";
    return applied;
}

// Returns 1 when a ranked/preferred team was submitted to the party list, 0 when auto-pick
// is off (confirm the current party), -1 when paused (no valid party / services unavailable).
int ui_rank_party_for_league(void *party, const pgr_gbl_league::LeagueInfo &league,
                             const char *mode_name_str, pgr_gbl_league::TeamPick &pick) {
    pick = pgr_gbl_league::TeamPick();
    auto pause = [&](const char *reason, const char *extra = nullptr) -> int {
        pick.paused = true;
        pick.reason = reason ? reason : "no valid party";
        if (__android_log_print)
            __android_log_print(4, "PGRazorGBL",
                                "op=TeamRank mode=%s league=%s status=paused reason=%s%s%s",
                                mode_name_str, league.label.c_str(), pick.reason.c_str(),
                                extra ? " " : "", extra ? extra : "");
        return -1;
    };
    UiRoot bag = ui_resolve_service("Niantic.Holoholo", "IPokemonBag");
    UiRoot gm = ui_resolve_service("", "IGameMasterData");
    if (!bag || !gm) return pause("services-unavailable");
    UiRoot all;
    try { all = UiRoot(ui_call(bag.get(), "get_AllPokemon")); } catch (const UiFailure &) {}
    if (!all) return pause("bag-unavailable");
    void *list_k = nullptr;
    try { list_k = ui_klass(all.get()); } catch (const UiFailure &) { return pause("bag-list-unavailable"); }
    void *count_m = ui_method_or_null(list_k, "get_Count", 0);
    if (!count_m) count_m = ui_method_or_null(list_k, "get_Length", 0);
    void *item_m = ui_method_or_null(list_k, "get_Item", 1);
    if (!item_m) item_m = ui_method_or_null(list_k, "Get", 1);
    int count = 0;
    try {
        if (count_m) count = int(ui_unbox<int32_t>(ui_invoke(count_m, all.get())));
        else count = int(ui_array_length(all.get()));
    } catch (const UiFailure &) {
        return pause("bag-list-count-failed");
    }
    if (count <= 0) return pause("bag-empty");
    if (count > 30000) return pause("bag-too-large");
    const int pvp_league = pgr_gbl_league::pvp_league_for_cap(league.cp_cap);
    struct BoxEntry {
        uint64_t id = 0;
        void *proto = nullptr;
        int fast_move = 0;
        int charge1 = 0;
        int charge2 = 0;
        bool second_move_unlocked = false;
        pgr_gbl_league::TeamCandidate candidate;
    };
    std::vector<BoxEntry> entries;
    entries.reserve(size_t(count));
    for (int i = 0; i < count; ++i) {
        void *p = nullptr;
        try {
            if (item_m) {
                void *args[] = {&i};
                p = ui_invoke(item_m, all.get(), args);
            } else {
                p = ui_element(all.get(), size_t(i));
            }
        } catch (const UiFailure &) { continue; }
        if (!p) continue;
        bool egg = false, bad = false, fusion = false;
        if (ui_read_bool_field(p, "isEgg_", egg) && egg) continue;
        if (ui_read_bool_field(p, "isBad_", bad) && bad) continue;
        if (ui_read_bool_field(p, "isFusion_", fusion) && fusion) {
            int species_check = 0;
            ui_read_int_field(p, "pokemonId_", species_check);
            if (species_check == 643 || species_check == 644 || species_check == 791 || species_check == 792) continue;
        }
        try {
            void *k = ui_klass(p);
            for (const char *fort_name : {"deployedFortId_", "deployedStationId_"}) {
                void *f = ui_find_field(k, fort_name);
                if (!f) continue;
                void *text = ui_read<void *>(p, f);
                if (text && !ui_text(text).empty()) { p = nullptr; break; }
            }
        } catch (...) {
        }
        if (!p) continue;
        uint64_t id = 0;
        int species = 0, cp = 0, atk = 0, def = 0, sta = 0;
        if (!ui_read_u64_field(p, "id_", id) || !id) continue;
        if (!ui_read_int_field(p, "pokemonId_", species) || species <= 0) continue;
        ui_read_int_field(p, "cp_", cp);
        ui_read_int_field(p, "individualAttack_", atk);
        ui_read_int_field(p, "individualDefense_", def);
        ui_read_int_field(p, "individualStamina_", sta);
        int form = 0, alignment = 0;
        void *display = nullptr;
        try {
            void *df = ui_find_field(ui_klass(p), "pokemonDisplay_");
            if (df) display = ui_read<void *>(p, df);
        } catch (...) {
        }
        if (display) {
            ui_read_int_field(display, "Form", form);
            ui_read_int_field(display, "Alignment", alignment);
        }
        bool shadow = alignment == 1;
        try {
            void *m = ui_method_or_null(ui_klass(p), "get_IsShadowPokemon", 0);
            if (m) {
                void *boxed = ui_invoke(m, p);
                if (boxed) shadow = ui_unbox<bool>(boxed);
            }
        } catch (...) {
        }
        int type1 = 0, type2 = 0;
        const bool types_known = ui_species_types(gm.get(), p, species, form, type1, type2);
        if (!types_known) { type1 = 0; type2 = 0; }
        const int pvp_species = pvp_species_for_dex(species, form);
        pgr_gbl_league::TeamCandidate c;
        std::string nickname;
        try {
            if (void *nf = ui_find_field(ui_klass(p), "nickname_")) nickname = ui_text(ui_read<void *>(p, nf));
        } catch (...) {
        }
        c.dex_id = species;
        c.form = form;
        c.shadow = shadow;
        c.mega_evolved = ui_mega_form(form);
        c.cp = cp;
        c.type[0] = type1;
        c.type[1] = type2;
        c.types_known = types_known;
        int move1 = 0, move2 = 0, move3 = 0;
        ui_read_int_field(p, "move1_", move1);
        ui_read_int_field(p, "move2_", move2);
        ui_read_int_field(p, "move3_", move3);
        c.charged_moves = (move2 > 0 ? 1 : 0) + (move3 > 0 ? 1 : 0);
        c.charged_distinct = move2 > 0 && move3 > 0 && move2 != move3;
        if (pvp_species >= 0) {
            c.species = pvp_species;
            c.name = !nickname.empty() ? nickname : pgr_pvp::species_name(pvp_species);
            pgr_gbl_league::fill_pvp_ranks(c, shadow, pvp_league, atk, def, sta);
        } else {
            // Unknown dex/form in the embedded PvP table: keep the entry eligible with its
            // CP, IV role and move bonuses instead of dropping the party candidate.
            c.species = 0;
            c.name = !nickname.empty() ? nickname : ("Dex " + std::to_string(species));
            c.iv_attack = atk;
            c.iv_defense = def;
            c.iv_stamina = sta;
            c.species_rank = 0;
            c.iv_rank = 0;
        }
        if (c.name.empty()) c.name = "Dex " + std::to_string(species);
        BoxEntry entry;
        entry.id = id;
        entry.proto = p;
        entry.fast_move = move1;
        entry.charge1 = move2;
        entry.charge2 = move3;
        entry.second_move_unlocked = move3 > 0;
        entry.candidate = c;
        entries.push_back(entry);
    }
    if (entries.empty()) {
        char detail[48];
        std::snprintf(detail, sizeof(detail), "bag=%d", count);
        return pause("no-eligible-candidates", detail);
    }
    // Stable roster generation for this scan. A changed box roster changes the generation,
    // which the candidate guard reports as StaleFallback (still usable) or DeferredRefresh.
    uint64_t roster_generation = 1469598103934665603ULL;
    for (const BoxEntry &e : entries) {
        const uint64_t v = e.id;
        for (int shift = 0; shift < 64; shift += 8) {
            roster_generation ^= (v >> shift) & 0xFFULL;
            roster_generation *= 1099511628211ULL;
        }
    }
    const uint64_t now_ms = clock_ms();
    pgr_sbg::CandidatePickerPolicy policy;
    int stale_count = 0, deferred_count = 0;
    std::vector<pgr_gbl_league::TeamCandidate> candidates;
    std::vector<uint64_t> ids;
    std::vector<void *> protos;
    candidates.reserve(entries.size());
    ids.reserve(entries.size());
    protos.reserve(entries.size());
    for (const BoxEntry &e : entries) {
        const pgr_sbg::CandidateSyncMeta latest{
            roster_generation,
            pgr_sbg::compute_moves_hash_fnv1a(e.fast_move, e.charge1, e.charge2,
                                              e.second_move_unlocked),
            now_ms,
            e.candidate.cp};
        auto it = g_party_picker_cache.find(e.id);
        const pgr_sbg::TeamPickerDecision decision = pgr_sbg::evaluate_team_picker_candidate(
            it != g_party_picker_cache.end() ? &it->second : nullptr, latest, now_ms,
            false, policy);
        if (decision.deferred) { ++deferred_count; continue; }
        if (decision.freshness == pgr_sbg::CandidateFreshness::StaleFallback) ++stale_count;
        pgr_sbg::TeamPickerCandidateCache &row = g_party_picker_cache[e.id];
        row.pokemon_id = e.id;
        row.sync = latest;
        row.second_move_unlocked = e.second_move_unlocked ? 1 : 0;
        row.valid = 1;
        candidates.push_back(e.candidate);
        ids.push_back(e.id);
        protos.push_back(e.proto);
    }
    if (g_party_picker_cache.size() > 4096) g_party_picker_cache.clear();
    if (candidates.empty()) {
        if (deferred_count > 0) {
            // Candidate refresh pending: keep the current party screen open and retry on the
            // next tick instead of latching party_paused with "no valid party".
            pick.reason = "candidates-deferred";
            if (__android_log_print)
                __android_log_print(4, "PGRazorGBL",
                                    "op=TeamRank mode=%s league=%s status=deferred reason=candidates-deferred bag=%d eligible=0 deferred=%d",
                                    mode_name_str, league.label.c_str(), count, deferred_count);
            return 0;
        }
        char detail[64];
        std::snprintf(detail, sizeof(detail), "bag=%d", count);
        return pause("no-eligible-candidates", detail);
    }
    pgr_gbl_league::TeamPrefs prefs;
    {
        std::lock_guard<std::mutex> lock(g_ui_mu);
        prefs = g_team_prefs;
    }
    if (!prefs.auto_pick) {
        pick.reason = "auto-pick off";
        if (__android_log_print)
            __android_log_print(4, "PGRazorGBL",
                                "op=TeamRank mode=%s league=%s status=auto-off reason=auto-pick off bag=%d",
                                mode_name_str, league.label.c_str(), count);
        return 0;
    }
    pick = pgr_gbl_league::pick_team_for_league(candidates.data(), int(candidates.size()),
                                                league, prefs);
    if (pick.paused || pick.count <= 0) {
        pick.paused = true;
        if (__android_log_print)
            __android_log_print(4, "PGRazorGBL",
                                "op=TeamRank mode=%s league=%s status=paused reason=%s bag=%d eligible=%zu stale=%d deferred=%d",
                                mode_name_str, league.label.c_str(), pick.reason.c_str(), count,
                                candidates.size(), stale_count, deferred_count);
        return -1;
    }
    std::string picked;
    std::vector<uint64_t> picked_ids;
    std::vector<void *> picked_protos;
    for (int i = 0; i < pick.count; ++i) {
        const int idx = pick.order[i];
        if (idx < 0 || idx >= int(candidates.size())) continue;
        if (!picked.empty()) picked += ",";
        picked += !candidates[idx].name.empty() ? candidates[idx].name
                                                : pgr_pvp::species_name(candidates[idx].species);
        picked += "#" + std::to_string(candidates[idx].dex_id);
        picked += "(" + std::to_string(candidates[idx].cp) + "cp)";
        picked_ids.push_back(ids[size_t(idx)]);
        picked_protos.push_back(protos[size_t(idx)]);
    }
    std::string applied_detail;
    const int applied = ui_apply_party_picks(party, picked_ids, picked_protos, applied_detail);
    if (__android_log_print)
        __android_log_print(4, "PGRazorGBL",
                            "op=TeamRank mode=%s league=%s cap=%d allowed=0x%x banned=0x%x bannedSpecies=%zu "
                            "bannedForms=%zu unique=%d bag=%d eligible=%zu picked=%d stale=%d deferred=%d status=%s reason=%s [%s] "
                            "apply=%s applied=%d",
                            mode_name_str, league.label.c_str(), league.cp_cap, league.allowed_mask,
                            league.banned_mask, league.banned_species.size(), league.banned_forms.size(),
                            league.unique_species ? 1 : 0, count, candidates.size(), pick.count,
                            stale_count, deferred_count,
                            pick.preferred_used || prefs.preferred_name.empty() ? "ok" : "fallback",
                            pick.reason.c_str(), picked.c_str(), applied_detail.c_str(), applied);
    if (picked_ids.empty()) {
        pick.paused = true;
        pick.reason = "no valid party";
        if (__android_log_print)
            __android_log_print(4, "PGRazorGBL", "op=TeamRank mode=%s league=%s status=paused reason=no valid party",
                                mode_name_str, league.label.c_str());
        return -1;
    }
    return 1;
}

// ----- Pass / out-of-passes modal guard -------------------------------------
struct PassModalGuard {
    uintptr_t modal_class = 0;
    bool dismissed = false;
    uint64_t dismissed_ms = 0;
    std::string last_stage = "none";
};
PassModalGuard g_pass_modal;

bool ui_is_pass_modal_name(const std::string &raw) {
    std::string name;
    name.reserve(raw.size());
    for (char c : raw) name += char(std::tolower(static_cast<unsigned char>(c)));
    if (name.find("pass") == std::string::npos && name.find("ticket") == std::string::npos) return false;
    if (name.find("combatleague") != std::string::npos || name.find("leaguewidget") != std::string::npos ||
        name.find("leaguemonitor") != std::string::npos) return false;
    const char *needles[] = {
        "outof", "out_of", "nopass", "no_pass", "noraid", "no_raid", "no pass",
        "empty", "insufficient", "expired", "unavailable", "required", "need",
        "purchase", "shop", "store", "buy", "raidpass", "battlepass", "premium"
    };
    for (const char *needle : needles) if (name.find(needle) != std::string::npos) return true;
    return false;
}

void* ui_pass_modal_dismiss_method(void *k) {
    const char *names[] = {"Dismiss", "OnDismiss", "HandleDismiss", "Close", "OnClose",
                           "OnBackButtonPressed", "DismissClicked", "OnDismissClicked",
                           "OnCloseClicked", "CloseClicked"};
    for (const char *name : names) {
        if (void *m = ui_method_or_null(k, name, 0)) return m;
    }
    return nullptr;
}

// Returns an empty string when no pass modal is open. Otherwise dismisses a
// pass/out-of-passes modal at most once and then pauses (never repeats clicks).
std::string ui_guard_pass_modal(uint64_t now) {
    void *gui_cls = ui_cls_or_null("Niantic.Holoholo.NUI", "GuiController");
    if (!gui_cls) return {};
    UiRoot guis = ui_find_active(gui_cls);
    if (!guis) {
        g_pass_modal.modal_class = 0;
        g_pass_modal.dismissed = false;
        return {};
    }
    const size_t n = ui_array_length(guis.get());
    for (size_t i = 0; i < n && i < 32; ++i) {
        void *o = ui_element(guis.get(), i);
        if (!o || !ui_alive(o)) continue;
        int32_t state = 0;
        try { state = ui_gui_state(o); } catch (const UiFailure &) { continue; }
        if (state != 2 && state != 1) continue;
        const std::string type_name = ui_object_type_name(o);
        if (!ui_is_pass_modal_name(type_name)) continue;
        void *modal_cls = nullptr;
        try { modal_cls = ui_klass(o); } catch (const UiFailure &) { continue; }
        const uintptr_t cls_key = reinterpret_cast<uintptr_t>(modal_cls);
        if (g_pass_modal.modal_class != cls_key) {
            g_pass_modal.modal_class = cls_key;
            g_pass_modal.dismissed = false;
            g_pass_modal.dismissed_ms = 0;
        }
        if (g_pass_modal.dismissed) {
            if (g_pass_modal.last_stage != "pass_modal_paused") {
                g_pass_modal.last_stage = "pass_modal_paused";
                if (__android_log_print)
                    __android_log_print(4, "PGRazorGBL", "op=Guard guardReason=pass_modal_paused modal=%s", type_name.c_str());
            }
            return "pass_modal_paused";
        }
        void *dismiss = ui_pass_modal_dismiss_method(modal_cls);
        if (!dismiss) {
            g_pass_modal.dismissed = true;
            g_pass_modal.dismissed_ms = now;
            g_pass_modal.last_stage = "pass_modal_paused";
            if (__android_log_print)
                __android_log_print(4, "PGRazorGBL", "op=Guard guardReason=pass_modal_paused:no_dismiss modal=%s", type_name.c_str());
            return "pass_modal_paused";
        }
        try {
            ui_invoke(dismiss, o);
        } catch (...) {
            g_pass_modal.dismissed = true;
            g_pass_modal.dismissed_ms = now;
            g_pass_modal.last_stage = "pass_modal_paused";
            return "pass_modal_paused";
        }
        g_pass_modal.dismissed = true;
        g_pass_modal.dismissed_ms = now;
        g_pass_modal.last_stage = "pass_modal_dismiss";
        if (__android_log_print)
            __android_log_print(4, "PGRazorGBL", "op=Guard guardReason=pass_modal_dismiss modal=%s", type_name.c_str());
        return "pass_modal_dismiss";
    }
    g_pass_modal.modal_class = 0;
    g_pass_modal.dismissed = false;
    g_pass_modal.last_stage = "none";
    return {};
}

bool ui_modal_event_value(const char *name, int32_t &out) {
    if (!name || !*name || !g_boot_ready) return false;
    void *events = ui_cls_or_null("Niantic.Holoholo.UI", "ModalEvent");
    if (!events) return false;
    void *field = ui_find_field(events, name);
    if (!field) return false;
    try {
        const int flags = ui_fn<int (*)(void *)>(g_boot.meta.field_get_flags)(field);
        if ((flags & 0x10) == 0) return false;  // static enum literal only
        int32_t value = 0;
        ui_fn<void (*)(void *, void *)>(g_boot.runtime.field_static_get_value)(field, &value);
        out = value;
        return true;
    } catch (...) {
        return false;
    }
}

std::string ui_read_dialog_title(const UiRoot &s, void *base) {
    if (!s) return {};
    const char *fields[] = {"titleText", "title", "Title", "messageText", "message", "Message",
                            "text", "Text", "titleLabel"};
    void *klass = nullptr;
    try { klass = ui_klass(s.get()); } catch (...) { return {}; }
    for (int pass = 0; pass < 2; ++pass) {
        if (pass == 0) {
            if (!base) continue;
            if (void *tf = ui_find_field(base, "titleText")) {
                try {
                    void *value = ui_read<void *>(s.get(), tf);
                    std::string title = ui_component_text(value);
                    if (title.empty()) title = ui_text(value);
                    if (!title.empty()) return title;
                } catch (...) {
                }
            }
            continue;
        }
        for (const char *name : fields) {
            void *field = ui_find_field(klass, name);
            if (!field) continue;
            try {
                void *value = ui_read<void *>(s.get(), field);
                if (!value) continue;
                std::string title = ui_component_text(value);
                if (title.empty()) title = ui_text(value);
                if (!title.empty()) return title;
            } catch (...) {
            }
        }
    }
    return {};
}

// Presses the negative (NO/Cancel) ModalEvent. Never presses OK/YES. Returns false when
// the dialog was already answered or no negative event exists.
bool ui_dismiss_modal_with_no(const UiRoot &s, void *base, const std::string &title) {
    if (!s) return false;
    void *klass = nullptr;
    try { klass = ui_klass(s.get()); } catch (...) { return false; }
    if (base) {
        if (void *clicked = ui_find_field(base, "buttonClicked")) {
            try {
                if (ui_read<bool>(s.get(), clicked)) return false;
            } catch (...) {
            }
        }
    }
    void *pressed = nullptr;
    if (base) {
        try { pressed = ui_method_or_null(base, "ButtonPressed", 1); } catch (...) { pressed = nullptr; }
    }
    if (!pressed) {
        try { pressed = ui_method_or_null(klass, "ButtonPressed", 1); } catch (...) { pressed = nullptr; }
    }
    if (!pressed) return false;
    // Prefer an explicit NO field; Cancel is the generic negative event and maps to NO on
    // two-button modals. Never fall back to OK/Yes/Confirm.
    const char *names[] = {"No", "NO", "Negative", "Decline", "Cancel"};
    int32_t event = 0;
    bool found = false;
    for (const char *name : names) {
        if (ui_modal_event_value(name, event)) { found = true; break; }
    }
    if (!found) return false;
    try {
        void *args[] = {&event};
        ui_invoke(pressed, s.get(), args);
    } catch (...) {
        return false;
    }
    if (__android_log_print)
        __android_log_print(4, "PGRazorGBL", "op=Guard guardReason=exit_dialog_no title=%s",
                            title.empty() ? "unknown" : title.c_str());
    return true;
}

// Dismisses a stray "Exit the Trainer Battle?" confirmation dialog with NO outside an
// intentional AUTO_LOSS/forfeit. Returns a stage name when it pressed NO, else empty.
std::string ui_guard_exit_dialog(bool intentional_forfeit) {
    try {
        if (!g_boot_ready) return {};
        void *base = ui_cls_or_null("Niantic.Holoholo.UI", "BaseModalDialog");
        const char *classes[][2] = {
            {"Niantic.Holoholo.UI", "ModalDialog"},
            {"Niantic.Holoholo.UI", "WarningModalDialog"},
        };
        for (const auto &pair : classes) {
            void *cls = ui_cls_or_null(pair[0], pair[1]);
            if (!cls) continue;
            UiRoot modal = ui_screen(cls, true);
            if (!modal) modal = ui_live(cls);
            if (!modal) continue;
            const std::string title = ui_read_dialog_title(modal, base);
            const ExitDialogDecision decision = classify_exit_dialog(title.c_str(), intentional_forfeit);
            if (!decision.exit_dialog || !decision.dismiss_no) continue;
            if (ui_dismiss_modal_with_no(modal, base, title)) return "exit_dialog_no";
        }
        // Fallback for non-BaseModalDialog confirmation popups: only ever call a negative
        // handler (No/Decline/Cancel) or a negative button. Never yes/ok/confirm handlers.
        void *gui = ui_cls_or_null("Niantic.Holoholo.NUI", "GuiController");
        if (!gui) return {};
        UiRoot arr = ui_find_active(gui);
        if (!arr) return {};
        static uintptr_t handled = 0;
        static uint64_t handled_ms = 0;
        const uint64_t now = clock_ms();
        if (handled && handled_ms && now >= handled_ms && now - handled_ms < 1200) return {};
        const size_t n = ui_array_length(arr.get());
        for (size_t i = 0; i < n && i < 32; ++i) {
            void *o = ui_element(arr.get(), i);
            if (!o || !ui_alive(o)) continue;
            int32_t state = 0;
            try { state = ui_gui_state(o); } catch (...) { continue; }
            if (state != 2) continue;
            std::string type = ui_object_type_name(o);
            std::string low = type;
            for (char &c : low) c = char(std::tolower(static_cast<unsigned char>(c)));
            if (low.find("dialog") == std::string::npos && low.find("modal") == std::string::npos &&
                low.find("popup") == std::string::npos)
                continue;
            void *k = nullptr;
            try { k = ui_klass(o); } catch (...) { continue; }
            if (base) {
                try {
                    if (ui_fn<bool (*)(void *, void *)>(g_boot.meta.class_is_assignable_from)(base, k))
                        continue;  // BaseModalDialog handled above
                } catch (...) {
                }
            }
            UiRoot s(o);
            const std::string title = ui_read_dialog_title(s, nullptr);
            const ExitDialogDecision decision = classify_exit_dialog(title.c_str(), intentional_forfeit);
            if (!decision.exit_dialog || !decision.dismiss_no) continue;
            const char *methods[] = {"OnNo", "OnNoClicked", "NoPressed", "OnNoButtonClicked",
                                     "OnNegative", "OnDecline", "OnCancel", "OnCancelClicked",
                                     "CancelPressed"};
            for (const char *name : methods) {
                try {
                    if (void *m = ui_method_or_null(k, name, 0)) {
                        ui_invoke(m, o);
                        handled = reinterpret_cast<uintptr_t>(o);
                        handled_ms = now;
                        if (__android_log_print)
                            __android_log_print(4, "PGRazorGBL",
                                                "op=Guard guardReason=exit_dialog_no title=%s method=%s",
                                                title.empty() ? "unknown" : title.c_str(), name);
                        return "exit_dialog_no";
                    }
                } catch (...) {
                }
            }
            const char *fields[] = {"noButton", "negativeButton", "cancelButton", "declineButton"};
            for (const char *field_name : fields) {
                try {
                    void *field = ui_find_field(k, field_name);
                    if (!field) continue;
                    void *button = ui_read<void *>(o, field);
                    if (!button || !ui_alive(button)) continue;
                    void *bk = ui_klass(button);
                    const char *button_methods[] = {"Press", "OnClick", "OnClicked", "Click"};
                    for (const char *bm : button_methods) {
                        if (void *m = ui_method_or_null(bk, bm, 0)) {
                            ui_invoke(m, button);
                            handled = reinterpret_cast<uintptr_t>(o);
                            handled_ms = now;
                            if (__android_log_print)
                                __android_log_print(4, "PGRazorGBL",
                                                    "op=Guard guardReason=exit_dialog_no title=%s field=%s",
                                                    title.empty() ? "unknown" : title.c_str(), field_name);
                            return "exit_dialog_no";
                        }
                    }
                    if (void *oc = ui_find_field(bk, "onClick")) {
                        if (void *handler = ui_read<void *>(button, oc)) {
                            ui_invoke_delegate(handler, "onClick");
                            handled = reinterpret_cast<uintptr_t>(o);
                            handled_ms = now;
                            return "exit_dialog_no";
                        }
                    }
                } catch (...) {
                }
            }
        }
    } catch (...) {
    }
    return {};
}

bool ui_intentional_forfeit() {
    std::lock_guard<std::mutex> lock(g_mu);
    if (g_mode == Mode::AUTO_LOSS) return true;
    if (g_mode == Mode::SCHEDULED && !g_scheduled_win) return true;
    const uint64_t now = clock_ms();
    return g_match.last_quit && now >= g_match.last_quit && now - g_match.last_quit < 12000;
}

// Party confirmation fallback: method first, then serialized confirm/submit/battle button fields.
bool ui_party_confirm_fallback(void *party, const char *&used) {
    if (!party) return false;
    void *k = nullptr;
    try { k = ui_klass(party); } catch (...) { return false; }
    const char *methods[] = {"SubmitButtonPressed", "SubmitButtonClicked", "ConfirmButtonPressed",
                             "OnConfirmClicked", "ConfirmTeam"};
    for (const char *method : methods) {
        try {
            if (void *m = ui_method_or_null(k, method, 0)) {
                ui_invoke(m, party);
                used = method;
                return true;
            }
        } catch (...) {
        }
    }
    const char *fields[] = {"submitButton", "confirmButton", "battleButton", "submitButtonObject",
                            "confirmButtonObject"};
    for (const char *field_name : fields) {
        try {
            void *field = ui_find_field(k, field_name);
            if (!field) continue;
            void *button = ui_read<void *>(party, field);
            if (!button || !ui_alive(button)) continue;
            void *bk = ui_klass(button);
            const char *button_methods[] = {"Press", "OnClick", "OnClicked", "Click"};
            for (const char *bm : button_methods) {
                if (void *m = ui_method_or_null(bk, bm, 0)) {
                    ui_invoke(m, button);
                    used = field_name;
                    return true;
                }
            }
            if (void *oc = ui_find_field(bk, "onClick")) {
                if (void *handler = ui_read<void *>(button, oc)) {
                    ui_invoke_delegate(handler, "onClick");
                    used = field_name;
                    return true;
                }
            }
        } catch (...) {
        }
    }
    return false;
}

// ----- Native vNext / smart-battle action dispatch --------------------------
struct NativeDispatch {
    bool ok = false;
    bool pending = false;  // swap UI is opening / buttons not ready: keep the swap menu and retry
    std::string path;
    std::string detail;
};

bool native_metadata_ready() {
    return g_metadata && g_metadata->version == 2u &&
           g_metadata->size == sizeof(PgrSharedMetadataOutput) &&
           g_metadata->optional[OPT_ROCKET] == PGR_SHARED_OPT_AVAILABLE;
}
void *native_handle(int idx) {
    if (!native_metadata_ready() || idx < 0 || idx >= int(pgr_shared_meta::PGR_OPT_HANDLE_COUNT)) return nullptr;
    return const_cast<void *>(g_metadata->opt_handles[idx]);
}
void *native_class(int idx) {
    if (!native_metadata_ready() || idx < 0 || idx >= int(pgr_shared_meta::kOptClassCount)) return nullptr;
    return const_cast<void *>(g_metadata->opt_classes[idx]);
}

void set_pressed_charge(void *object) {
    std::lock_guard<std::mutex> lock(g_pressed_mu);
    g_pressed_charge.reset();
    if (object) g_pressed_charge = UiRoot(object);
}

// dailies.cpp 1500 ms re-check: true when the pressed display is still alive and reports
// IsCharged. still=false with true means the energy was spent (press accepted).
bool pressed_charge_still(bool &still) {
    still = false;
    const uint64_t now = clock_ms();
    if (ui_scene_transition_active(now)) return false;
    std::lock_guard<std::mutex> lock(g_pressed_mu);
    void *object = g_pressed_charge.get();
    if (!object) return false;
    try {
        ui_ensure_boot();
        if (!g_boot.runtime.object_get_class) return false;
        void *k = ui_klass(object);
        if (!k || !ui_alive(object)) return false;
        void *charged_m = native_handle(H_RK_VN_CHARGED_M);
        if (!charged_m) return false;
        still = ui_unbox<bool>(ui_invoke(charged_m, object));
        return true;
    } catch (const UiFailure &) {
        still = false;
        return false;
    } catch (...) {
        still = false;
        return false;
    }
}

// Finds a live CombatVNextGuiController even when it is temporarily inactive/transitioning:
// FindObjectsOfType only returns active objects, so fall back to FindObjectsOfTypeAll and
// validate the required field (for the fast-attack gesture) before accepting the object.
UiRoot ui_find_vnext_gui(void *required_field) {
    void *classes[2] = {native_class(OC_RVUI),
                        ui_cls_or_null("Niantic.Holoholo.Combat.UI", "CombatVNextGuiController")};
    auto usable = [&](void *o) -> bool {
        if (!o || !ui_alive(o)) return false;
        if (!required_field) return true;
        try {
            void *value = ui_read<void *>(o, required_field);
            return value && ui_alive(value);
        } catch (...) {
            return false;
        }
    };
    auto pick = [&](void *arr) -> void * {
        if (!arr) return nullptr;
        const size_t n = ui_array_length(arr);
        for (size_t i = 0; i < n && i < 16; ++i) {
            void *o = ui_element(arr, i);
            if (usable(o)) return o;
        }
        return nullptr;
    };
    for (void *cls : classes) {
        if (!cls) continue;
        try {
            UiRoot active = ui_find_active(cls);
            if (void *o = pick(active.get())) return UiRoot(o);
        } catch (...) {
        }
        try {
            static void *find = nullptr;
            if (!find) find = ui_method(ui_cls("UnityEngine", "Resources"), "FindObjectsOfTypeAll", 1);
            void *args[] = {ui_type_object(cls)};
            UiRoot all(ui_invoke(find, nullptr, args));
            if (void *o = pick(all.get())) return UiRoot(o);
        } catch (const UiFailure &) {
        } catch (...) {
        }
    }
    return UiRoot();
}

bool native_input_blocked() {
    if (!native_metadata_ready()) return false;
    void *blocked_m = native_handle(H_RK_VN_BLOCKED_M);
    if (!blocked_m) return false;
    ui_ensure_boot();
    UiRoot gui = ui_find_vnext_gui(nullptr);
    if (!gui) return false;
    try {
        return ui_unbox<bool>(ui_invoke(blocked_m, gui.get()));
    } catch (const UiFailure &) {
        return false;
    } catch (...) {
        return false;
    }
}

NativeDispatch native_dispatch_fast(uint64_t &out_ms) {
    NativeDispatch r;
    r.path = "vnext";
    void *gesture_field = native_handle(H_RK_VN_GESTURE);
    UiRoot gui = ui_find_vnext_gui(gesture_field);
    if (!gui) {
        // Keep CombatStateV2 available when the Dobby CombatSnapshot bridge is linked; the
        // snapshot path must not be quarantined by a missing vNext GUI singleton.
        const bool dobby_bridge = pgraz_sbg_try_read_snapshot != nullptr;
        g_vnext_gui_missing.store(true, std::memory_order_release);
        g_combat_state_v2_available.store(dobby_bridge, std::memory_order_release);
        r.detail = "vnext-gui-missing";
        return r;
    }
    // GUI exists: read-only VNext state is still observable even if the gesture is disabled.
    g_vnext_gui_missing.store(false, std::memory_order_release);
    g_combat_state_v2_available.store(true, std::memory_order_release);
    void *fast_method = native_handle(H_RK_VN_FAST_M);
    void *tap_field = native_handle(H_RK_VN_TAP);
    if (!gesture_field || !fast_method || !tap_field) { r.detail = "vnext-handles-missing"; return r; }
    void *gesture = ui_read<void *>(gui.get(), gesture_field);
    if (!gesture || !ui_alive(gesture)) { r.detail = "vnext-gesture-missing"; return r; }
    void *enabled_field = native_handle(H_RK_VN_ENABLED);
    if (enabled_field) {
        try {
            if (!ui_read<uint8_t>(gesture, enabled_field)) {
                // Gesture guard: block the unsafe fast-tap dispatch, but keep read-only
                // telemetry/diagnostics alive (GUI and state are present).
                g_gesture_disabled.store(true, std::memory_order_release);
                r.detail = "vnext-gesture-disabled";
                return r;
            }
        } catch (const UiFailure &) {
        }
    }
    g_gesture_disabled.store(false, std::memory_order_release);
    void *tap = ui_read<void *>(gesture, tap_field);
    if (!tap) { r.detail = "vnext-tap-missing"; return r; }
    void *args[] = {tap};
    ui_invoke(fast_method, gesture, args);
    r.ok = true;
    r.detail = "fast-ok";
    g_gesture_disabled.store(false, std::memory_order_release);
    g_vnext_gui_missing.store(false, std::memory_order_release);
    g_combat_state_v2_available.store(true, std::memory_order_release);
    out_ms = clock_ms();
    return r;
}

NativeDispatch native_dispatch_charge(int wanted_charge, uint64_t &out_ms) {
    NativeDispatch r;
    r.path = "vnext";
    void *charge_cls = native_class(OC_RVCHARGE);
    if (!charge_cls) charge_cls = ui_cls_or_null("Niantic.Holoholo.VNext", "ChargeAttackDisplayVNext");
    void *charge_method = native_handle(H_RK_VN_CHARGE_M);
    if (!charge_cls || !charge_method) { r.detail = "vnext-charge-handles-missing"; return r; }
    UiRoot buttons = ui_find_active(charge_cls);
    if (!buttons) { r.detail = "vnext-charge-buttons-missing"; return r; }
    void *charged_m = native_handle(H_RK_VN_CHARGED_M);
    void *visible_m = native_handle(H_RK_VN_VISIBLE_M);
    void *button_field = native_handle(H_RK_VN_BUTTON);
    void *interactable_m = native_handle(H_RK_INTERACTABLE_M);
    const size_t n = ui_array_length(buttons.get());
    UiRoot all_objs[8];
    void *all_ptrs[8] = {nullptr};
    bool ready_flags[8] = {false};
    int ready_index[8] = {-1};
    int all_n = 0;
    int ready_n = 0;
    for (size_t i = 0; i < n && i < 16 && all_n < 8; ++i) {
        void *o = ui_element(buttons.get(), i);
        if (!o || !ui_alive(o)) continue;
        bool charged = true, visible = true, can_press = true;
        try {
            if (!ui_object_active(o)) continue;
            if (charged_m) charged = ui_unbox<bool>(ui_invoke(charged_m, o));
            if (visible_m && charged) visible = ui_unbox<bool>(ui_invoke(visible_m, o));
        } catch (const UiFailure &) { continue; }
        can_press = charged && visible;
        if (can_press && button_field) {
            void *button = ui_read<void *>(o, button_field);
            if (!button || !ui_alive(button)) can_press = false;
            else if (interactable_m) {
                try { can_press = ui_unbox<bool>(ui_invoke(interactable_m, button)); }
                catch (const UiFailure &) { can_press = false; }
            }
        }
        all_objs[all_n] = UiRoot(o);
        all_ptrs[all_n] = all_objs[all_n].get();
        ready_flags[all_n] = can_press && all_ptrs[all_n] != nullptr;
        if (ready_flags[all_n]) ready_index[ready_n++] = all_n;
        ++all_n;
    }
    if (ready_n <= 0) { r.detail = "vnext-charge-not-ready"; return r; }
    // Same Smart charge selection as dailies.cpp / Rocket (battle_tactics kPvp), but
    // without the standalone Smart battling toggle gate: answers -2 when tables are
    // unavailable, -1 to keep fast attacking, or a display index to press.
    const int smart = pgr_smart_battle_pick_charge_gbl(all_ptrs, ready_flags, all_n);
    if (smart == -1) { r.detail = "smart-charge-hold"; return r; }
    int pick = -1;
    if (smart >= 0 && smart < all_n && ready_flags[smart]) pick = smart;
    if (pick < 0) {
        int idx = wanted_charge;
        if (idx < 0 || idx >= ready_n) idx = 0;
        pick = ready_index[idx];
    }
    if (pick < 0 || pick >= all_n) { r.detail = "vnext-charge-target-missing"; return r; }
    void *target = all_ptrs[pick];
    if (!target) { r.detail = "vnext-charge-target-missing"; return r; }
    ui_invoke(charge_method, target);
    try { set_pressed_charge(target); } catch (...) {}
    r.ok = true;
    r.detail = pick == 0 ? "charge-1-ok" : "charge-2-ok";
    out_ms = clock_ms();
    return r;
}

// True when the game's shield prompt modal is visible. Used as the live prompt signal so
// Protect Shields still triggers when VNext's queued incoming move is still empty.
bool native_shield_prompt_active() {
    try {
        ui_ensure_boot();
        void *shield_cls = native_class(OC_RSHIELD);
        if (!shield_cls)
            shield_cls = ui_cls_or_null("Niantic.Holoholo.Combat.InputChallenge", "ShieldModalGuiController");
        if (!shield_cls) return false;
        UiRoot modal = ui_screen(shield_cls, true);
        if (!modal) modal = ui_live(shield_cls);
        if (!modal) return false;
        try {
            if (ui_gui_state(modal.get()) == 0) return false;
        } catch (const UiFailure &) {
        }
        return true;
    } catch (const UiFailure &) {
        return false;
    } catch (...) {
        return false;
    }
}

NativeDispatch native_dispatch_shield(bool use_shield, uint64_t &out_ms) {
    NativeDispatch r;
    r.path = "smart_battle";
    void *shield_cls = native_class(OC_RSHIELD);
    if (!shield_cls) shield_cls = ui_cls_or_null("Niantic.Holoholo.Combat.InputChallenge", "ShieldModalGuiController");
    if (!shield_cls) { r.detail = "shield-class-missing"; return r; }
    UiRoot modal = ui_screen(shield_cls, true);
    if (!modal) modal = ui_live(shield_cls);
    if (!modal) { r.detail = "shield-modal-missing"; return r; }
    try {
        const int32_t state = ui_gui_state(modal.get());
        if (state == 0) { r.detail = "shield-modal-closed"; return r; }
    } catch (const UiFailure &) {
    }
    if (!use_shield) {
        // Keep the shield: dismiss the incoming prompt with the same HandleDismiss
        // method the Rocket path uses, otherwise the prompt blocks fast/charged input.
        void *close_method = native_handle(H_RK_SHIELD_CLOSE_M);
        if (!close_method) {
            try { close_method = ui_method_or_null(ui_klass(modal.get()), "HandleDismiss", 0); }
            catch (const UiFailure &) { close_method = nullptr; }
        }
        if (!close_method) { r.detail = "shield-method-missing"; return r; }
        ui_invoke(close_method, modal.get());
        r.ok = true;
        r.detail = "shield-declined-ok";
        out_ms = clock_ms();
        return r;
    }
    void *shield_method = native_handle(H_RK_SHIELD_M);
    if (!shield_method) { r.detail = "shield-method-missing"; return r; }
    void *shields_field = native_handle(H_RK_SHIELDS);
    if (shields_field) {
        try {
            if (ui_read<int32_t>(modal.get(), shields_field) <= 0) { r.detail = "shield-count-zero"; return r; }
        } catch (const UiFailure &) {
        }
    }
    void *button_field = native_handle(H_RK_BUTTON);
    if (button_field) {
        void *button = ui_read<void *>(modal.get(), button_field);
        if (!button || !ui_alive(button)) { r.detail = "shield-button-missing"; return r; }
        void *interactable_m = native_handle(H_RK_INTERACTABLE_M);
        if (interactable_m) {
            try { if (!ui_unbox<bool>(ui_invoke(interactable_m, button))) { r.detail = "shield-button-disabled"; return r; } }
            catch (const UiFailure &) {}
        }
    }
    ui_invoke(shield_method, modal.get());
    r.ok = true;
    r.detail = "shield-ok";
    out_ms = clock_ms();
    return r;
}

// Best-effort native swap through the VNext swap UI (SwapUIVNext or the faint swap prompt).
// Never uses shell input or InputManager.injectInputEvent. Returns pending=true while the menu
// is opening or the buttons are not ready so the caller can retry without crashing the tick.
NativeDispatch native_dispatch_swap(uint64_t target_id, int fallback_slot, uint64_t &out_ms) {
    NativeDispatch r;
    r.path = "smart_battle";
    if (!target_id && fallback_slot < 0) { r.detail = "swap-no-target"; return r; }
    try {
        UiRoot root = ui_live(ui_cls_or_null("Niantic.Holoholo.VNext", "SwapUIVNext"));
        if (!root) root = ui_live(ui_cls_or_null("Niantic.Holoholo.Combat.UI", "CombatVNextSwapPromptWidget"));
        if (!root) root = ui_live(ui_cls_or_null("Niantic.Holoholo.Combat.UI", "CombatVNextSwapWidget"));
        if (!root) { r.detail = "swap-ui-missing"; return r; }
        auto is_open = [&]() -> bool {
            try {
                if (void *m = ui_method_or_null(ui_klass(root.get()), "get_IsOpen", 0))
                    return ui_unbox<bool>(ui_invoke(m, root.get()));
                if (void *m = ui_method_or_null(ui_klass(root.get()), "get_IsVisible", 0))
                    return ui_unbox<bool>(ui_invoke(m, root.get()));
            } catch (const UiFailure &) {
            }
            return true;
        };
        if (!is_open()) {
            const char *openers[] = {"Open", "Show", "OpenSwap", "ShowSwapUI", "ShowSwap", "OnClick"};
            bool opened = false;
            for (const char *name : openers) {
                try {
                    if (void *m = ui_method_or_null(ui_klass(root.get()), name, 0)) {
                        ui_invoke(m, root.get());
                        opened = true;
                        break;
                    }
                } catch (const UiFailure &) {
                }
            }
            if (!opened) { r.detail = "swap-ui-closed"; return r; }
            r.pending = true;
            r.detail = "swap-ui-opening";
            return r;
        }
        // Find a List/array of swap buttons (SwapButtonVNext in current builds, SwapButton in older).
        void *list_field = nullptr;
        try {
            auto next = ui_fn<void *(*)(void *, void **)>(ui_exp("class_get_fields"));
            void *iter = nullptr;
            while (void *f = next(ui_klass(root.get()), &iter)) {
                if (ui_fn<int (*)(void *)>(g_boot.meta.field_get_flags)(f) & 0x10) continue;
                const std::string type = ui_typename(ui_fn<void *(*)(void *)>(g_boot.meta.field_get_type)(f));
                if ((type.find("List") != std::string::npos || type.find("[]") != std::string::npos) &&
                    type.find("SwapButton") != std::string::npos) {
                    list_field = f;
                    break;
                }
            }
        } catch (const UiFailure &) {
        }
        if (!list_field) { r.detail = "swap-list-missing"; return r; }
        void *list = nullptr;
        try { list = ui_read<void *>(root.get(), list_field); } catch (const UiFailure &) {}
        if (!list) { r.pending = true; r.detail = "swap-list-null"; return r; }
        void *count_m = ui_method_or_null(ui_klass(list), "get_Count", 0);
        void *count_p = ui_method_or_null(ui_klass(list), "get_Length", 0);
        void *item_m = ui_method_or_null(ui_klass(list), "get_Item", 1);
        if (!item_m) item_m = ui_method_or_null(ui_klass(list), "Get", 1);
        if (!item_m) { r.pending = true; r.detail = "swap-list-methods-missing"; return r; }
        int count = 0;
        try {
            if (count_m) count = int(ui_unbox<int32_t>(ui_invoke(count_m, list)));
            else if (count_p) count = int(ui_unbox<int32_t>(ui_invoke(count_p, list)));
        } catch (const UiFailure &) { return r; }
        if (count <= 0) { r.pending = true; r.detail = "swap-buttons-not-ready"; return r; }
        if (count > 16) count = 16;
        struct Slot {
            void *button = nullptr;
            uint64_t id = 0;
            bool interactable = true;
        };
        std::vector<Slot> slots;
        slots.reserve(size_t(count));
        for (int i = 0; i < count; ++i) {
            void *args[] = {&i};
            void *button = nullptr;
            try { button = ui_invoke(item_m, list, args); } catch (const UiFailure &) { continue; }
            if (!button || !ui_alive(button)) continue;
            void *bk = nullptr;
            try { bk = ui_klass(button); } catch (const UiFailure &) { continue; }
            if (!bk) continue;
            // Skip the active/fainted party slots using their overlay GameObjects.
            auto overlay_shown = [&](const char *name) -> bool {
                void *f = ui_find_field(bk, name);
                if (!f) return false;
                try {
                    void *go = ui_read<void *>(button, f);
                    return go && ui_object_active(go);
                } catch (const UiFailure &) { return false; }
            };
            if (overlay_shown("faintedOverlay") || overlay_shown("activePokemonBackground")) continue;
            Slot slot;
            slot.button = button;
            try {
                if (void *m = ui_method_or_null(bk, "get_Interactable", 0))
                    slot.interactable = ui_unbox<bool>(ui_invoke(m, button));
                else if (void *f = ui_find_field(bk, "interactable"))
                    slot.interactable = ui_read<bool>(button, f);
            } catch (const UiFailure &) {
            }
            try {
                auto next = ui_fn<void *(*)(void *, void **)>(ui_exp("class_get_fields"));
                void *iter = nullptr;
                while (void *f = next(bk, &iter)) {
                    if (ui_fn<int (*)(void *)>(g_boot.meta.field_get_flags)(f) & 0x10) continue;
                    const std::string ftype = ui_typename(ui_fn<void *(*)(void *)>(g_boot.meta.field_get_type)(f));
                    uint64_t value = 0;
                    if (ftype == "System.UInt64") {
                        value = ui_read<uint64_t>(button, f);
                    } else if (ftype.find("PokemonProto") != std::string::npos) {
                        void *proto = ui_read<void *>(button, f);
                        if (proto) ui_read_u64_field(proto, "id_", value);
                    }
                    if (value) { slot.id = value; break; }
                }
            } catch (const UiFailure &) {
            } catch (...) {
            }
            slots.push_back(slot);
        }
        if (slots.empty()) { r.pending = true; r.detail = "swap-buttons-not-ready"; return r; }
        int pick = -1;
        if (target_id) {
            for (int i = 0; i < int(slots.size()); ++i) {
                if (slots[size_t(i)].id == target_id) { pick = i; break; }
            }
        }
        if (pick < 0 && fallback_slot >= 0 && fallback_slot < int(slots.size())) pick = fallback_slot;
        if (pick < 0) { r.detail = "swap-target-missing"; return r; }
        if (!slots[size_t(pick)].interactable) { r.pending = true; r.detail = "swap-button-disabled"; return r; }
        void *button = slots[size_t(pick)].button;
        void *bk = nullptr;
        try { bk = ui_klass(button); } catch (const UiFailure &) { bk = nullptr; }
        if (!bk) { r.pending = true; r.detail = "swap-button-unavailable"; return r; }
        const char *methods[] = {"Swap", "OnSwapButtonClicked", "OnClicked", "OnClick", "Select", "Click"};
        bool invoked = false;
        for (const char *name : methods) {
            try {
                if (void *swap_m = ui_method_or_null(bk, name, 0)) {
                    ui_invoke(swap_m, button);
                    invoked = true;
                    break;
                }
            } catch (const UiFailure &) {
            }
        }
        if (!invoked) { r.detail = "swap-method-missing"; return r; }
        r.ok = true;
        r.detail = "swap-ok";
        out_ms = clock_ms();
        return r;
    } catch (const UiFailure &failure) {
        r.pending = true;
        r.detail = std::string("swap-ui-error:") + (failure.where ? failure.where : "unknown");
        return r;
    } catch (...) {
        r.pending = true;
        r.detail = "swap-exception";
        return r;
    }
}

// Best-effort close of a swap menu that never became usable, so it cannot cover the battle UI.
void native_dismiss_swap_ui() {
    try {
        UiRoot root = ui_live(ui_cls_or_null("Niantic.Holoholo.VNext", "SwapUIVNext"));
        if (!root) root = ui_live(ui_cls_or_null("Niantic.Holoholo.Combat.UI", "CombatVNextSwapPromptWidget"));
        if (!root) root = ui_live(ui_cls_or_null("Niantic.Holoholo.Combat.UI", "CombatVNextSwapWidget"));
        if (!root) return;
        const char *methods[] = {"Close", "Hide", "Dismiss", "OnClose", "CloseSwap", "HideSwapUI"};
        for (const char *name : methods) {
            try {
                if (void *m = ui_method_or_null(ui_klass(root.get()), name, 0)) {
                    ui_invoke(m, root.get());
                    return;
                }
            } catch (const UiFailure &) {
            }
        }
    } catch (...) {
    }
}

NativeDispatch dispatch_native_combat(Action action, const Telemetry &telemetry) {
    NativeDispatch out;
    if (!native_metadata_ready()) { out.detail = "metadata-unavailable"; return out; }
    if (action != Action::TAP_FAST && action != Action::CHARGE_1 && action != Action::CHARGE_2 &&
        action != Action::SHIELD_YES && action != Action::SHIELD_NO && action != Action::SWAP) {
        out.detail = "not-combat-action"; return out;
    }
    try {
        ui_ensure_boot();
        uint64_t ignored = 0;
        switch (action) {
            case Action::TAP_FAST:
                return native_dispatch_fast(ignored);
            case Action::CHARGE_1:
                return native_dispatch_charge(0, ignored);
            case Action::CHARGE_2:
                return native_dispatch_charge(1, ignored);
            case Action::SHIELD_YES:
                return native_dispatch_shield(true, ignored);
            case Action::SHIELD_NO:
                return native_dispatch_shield(false, ignored);
            case Action::SWAP:
                return native_dispatch_swap(0, -1, ignored);
            default:
                break;
        }
    } catch (const UiFailure &failure) {
        out.path = "vnext";
        out.detail = std::string("ui-error:") + (failure.where ? failure.where : "unknown");
        return out;
    } catch (...) {
        out.path = "vnext";
        out.detail = "native-dispatch-exception";
        return out;
    }
    (void)telemetry;
    return out;
}

const char *action_name(Action action) {
    switch (action) {
        case Action::TAP_FAST: return "TAP_FAST";
        case Action::CHARGE_1: return "CHARGE_1";
        case Action::CHARGE_2: return "CHARGE_2";
        case Action::SHIELD_YES: return "SHIELD_YES";
        case Action::SHIELD_NO: return "SHIELD_NO";
        case Action::QUIT_MATCH: return "QUIT_MATCH";
        case Action::CLAIM_REWARD: return "CLAIM_REWARD";
        case Action::SWAP: return "SWAP";
        default: return "NONE";
    }
}

// One navigation action per call; returns the current state name for throttled logs.
// Pre-queue gate before SubmitCombatChallengePokemon (0xABD4320): validates the actor
// PartyId (+0x70), GetFirstBrokenCondition (0xABC17E4) and VerifyEligibility (0xAFD5C20)
// observations from the Dobby trace. Pure POD, no allocation.
struct PreQueueGate {
    bool ready = true;
    const char *reason = "ready";
    uint64_t backoff_ms = 0;
};
inline PreQueueGate evaluate_prequeue_gate(int party_id, bool party_id_known,
                                           const pgr_sbg::CombatTrace &trace, bool trace_known,
                                           uint64_t now_ms, int failures) noexcept {
    PreQueueGate out;
    constexpr uint64_t kFreshMs = 30000;
    if (party_id_known && party_id <= 0) {
        out.ready = false;
        out.reason = "party_id_missing";
    }
    if (out.ready && trace_known) {
        const bool broken_fresh = trace.broken_condition > 0 && trace.broken_condition_ms &&
            (!now_ms || now_ms < trace.broken_condition_ms ||
             now_ms - trace.broken_condition_ms <= kFreshMs);
        if (broken_fresh) {
            out.ready = false;
            out.reason = "first_broken_condition";
        }
        const bool verify_fresh = trace.verify_eligibility_ms &&
            (!now_ms || now_ms < trace.verify_eligibility_ms ||
             now_ms - trace.verify_eligibility_ms <= kFreshMs);
        if (out.ready && verify_fresh && trace.verify_eligibility == 0) {
            out.ready = false;
            out.reason = "verify_eligibility_failed";
        }
    }
    if (!out.ready) {
        // Capped exponential backoff: 800ms, 1.6s, 3.2s, 6.4s, 8s max.
        uint64_t delay = kPreQueueBackoffBaseMs;
        for (int i = 1; i < failures && delay < kPreQueueBackoffMaxMs; ++i) delay *= 2;
        out.backoff_ms = delay > kPreQueueBackoffMaxMs ? kPreQueueBackoffMaxMs : delay;
    }
    return out;
}

std::string gbl_ui_step_impl(uint64_t token, uint64_t now) {
    (void)token;
    {
        std::lock_guard<std::mutex> lock(g_ui_mu);
        if (g_ui_last_action && now >= g_ui_last_action && now - g_ui_last_action < kUiActionMs) {
            return g_ui_stage;
        }
        g_ui_last_action = now;
    }
    try {
        ui_ensure_boot();
        if (ui_scene_transition_active(now)) return g_ui_stage;
        // Dismiss a stray "Exit the Trainer Battle?" confirmation with NO outside an
        // intentional AUTO_LOSS/forfeit. This runs even while battle UI is visible.
        {
            const std::string exit_stage = ui_guard_exit_dialog(ui_intentional_forfeit());
            if (!exit_stage.empty()) {
                ui_mark_scene_transition(now, 400);
                return ui_set_stage(exit_stage);
            }
        }
        if (ui_battle_present()) return ui_set_stage("battle");

        // Out-of-passes / no-raid-passes modals: dismiss once, then pause without runaway clicks.
        {
            std::string pass_stage = ui_guard_pass_modal(now);
            if (!pass_stage.empty()) return ui_set_stage(pass_stage);
        }

        // Set-result screen left open after the last match. Missing, inactive or throwing
        // controllers must not poison the stage or block the league/queue steps below.
        {
            UiRoot finish;
            try {
                finish = ui_screen(ui_cls("Niantic.Holoholo.Combat.VsSeeker", "FinishSeekerSetGuiController"), true);
            } catch (const UiFailure &) {
                finish.reset();
            } catch (...) {
                finish.reset();
            }
            if (finish) {
                int32_t state = 0;
                try {
                    state = ui_gui_state(finish.get());
                } catch (const UiFailure &) {
                    state = 0;
                } catch (...) {
                    state = 0;
                }
                if (state == 2) {
                    void *dismiss = ui_method_or_null(ui_klass(finish.get()), "Dismiss", 0);
                    if (dismiss) {
                        ui_invoke(dismiss, finish.get());
                        return ui_set_stage("results_dismiss");
                    }
                }
                return ui_set_stage("results_wait");
            }
        }

        // The party/team screen takes priority over league discovery: once a league is
        // selected, get to the ready/confirm/Battle path without hub_retry or Cancel.
        void *party_cls = ui_cls_or_null("Niantic.Holoholo.Combat.PokemonPartyState",
                                         "CombatPokemonPartyWidget");
        UiRoot party = party_cls ? ui_live(party_cls) : UiRoot();
        if (!party) {
            std::string league = ui_setup_league(now);
            if (!league.empty()) {
                if (league == "league_hub_retry") return ui_set_stage(ui_hub_retry(token, now));
                if (league == "league_selected" || league == "league_fallback_selected")
                    ui_mark_scene_transition(now);
                return ui_set_stage(league);
            }
        } else {
            // Party screen is up: clear hub-retry/recovery latches and any stale UI error
            // state so the confirm and Battle steps are reached immediately.
            std::lock_guard<std::mutex> lock(g_ui_mu);
            g_league_hub_wait_attempts = 0;
            g_league_hub_recoveries = 0;
            g_league_pause_reason.clear();
            if (g_ui_stage.rfind("ui_error:", 0) == 0) g_ui_last_action = 0;
        }

        // League already chosen: the battle party is submitted through its own button.
        if (party) {
            int64_t known_league_id = 0;
            {
                pgr_gbl_league::LeagueInfo current_league;
                if (ui_current_league(current_league)) known_league_id = current_league.league_id;
            }
            bool paused_party = false;
            bool party_pending = false;
            bool can_click = true;
            std::string party_pause_reason;
            int party_clicks = 0;
            {
                std::lock_guard<std::mutex> lock(g_ui_mu);
                g_party_last_seen_ms = now;
                const bool context_changed = note_party_context_locked(party.get(), known_league_id);
                if (context_changed) {
                    // New party widget or league: drop a previous league's pause/rank latch
                    // so the chosen league's party is evaluated instead of rejected.
                    g_party_paused = false;
                    g_party_pause_reason.clear();
                    g_party_pause_ms = 0;
                    g_party_rank_done = false;
                    g_party_widget = party.get();
                    g_party_league_id = known_league_id;
                }
                paused_party = g_party_paused;
                party_pause_reason = g_party_pause_reason;
                prune_party_click_state_locked(now);
                party_pending = g_ui_party_clicked && now >= g_ui_party_clicked &&
                                now - g_ui_party_clicked < 1200;
                if (g_ui_party_clicks >= 3) can_click = false;
                party_clicks = g_ui_party_clicks;
            }
            if (paused_party) {
                // Retry ranking after a bounded backoff instead of keeping party_paused
                // latched for the rest of the match/party screen.
                bool retry_due = false;
                {
                    std::lock_guard<std::mutex> lock(g_ui_mu);
                    retry_due = g_party_paused &&
                                (!g_party_pause_ms || (now >= g_party_pause_ms &&
                                                       now - g_party_pause_ms >= kPartyRankRetryMs));
                    if (retry_due) {
                        g_party_paused = false;
                        g_party_pause_reason.clear();
                        g_party_pause_ms = 0;
                        g_party_rank_done = false;
                    }
                }
                if (!retry_due) {
                    log_ui_status_throttled("TeamSelect", "party_paused",
                                            party_pause_reason.empty() ? "unknown" : party_pause_reason.c_str(),
                                            party_clicks);
                    return ui_set_stage("party_paused");
                }
            }
            if (party_pending) {
                log_ui_status_throttled("TeamSelect", "party_confirm_pending", "awaiting widget confirm",
                                        party_clicks);
                return ui_set_stage("party_confirm_pending");
            }
            if (!can_click) {
                log_ui_status_throttled("TeamSelect", "party_wait", "confirm retry budget exhausted",
                                        party_clicks);
                return ui_set_stage("party_wait");
            }
            // Rank and pick the best legal party once per party screen before submitting. Any
            // reflection/discovery failure is contained here so SubmitButtonPressed always runs.
            // A pinned/pre-made party (auto-pick off, pinned slot or name) skips ranking and the
            // party picker entirely: the already-selected party is accepted and confirmed.
            bool pinned_team = false;
            const char *pin_reason = "auto";
            {
                std::lock_guard<std::mutex> lock(g_ui_mu);
                pinned_team = pgr_gbl_league::team_is_pinned(g_team_prefs);
                pin_reason = pgr_gbl_league::team_pin_reason(g_team_prefs);
            }
            if (pinned_team) {
                {
                    std::lock_guard<std::mutex> lock(g_ui_mu);
                    if (g_party_widget != party.get() || g_party_league_id != known_league_id) {
                        reset_party_click_budget_locked();
                        g_party_widget = party.get();
                        g_party_league_id = known_league_id;
                    }
                    g_party_rank_ms = now;
                    g_party_rank_done = true;
                    g_party_paused = false;
                    g_party_pause_reason.clear();
                    g_party_pause_ms = 0;
                }
                log_ui_status_throttled("TeamSelect", "preserved", pin_reason, party_clicks);
            } else {
                pgr_gbl_league::LeagueInfo league;
                const bool have_league = ui_current_league(league);
                if (have_league) {
                    bool run_rank = false;
                    {
                        std::lock_guard<std::mutex> lock(g_ui_mu);
                        if (g_party_widget != party.get() || g_party_league_id != league.league_id) {
                            reset_party_click_budget_locked();
                        }
                        if (!g_party_rank_done || g_party_widget != party.get() ||
                            g_party_league_id != league.league_id ||
                            (g_party_rank_ms && now >= g_party_rank_ms && now - g_party_rank_ms > 30000)) {
                            run_rank = true;
                            g_party_widget = party.get();
                            g_party_league_id = league.league_id;
                            g_party_rank_ms = now;
                            g_party_rank_done = true;
                            g_party_paused = false;
                            g_party_pause_reason.clear();
                            g_party_pause_ms = 0;
                        }
                    }
                    if (run_rank) {
                        const char *mode_name_str = "auto";
                        {
                            std::lock_guard<std::mutex> lock(g_mu);
                            if (g_mode == Mode::AUTO_LOSS) mode_name_str = "loss";
                            else if (g_mode == Mode::SCHEDULED) mode_name_str = "scheduled";
                            else if (g_mode == Mode::AUTO_WIN) mode_name_str = "win";
                        }
                        try {
                            pgr_gbl_league::TeamPick pick;
                            const int ranked = ui_rank_party_for_league(party.get(), league, mode_name_str, pick);
                            if (ranked < 0) {
                                const bool transient = pick.reason == "services-unavailable" ||
                                                       pick.reason == "bag-unavailable" ||
                                                       pick.reason == "bag-list-count-failed" ||
                                                       pick.reason == "candidates-deferred";
                                std::lock_guard<std::mutex> lock(g_ui_mu);
                                if (transient) {
                                    // Transient service/bag read failure: retry ranking on the
                                    // next tick and keep the current party confirm path open.
                                    g_party_paused = false;
                                    g_party_pause_reason.clear();
                                    g_party_pause_ms = 0;
                                    g_party_rank_done = false;
                                    g_party_rank_ms = 0;
                                } else {
                                    g_party_paused = true;
                                    g_party_pause_reason = pick.reason.empty() ? "no valid party" : pick.reason;
                                    g_party_pause_ms = now;
                                }
                            }
                        } catch (const UiFailure &failure) {
                            if (__android_log_print)
                                __android_log_print(4, "PGRazorGBL", "op=TeamRank status=ui_error:%s",
                                                    failure.where ? failure.where : "unknown");
                        } catch (...) {
                            if (__android_log_print)
                                __android_log_print(4, "PGRazorGBL", "op=TeamRank status=exception");
                        }
                    }
                }
            }
            bool paused_now = false;
            std::string paused_reason;
            {
                std::lock_guard<std::mutex> lock(g_ui_mu);
                paused_now = g_party_paused;
                paused_reason = g_party_pause_reason;
            }
            if (paused_now) {
                log_ui_status_throttled("TeamSelect", "party_paused",
                                        paused_reason.empty() ? "rank failed" : paused_reason.c_str(),
                                        party_clicks);
                return ui_set_stage("party_paused");
            }
            // Pre-queue validation gate before party confirm / SubmitCombatChallengePokemon.
            {
                uint64_t backoff_until = 0;
                int failures = 0;
                {
                    std::lock_guard<std::mutex> lock(g_ui_mu);
                    backoff_until = g_prequeue_backoff_until;
                    failures = g_prequeue_fail_attempts;
                }
                if (backoff_until && now < backoff_until) {
                    log_ui_status_throttled("PreQueue", "blocked", "backoff_active", failures);
                    return ui_set_stage("party_wait");
                }
                int known_pid = 0;
                {
                    std::lock_guard<std::mutex> lock(g_mu);
                    if (g_match.active) known_pid = g_last_telemetry.party_id;
                }
                pgr_sbg::CombatTrace trace{};
                const bool have_trace = pgraz_sbg_read_combat_trace &&
                    pgraz_sbg_read_combat_trace(&trace, int(sizeof(trace)));
                const int party_id = known_pid > 0 ? known_pid : trace.party_id;
                const bool party_id_known = party_id > 0 || known_pid != 0;
                const PreQueueGate gate = evaluate_prequeue_gate(
                    party_id, party_id_known, trace, have_trace, now, failures);
                if (!gate.ready) {
                    {
                        std::lock_guard<std::mutex> lock(g_ui_mu);
                        ++g_prequeue_fail_attempts;
                        g_prequeue_backoff_until = now + gate.backoff_ms;
                    }
                    log_ui_status_throttled("PreQueue", "blocked", gate.reason,
                                            g_prequeue_fail_attempts);
                    return ui_set_stage("party_wait");
                }
                if (failures || backoff_until) {
                    std::lock_guard<std::mutex> lock(g_ui_mu);
                    g_prequeue_fail_attempts = 0;
                    g_prequeue_backoff_until = 0;
                }
            }
            const char *submit_used = "method";
            bool submitted = false;
            try {
                submitted = ui_party_confirm_fallback(party.get(), submit_used);
            } catch (...) {
                submitted = false;
            }
            if (!submitted) {
                // Do not wedge the party screen on a transient missing confirm handler:
                // wait and retry instead of setting a permanent party_paused latch.
                log_ui_status_throttled("TeamSelect", "party_submit_wait",
                                        "confirm button not found", party_clicks);
                return ui_set_stage("party_wait");
            }
            {
                std::lock_guard<std::mutex> lock(g_ui_mu);
                ++g_ui_party_clicks;
                g_ui_party_clicked = now;
                g_party_paused = false;
                g_party_pause_reason.clear();
            }
            // Hold the next UI action briefly so the same party widget is not submitted
            // twice while Unity transitions to the battle loading screen.
            ui_mark_scene_transition(now, 500);
            if (__android_log_print)
                __android_log_print(4, "PGRazorGBL", "op=TeamSelect status=confirmed method=%s",
                                    submit_used);
            return ui_set_stage("party_submitted");
        }
        {
            std::lock_guard<std::mutex> lock(g_ui_mu);
            prune_party_state_locked(now);
        }

        // GBL battle entry / queue buttons.
        if (UiRoot battle = ui_live(ui_cls("Niantic.Holoholo.Combat.VsSeeker", "VsSeekerBattleWidget"))) {
            bool visible = true;
            try {
                if (void *m = ui_method_or_null(ui_klass(battle.get()), "get_IsVisible", 0)) {
                    visible = ui_unbox<bool>(ui_invoke(m, battle.get()));
                }
            } catch (const UiFailure &) {
            }
            if (visible) {
                ui_call(battle.get(), "OnBattleButtonClick");
                return ui_set_stage("battle_button");
            }
        }
        if (UiRoot charging = ui_live(ui_cls("Niantic.Holoholo.Combat.VsSeeker", "VsSeekerChargingWidget"))) {
            bool visible = true;
            try {
                if (void *m = ui_method_or_null(ui_klass(charging.get()), "get_IsVisible", 0)) {
                    visible = ui_unbox<bool>(ui_invoke(m, charging.get()));
                }
            } catch (const UiFailure &) {
            }
            if (visible) {
                ui_call(charging.get(), "OnBattleNowButtonClicked");
                return ui_set_stage("battle_now");
            }
        }

        // Go Battle League entry screen/card from the Battle hub.
        {
            void *entry_cls = ui_cls_or_null("Niantic.Holoholo.Combat.VsSeeker", "GoBattleLeagueEntryGuiController");
            if (entry_cls) {
                UiRoot entry = ui_screen(entry_cls, true);
                if (!entry) entry = ui_live(entry_cls);
                if (entry) {
                    ui_call(entry.get(), "OnClick");
                    ui_mark_scene_transition(now);
                    return ui_set_stage("gbl_entry_click");
                }
            }
        }

        // Battle hub opened but the GBL entry was not there yet: show its entry sequence.
        {
            void *hub_cls = ui_cls_or_null("Niantic.Holoholo.Combat.HubState", "CombatHubGuiController");
            UiRoot hub = hub_cls ? ui_screen(hub_cls, true) : UiRoot();
            if (hub) {
                int attempts = 0;
                {
                    std::lock_guard<std::mutex> lock(g_ui_mu);
                    attempts = ++g_ui_hub_attempts;
                }
                if (attempts <= 2) {
                    int32_t show = 1;
                    void *args[] = {&show};
                    ui_call(hub.get(), "ShowEntrySequence", 1, args);
                    ui_mark_scene_transition(now);
                    return ui_set_stage("hub_entry_sequence");
                }
                if (attempts <= 4) {
                    int32_t open = 1;
                    void *args[] = {&open};
                    ui_call(hub.get(), "OpenBattleNowGui", 1, args);
                    ui_mark_scene_transition(now);
                    return ui_set_stage("hub_battle_now");
                }
                return ui_set_stage("hub_wait");
            }
        }
        {
            std::lock_guard<std::mutex> lock(g_ui_mu);
            g_ui_hub_attempts = 0;
        }

        // Map main menu: open it, then press the game's Battle hub button.
        {
            void *menu_cls = ui_cls_or_null("Niantic.Holoholo.Map.UI", "MainMenuGuiController");
            UiRoot menu = menu_cls ? ui_screen(menu_cls, true) : UiRoot();
            if (menu) {
                bool open = false;
                if (void *m = ui_method_or_null(ui_klass(menu.get()), "get_MenuOpen", 0)) {
                    open = ui_unbox<bool>(ui_invoke(m, menu.get()));
                }
                if (!open) {
                    ui_call(menu.get(), "OpenMenu");
                    ui_mark_scene_transition(now);
                    return ui_set_stage("open_menu");
                }
                ui_call(menu.get(), "ClickCombatHub");
                ui_mark_scene_transition(now);
                return ui_set_stage("click_combat_hub");
            }
        }
        return ui_set_stage("waiting_for_battle_ui");
    } catch (const UiFailure &failure) {
        return ui_set_stage(std::string("ui_error:") + failure.where);
    } catch (...) {
        return ui_set_stage("ui_error:unknown");
    }
}

// GBL navigation entry guard: an exception or failed require() pauses GBL and logs,
// it never escapes to UnityMain.
std::string gbl_ui_step(uint64_t token, uint64_t now) noexcept {
    try {
        return gbl_ui_step_impl(token, now);
    } catch (const UiFailure &failure) {
        fault_disarm("ui_navigation", failure.where);
        try { return ui_set_stage(std::string("ui_error:") + failure.where); } catch (...) { return "ui_error:fault"; }
    } catch (const std::exception &error) {
        fault_disarm("ui_navigation", error.what());
        return "ui_error:exception";
    } catch (...) {
        fault_disarm("ui_navigation", "unknown exception");
        return "ui_error:unknown";
    }
}

}  // namespace

void set_action_callback(ActionCallback cb, void *user_data) {
    std::lock_guard<std::mutex> lock(g_mu);
    g_callback = cb;
    g_callback_user = user_data;
}

void set_mode_impl(Mode mode, uint64_t session_token) {
    const int requested = int(mode);
    if (mode != Mode::OFF && mode != Mode::AUTO_WIN && mode != Mode::AUTO_LOSS &&
        mode != Mode::SCHEDULED) {
        mode = Mode::OFF;
    }
    bool changed = false;
    unsigned flags = 0;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        changed = g_mode != mode || g_token != session_token;
        g_mode = mode;
        // Stop always clears the session token so no stale token survives a Stop -> Map -> Start.
        g_token = mode == Mode::OFF ? 0 : session_token;
        if (mode == Mode::OFF || changed) {
            // Stop/fresh start: no stale match, telemetry, observed moves, UI stage,
            // matchup log or league/party entry latches may survive from the last battle.
            clear_match_locked();
            g_last_telemetry = Telemetry{};
            g_last_valid_telemetry_ms.store(0, std::memory_order_release);
            g_busy.store(false, std::memory_order_release);
            clear_ui_stage_locked();
            reset_league_entry_latches_locked();
            g_pass_modal = PassModalGuard{};
            g_metadata = nullptr;
            g_vnext_gui_missing.store(false, std::memory_order_release);
            g_combat_state_v2_available.store(true, std::memory_order_release);
            g_gesture_disabled.store(false, std::memory_order_release);
            g_input_blocked_since_ms.store(0, std::memory_order_release);
        }
        clear_guard_state_locked();
        flags = busy_flags_locked();
    }
    const bool invalid = int(mode) != requested;
    const char *op = mode == Mode::OFF ? "Stop" : "ModeChange";
    const char *reason = invalid ? "early_return:invalid_mode_coerced" :
                         mode == Mode::OFF ? "stop_mode_off" :
                         changed ? "start_or_mode_change" : "mode_unchanged";
    log_entry(op, mode, session_token, reason, flags, 0, 0, "n/a", "n/a");
}

// Mode-change/start/stop entry guard: never let an exception escape a JNI/tick caller.
void set_mode(Mode mode, uint64_t session_token) noexcept {
    try {
        set_mode_impl(mode, session_token);
    } catch (const UiFailure &failure) {
        fault_disarm("set_mode", failure.where);
    } catch (const std::exception &error) {
        fault_disarm("set_mode", error.what());
    } catch (...) {
        fault_disarm("set_mode", "unknown exception");
    }
}

Mode mode() {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_mode;
}

uint64_t session_token() {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_token;
}

bool token_current(uint64_t session_token) {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_mode != Mode::OFF && g_token == session_token;
}

bool match_active() {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_match.active;
}

bool busy() {
    return g_busy.load(std::memory_order_acquire);
}

void set_scheduled_win(bool win) {
    std::lock_guard<std::mutex> lock(g_mu);
    g_scheduled_win = win;
}

void set_shield_policy(bool enabled) {
    std::lock_guard<std::mutex> lock(g_mu);
    g_shield_policy = enabled;
}

void set_league_config(const char *league_tab, int team_slot, const char *team_name,
                       bool auto_team) noexcept {
    try {
        std::lock_guard<std::mutex> lock(g_ui_mu);
        g_league_tab = pgr_gbl_league::parse_league_tab(league_tab ? league_tab : "");
        g_team_prefs.preferred_slot = team_slot >= 1 && team_slot <= 3 ? team_slot : 0;
        g_team_prefs.preferred_name = team_name ? std::string(team_name) : std::string();
        if (g_team_prefs.preferred_name.size() > 64) g_team_prefs.preferred_name.resize(64);
        g_team_prefs.auto_pick = auto_team;
        g_ui_league_clicks = 0;
        g_ui_league_clicked = 0;
        g_ui_hub_attempts = 0;
        g_league_hub_wait_attempts = 0;
        g_league_hub_recoveries = 0;
        reset_party_state_locked();
        g_league_scroll_attempts = 0;
        g_league_scroll_ms = 0;
        g_league_no_panels_streak = 0;
        g_league_no_panels_ms = 0;
        g_league_pause_reason.clear();
    } catch (...) {
    }
}

bool deliver_action_impl(Action action, uint64_t session_token) {
    if (action == Action::NONE) return false;
    ActionCallback cb = nullptr;
    void *user_data = nullptr;
    bool rejected = false;
    Mode current_mode = Mode::OFF;
    unsigned flags = 0;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        current_mode = g_mode;
        if (session_token == 0 || g_token != session_token || g_mode == Mode::OFF) {
            rejected = true;
            flags = busy_flags_locked();
        } else {
            cb = g_callback;
            user_data = g_callback_user;
            flags = busy_flags_locked();
        }
    }
    if (rejected) {
        log_entry("Action", current_mode, session_token,
                  "early_return:stale_token_or_mode_off", flags);
        return false;
    }
    if (!cb) {
        log_entry("Action", current_mode, session_token,
                  "early_return:callback_missing", flags);
        return false;
    }
    g_in_callback.store(true, std::memory_order_release);
    g_busy.store(true, std::memory_order_release);
    cb(action, session_token, user_data);
    g_in_callback.store(false, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(g_mu);
        g_busy.store(g_mode != Mode::OFF && g_match.active, std::memory_order_release);
    }
    return true;
}

bool deliver_action(Action action, uint64_t session_token) noexcept {
    try {
        return deliver_action_impl(action, session_token);
    } catch (const UiFailure &failure) {
        fault_disarm("deliver_action", failure.where);
    } catch (const std::exception &error) {
        fault_disarm("deliver_action", error.what());
    } catch (...) {
        fault_disarm("deliver_action", "unknown exception");
    }
    return false;
}

Telemetry last_telemetry() {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_last_telemetry;
}

const char *combat_state_reader_label_public() noexcept {
    return combat_state_reader_label_cstr();
}

const char *challenge_service_reader_label_public() noexcept {
    return challenge_service_reader_label_cstr();
}

bool take_match_end(int *result) {
    std::lock_guard<std::mutex> lock(g_mu);
    if (g_matches_ended.empty()) return false;
    if (result) *result = int(g_matches_ended.front().first);
    g_matches_ended.erase(g_matches_ended.begin());
    return true;
}

void reset_for_test() {
    ActionCallback cb = nullptr;
    void *user = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        cb = g_callback;
        user = g_callback_user;
        g_mode = Mode::OFF;
        g_token = 0;
        g_scheduled_win = true;
        g_shield_policy = true;
        g_last_telemetry = Telemetry{};
            g_last_valid_telemetry_ms.store(0, std::memory_order_release);
        clear_match_locked();
        clear_ui_stage_locked();
        clear_guard_state_locked();
        g_metadata = nullptr;
        g_vnext_gui_missing.store(false, std::memory_order_release);
        g_combat_state_v2_available.store(true, std::memory_order_release);
        g_gesture_disabled.store(false, std::memory_order_release);
        g_input_blocked_since_ms.store(0, std::memory_order_release);
        g_input_blocked_cleared_count.store(0, std::memory_order_release);
        g_combat_reader_flags.store(0, std::memory_order_release);
        g_challenge_reader_flags.store(0, std::memory_order_release);
    }
    g_party_picker_cache.clear();
    g_busy.store(false, std::memory_order_release);
    g_in_callback.store(false, std::memory_order_release);
    set_action_callback(cb, user);
}

void tick_impl(uint64_t tid, const PgrSharedMetadataOutput *metadata) {
    if (!tid) {
        Mode m; uint64_t t; unsigned f;
        { std::lock_guard<std::mutex> lock(g_mu); m = g_mode; t = g_token; f = busy_flags_locked(); }
        log_entry("Guard", m, t, "early_return:null_owner_tid", f);
        return;
    }
    const uint64_t now = clock_ms();
    if (!now) {
        Mode m; uint64_t t; unsigned f;
        { std::lock_guard<std::mutex> lock(g_mu); m = g_mode; t = g_token; f = busy_flags_locked(); }
        log_entry("Guard", m, t, "early_return:clock_unavailable", f);
        return;
    }

    Mode active_mode;
    uint64_t token;
    bool scheduled_win, shield_policy;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        active_mode = g_mode;
        token = g_token;
        scheduled_win = g_scheduled_win;
        shield_policy = g_shield_policy;
        if (active_mode == Mode::OFF || token == 0) {
            g_match.active = false;
            g_busy.store(false, std::memory_order_release);
            log_guard_locked("early_return:mode_off_or_zero_sessionToken", active_mode, token);
            return;
        }
        if (g_match.last_tick && now >= g_match.last_tick && now - g_match.last_tick < kTickMinMs) {
            if (!g_last_tick_guard_ms || now < g_last_tick_guard_ms ||
                now - g_last_tick_guard_ms >= kTickThrottleLogMs) {
                g_last_tick_guard_ms = now;
                log_guard_locked("early_return:tick_throttle", active_mode, token);
            }
            return;
        }
        g_match.last_tick = now;
    }

    if (metadata) {
        std::lock_guard<std::mutex> lock(g_mu);
        g_metadata = metadata;
    }

    // Prepare the read-only VNext observer without enabling Smart battling.
    pgr_smart_battle_prepare(tid, metadata);

    // Dobby CombatSnapshot bridge: read the seqlock POD on the cold owner thread.
    const bool dobby_bridge = pgraz_sbg_try_read_snapshot != nullptr;
    pgr_sbg::CombatSnapshot snap{};
    bool snapshot_live = false;
    if (dobby_bridge && pgraz_sbg_try_read_snapshot(&snap, 4) && snap.valid && snap.tick_ms &&
        now >= snap.tick_ms && now - snap.tick_ms <= pgr_sbg::kSnapshotMaxAgeMs) {
        snapshot_live = true;
    }

    Telemetry telemetry{};
    PgrGblTelemetry raw{};
    raw.version = 1;
    raw.size = sizeof(raw);
    if (pgr_smart_battle_telemetry(&raw) == 0 && raw.valid) {
        telemetry.valid = true;
        telemetry.combat_active = raw.combat_active != 0;
        telemetry.hp = raw.hp;
        telemetry.max_hp = raw.max_hp;
        telemetry.energy = raw.energy;
        telemetry.shields = raw.shields;
        telemetry.foe_hp = raw.foe_hp;
        telemetry.foe_max_hp = raw.foe_max_hp;
        telemetry.foe_energy = raw.foe_energy;
        telemetry.foe_shields = raw.foe_shields;
        telemetry.incoming_charged_id = raw.incoming_charged_id;
        telemetry.charge_choice = raw.charge_choice;
        telemetry.shield_choice = raw.shield_choice;
        telemetry.foe_type[0] = raw.foe_type[0];
        telemetry.foe_type[1] = raw.foe_type[1];
        telemetry.foe_fast_type = raw.foe_fast_type;
        telemetry.foe_fast_power = raw.foe_fast_power;
        telemetry.foe_fast_energy = raw.foe_fast_energy;
        telemetry.foe_fast_ms = raw.foe_fast_ms;
        telemetry.active_dex = raw.active_dex;
        telemetry.foe_dex = raw.foe_dex;
        telemetry.active_fast_id = raw.active_fast_id;
        telemetry.foe_fast_id = raw.foe_fast_id;
        for (int i = 0; i < 2; ++i) {
            telemetry.active_charge_id[i] = raw.active_charge_id[i];
            telemetry.foe_charge_id[i] = raw.foe_charge_id[i];
        }
        for (int i = 0; i < 2; ++i) {
            telemetry.foe_charge_type[i] = raw.foe_charge_type[i];
            telemetry.foe_charge_power[i] = raw.foe_charge_power[i];
            telemetry.foe_charge_energy[i] = raw.foe_charge_energy[i];
            telemetry.foe_charge_ms[i] = raw.foe_charge_ms[i];
        }
        telemetry.switch_timer_ms = raw.switch_timer_ms;
        telemetry.guaranteed_faint = raw.guaranteed_faint;
        telemetry.active_type[0] = raw.active_type[0];
        telemetry.active_type[1] = raw.active_type[1];
        telemetry.active_attack = raw.active_attack;
        telemetry.active_defense = raw.active_defense;
        telemetry.active_fast_type = raw.active_fast_type;
        telemetry.active_fast_power = raw.active_fast_power;
        telemetry.active_fast_energy = raw.active_fast_energy;
        telemetry.active_fast_ms = raw.active_fast_ms;
        for (int i = 0; i < 2; ++i) {
            telemetry.active_charge_type[i] = raw.active_charge_type[i];
            telemetry.active_charge_power[i] = raw.active_charge_power[i];
            telemetry.active_charge_energy[i] = raw.active_charge_energy[i];
            telemetry.active_charge_ms[i] = raw.active_charge_ms[i];
        }
        telemetry.bench_count = std::max(0, std::min<int>(raw.bench_count, 5));
        for (int i = 0; i < telemetry.bench_count; ++i) {
            telemetry.bench_index[i] = raw.bench_index[i];
            telemetry.bench_id[i] = raw.bench_id[i];
            telemetry.bench_hp[i] = raw.bench_hp[i];
            telemetry.bench_max_hp[i] = raw.bench_max_hp[i];
            telemetry.bench_type[i][0] = raw.bench_type[i][0];
            telemetry.bench_type[i][1] = raw.bench_type[i][1];
            telemetry.bench_attack[i] = raw.bench_attack[i];
            telemetry.bench_defense[i] = raw.bench_defense[i];
            telemetry.bench_fast_type[i] = raw.bench_fast_type[i];
            telemetry.bench_fast_power[i] = raw.bench_fast_power[i];
            telemetry.bench_fast_energy[i] = raw.bench_fast_energy[i];
            telemetry.bench_fast_ms[i] = raw.bench_fast_ms[i];
            telemetry.bench_charge_type[i] = raw.bench_charge_type[i];
            telemetry.bench_charge_power[i] = raw.bench_charge_power[i];
            telemetry.bench_charge_energy[i] = raw.bench_charge_energy[i];
            telemetry.bench_charge_ms[i] = raw.bench_charge_ms[i];
        }
    }
    const bool raw_telemetry_valid = telemetry.valid;
    // Fallback: when the live VNext GUI reader is missing/disabled, use the Dobby
    // CombatSnapshot telemetry so shield/switch decisions are not blind.
    if (!telemetry.valid && snapshot_live && snap.in_battle) {
        telemetry = telemetry_from_dobby_snapshot(snap);
    }
    {
        unsigned reader_bits = 0;
        if (snapshot_live) reader_bits |= kReaderDobby;
        if (raw_telemetry_valid && dobby_bridge) reader_bits |= kReaderVnext;
        g_combat_reader_flags.store(reader_bits, std::memory_order_release);
        g_challenge_reader_flags.store(reader_bits, std::memory_order_release);
    }
    // Lock-free Dobby lifecycle/observation trace (stuck-state watchdog + pre-queue gate).
    pgr_sbg::CombatTrace combat_trace{};
    bool have_trace = false;
    if (pgraz_sbg_read_combat_trace) {
        have_trace = pgraz_sbg_read_combat_trace(&combat_trace, int(sizeof(combat_trace)));
    }
    int32_t stuck_state = 0;
    const bool state_stuck =
        pgraz_sbg_combat_state_stuck && pgraz_sbg_combat_state_stuck(now, &stuck_state);
    if (snapshot_live && telemetry.valid) {
        const pgr_sbg::CombatSide &snap_me =
            snap.sides[pgr_sbg::SIDE_PLAYER].present
                ? snap.sides[pgr_sbg::SIDE_PLAYER]
                : snap.sides[snap.actor_side == pgr_sbg::SIDE_OPPONENT ? pgr_sbg::SIDE_OPPONENT
                                                                       : pgr_sbg::SIDE_PLAYER];
        if (snap_me.present) {
            if (telemetry.current_turn <= 0) telemetry.current_turn = snap.current_turn;
            if (telemetry.swap_available_turn <= 0)
                telemetry.swap_available_turn = snap_me.swap_available_turn;
            if (telemetry.remaining_shields < 0) telemetry.remaining_shields = snap_me.remaining_shields;
            if (telemetry.current_shields < 0) telemetry.current_shields = snap_me.current_shields;
            if (telemetry.attack_boosts <= 0)
                telemetry.attack_boosts = snap_me.attack_boosts_to_broadcast;
            if (telemetry.boost_watermark <= 0)
                telemetry.boost_watermark = snap_me.attack_boost_watermark;
            if (telemetry.party_id <= 0) {
                telemetry.party_id = snap_me.party_id > 0 ? snap_me.party_id : snap.party_id;
            }
            if (telemetry.active_fast_turns <= 0)
                telemetry.active_fast_turns = snap_me.fast.duration_turns;
            if (telemetry.move2_purified_exclusive == 0)
                telemetry.move2_purified_exclusive = snap_me.move2_purified_exclusive ? 1 : 0;
        }
    }
    if (have_trace) {
        if (combat_trace.party_id > 0 && telemetry.party_id <= 0)
            telemetry.party_id = combat_trace.party_id;
        if (combat_trace.cinematic_until_ms > now) telemetry.cinematic_watermark = 1;
        // Dobby-observed battle turn (BattleTurnAction.Turn +0x70), swap-available turn
        // (BattleActorState +0x78) and shield sources (0x964F350 / +0x6C).
        if (combat_trace.current_turn > telemetry.current_turn)
            telemetry.current_turn = combat_trace.current_turn;
        if (combat_trace.swap_available_turn > 0)
            telemetry.swap_available_turn = combat_trace.swap_available_turn;
        if (telemetry.remaining_shields < 0 && combat_trace.remaining_shields >= 0)
            telemetry.remaining_shields = combat_trace.remaining_shields;
        if (telemetry.current_shields < 0 && combat_trace.current_shields >= 0)
            telemetry.current_shields = combat_trace.current_shields;
    }
    if (telemetry.valid && telemetry.overfarm_cap <= 0) telemetry.overfarm_cap = kOverfarmCapEnergy;

    bool combat_scope = false;
    bool host_stopping = false;
    bool host_failed = false;
    bool battle_ended_event = false;
    const auto *host = static_cast<const PgrCombatHostApi *>(pgrazor_combat_host_api(1));
    if (host && host->sample) {
        PgrCombatHostSample sample{};
        sample.version = 1;
        sample.size = sizeof(sample);
        if (host->sample(&sample) == 0) {
            combat_scope = sample.battle_scope_active == 1;
            host_stopping = sample.stopping != 0;
            host_failed = sample.failed != 0;
        }
    }
    if (host && host->next_event) {
        char json[1024];
        for (int i = 0; i < 32; ++i) {
            PgrCombatHostEvent ev{};
            const int rc = host->next_event(&ev, json, sizeof(json));
            if (rc != 1) break;
            if (ev.kind == PGR_CBH_EV_BATTLE_ENDED) battle_ended_event = true;
        }
    }
    const bool dobby_in_battle = snapshot_live && snap.in_battle != 0;
    const bool ui_battle = (!telemetry.valid && !telemetry.combat_active && !combat_scope &&
                            !dobby_in_battle) ? ui_battle_present() : false;
    const bool combat = telemetry.valid || telemetry.combat_active || combat_scope || ui_battle ||
                        dobby_in_battle;
    // A live battle must win over a brief host stopping/failed flicker during the latch.
    const bool live_battle = (telemetry.valid && telemetry.combat_active) || ui_battle ||
                             dobby_in_battle;
    const bool manual_leave_prompt = combat && ui_manual_leave_prompt();

    bool input_blocked = false;
    bool shield_prompt = false;
    if (combat && !manual_leave_prompt) {
        try { input_blocked = native_input_blocked(); } catch (...) { input_blocked = false; }
        try { shield_prompt = native_shield_prompt_active(); } catch (...) { shield_prompt = false; }
        // Dobby ShieldModal.Open hook is authoritative when the GUI reader says false.
        if (snapshot_live && snap.shield_modal_open) shield_prompt = true;
        // get_IsInputBlocked / DisableFastAttackInputs observations share the same gate.
        if (have_trace && combat_trace.input_blocked &&
            combat_trace.input_blocked_until_ms > now) {
            input_blocked = true;
        }
    }
    // Clear a stale input_blocked latch after the grace window whenever no shield prompt is
    // up and the Dobby trace is not actively blocking input. Works with or without a fresh
    // snapshot, so a charged move at full energy is never suppressed forever.
    const bool trace_blocks_input = have_trace && combat_trace.input_blocked &&
                                    combat_trace.input_blocked_until_ms > now;
    if (!input_blocked) {
        g_input_blocked_since_ms.store(0, std::memory_order_release);
    } else if (combat && !manual_leave_prompt && snapshot_live && snap.in_battle &&
               snap.shield_modal_open == 0) {
        uint64_t since = g_input_blocked_since_ms.load(std::memory_order_acquire);
        if (!since || now < since) {
            since = now;
            g_input_blocked_since_ms.store(now, std::memory_order_release);
        }
        if (now >= since && now - since >= kInputBlockedGraceMs) {
            input_blocked = false;
            const uint32_t count = g_input_blocked_cleared_count.fetch_add(1, std::memory_order_relaxed) + 1;
            if (__android_log_print && (count <= 3 || (count % 20) == 0)) {
                __android_log_print(4, "PGRazorGBL",
                                    "op=InputGate status=cleared reason=CombatVNext.Start_snapshot_active blocked_ms=%llu cleared=%u",
                                    static_cast<unsigned long long>(now - since), count);
            }
        }
    } else if (input_blocked && combat && !manual_leave_prompt && !shield_prompt) {
        uint64_t since = g_input_blocked_since_ms.load(std::memory_order_acquire);
        if (!since || now < since) {
            since = now;
            g_input_blocked_since_ms.store(now, std::memory_order_release);
        }
        if (pgr_gbl_combat::should_clear_stale_input_block(true, shield_prompt, trace_blocks_input,
                                                           now >= since ? now - since : 0,
                                                           kInputBlockedGraceMs)) {
            input_blocked = false;
            const uint32_t count = g_input_blocked_cleared_count.fetch_add(1, std::memory_order_relaxed) + 1;
            if (__android_log_print && (count <= 3 || (count % 20) == 0)) {
                __android_log_print(4, "PGRazorGBL",
                                    "op=InputGate status=cleared reason=stale_latch_no_prompt blocked_ms=%llu cleared=%u",
                                    static_cast<unsigned long long>(now - since), count);
            }
        }
    } else {
        g_input_blocked_since_ms.store(0, std::memory_order_release);
    }
    // dailies.cpp 1500 ms re-check: if the pressed charged display is still charged (energy
    // not spent / input held), clear the 5000 ms fast-tap pause so it is tried again.
    bool charge_check_due = false;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        charge_check_due = g_match.active && g_match.charge_check &&
                           charge_recheck_due_ms(g_match.charge_ms, now);
    }
    if (charge_check_due) {
        bool still = false;
        const bool evaluated = pressed_charge_still(still);
        {
            std::lock_guard<std::mutex> lock(g_mu);
            if (g_mode == active_mode && g_token == token && g_match.active) {
                MatchState &m = g_match;
                m.charge_check = false;
                // Retry immediately when the press was not accepted (energy still charged) or
                // when the pressed display could not be verified. Only a verified accepted
                // press keeps the fast-tap pause for the minigame.
                if (!evaluated || still) m.charge_ms = 0;  // clear the fast-tap pause and retry now
                if (__android_log_print && !m.post_match_silence) {
                    const char *detail = evaluated ? (still ? "still_charged_retry" : "energy_spent")
                                                   : "display_unavailable";
                    log_decision_locked("CHARGE_CHECK", telemetry.energy,
                                        telemetry.incoming_charged_id > 0 ? 1 : 0, telemetry.shield_choice,
                                        0, "charge_check", 0.0, telemetry.foe_type[0], telemetry.foe_type[1],
                                        0, detail, active_mode, token);
                }
            }
        }
        clear_pressed_charge();
    }

    Action action = Action::NONE;
    bool report = false;
    bool awaiting_combat = false;
    bool drive_ui = false;
    bool started_match = false;
    bool do_swap = false;
    int swap_slot = -1;
    uint64_t swap_target = 0;
    double swap_score = 0.0;
    uint64_t swap_cooldown_ms = 0;
    const char *swap_why = "";
    std::string skip_why;
    std::string charge_why;
    std::string shield_why;
    bool action_want_win = false;
    int swap_foe0 = telemetry.foe_type[0], swap_foe1 = telemetry.foe_type[1];
    int completion_result = -1;
    Telemetry diag_telemetry{};
    bool diag_only = false;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        if (g_mode == Mode::OFF || g_token != token) {
            log_guard_locked("early_return:session_changed", active_mode, token);
            return;
        }
        MatchState &m = g_match;
        // ShieldEV / MatchEnd shield reconciliation happens before any decision or log.
        reconcile_shields_locked(telemetry, m);
        if (m.active && have_trace && combat_trace.current_turn > m.turns)
            m.turns = combat_trace.current_turn;
        if (m.active && telemetry.party_id <= 0 && have_trace && combat_trace.party_id > 0)
            telemetry.party_id = combat_trace.party_id;
        // Keep the persistent POD match ledger current before EndCombatBattle/ExitState.
        if (m.active && pgraz_sbg_match_ledger_note)
            pgraz_sbg_match_ledger_note(m.turns, m.cmp_wins);
        // Read-only move counting and overfarm headroom for the matchup card/hints. These
        // fields are logged/rendered only; they never feed choose_action or tank decisions.
        if (m.active && telemetry.valid) {
            m.foe_moves.observe(telemetry.foe_energy, telemetry.foe_fast_energy);
            const pgr_tactics::CatchHint hint = pgr_tactics::catch_hint(
                m.foe_moves, telemetry.foe_energy, telemetry.foe_fast_energy,
                telemetry.foe_charge_energy[0], telemetry.foe_charge_energy[1]);
            telemetry.foe_fast_count = hint.fast_count;
            telemetry.catch_fast_to_charge = hint.fast_moves_to_charge;
            if (hint.next_cost > 0 && telemetry.foe_energy >= hint.next_cost) telemetry.catch_state = 3;
            else if (hint.catch_swap) telemetry.catch_state = 2;
            else if (hint.next_cost > 0) telemetry.catch_state = 1;
            // Align fast-move DurationTurns (+0x28) and EnergyDelta (+0x2C) with the
            // configurable overfarm cap.
            telemetry.active_fast_turns = pgr_tactics::fast_move_turns_aligned(
                telemetry.active_fast_turns, telemetry.active_fast_ms);
            if (telemetry.overfarm_cap <= 0) telemetry.overfarm_cap = kOverfarmCapEnergy;
            int costs[2] = {telemetry.active_charge_energy[0], telemetry.active_charge_energy[1]};
            telemetry.overfarm_headroom = pgr_tactics::overfarm_headroom_capped(
                telemetry.energy, costs, 2, telemetry.overfarm_cap, telemetry.active_fast_energy);
        }
        // Read-only telemetry snapshot: keep species/type/HP/bench/cooldown fields alive
        // across transition frames (invalid live sample) while a match is still active.
        if (telemetry.valid) {
            g_last_telemetry = telemetry;
            g_last_valid_telemetry_ms.store(now, std::memory_order_release);
        } else if (m.active && g_last_telemetry.valid &&
                   (combat || ui_scene_transition_active(now) ||
                    g_gesture_disabled.load(std::memory_order_acquire) ||
                    (g_last_valid_telemetry_ms.load(std::memory_order_acquire) && now > 0 &&
                     now >= g_last_valid_telemetry_ms.load(std::memory_order_acquire) &&
                     now - g_last_valid_telemetry_ms.load(std::memory_order_acquire) <=
                         kTelemetryHoldMs))) {
            Telemetry cached = g_last_telemetry;
            cached.combat_active = 1;
            g_last_telemetry = cached;
        } else {
            g_last_telemetry = telemetry;
        }
        diag_only = false;
        diag_telemetry = telemetry;
        if (!telemetry.valid && m.active && g_last_telemetry.valid &&
            (ui_scene_transition_active(now) ||
             g_gesture_disabled.load(std::memory_order_acquire))) {
            diag_telemetry = g_last_telemetry;
            diag_only = true;
        }
        if (!m.active) {
            const bool post_hold = g_post_match_hold.load(std::memory_order_acquire);
            const bool new_enter = post_hold && have_trace && combat_trace.state_enter_ms &&
                combat_trace.state_enter_ms != g_post_match_hold_enter_ms;
            if (post_hold && new_enter) {
                // A fresh CombatVNextBattleState.EnterState proves a new match started.
                g_post_match_hold.store(false, std::memory_order_release);
                g_post_match_hold_enter_ms = 0;
            } else if (post_hold && combat) {
                // Lingering post-match/results-screen combat signals: stay silent instead
                // of latching a fake match and looping Decision/STAY ticks.
                awaiting_combat = true;
            } else {
                if (post_hold) {
                    g_post_match_hold.store(false, std::memory_order_release);
                    g_post_match_hold_enter_ms = 0;
                }
                // A stopped/failed combat host from another feature is bypassed only while no
                // live battle is visible; a brief host flicker must not trap AutoWin pre-battle
                // when telemetry.combat_active or the battle UI is already active.
                if (!combat || ((host_stopping || host_failed) && !live_battle)) {
                    awaiting_combat = true;
                    drive_ui = true;
                    if (host_stopping) {
                        log_guard_locked("guard:combat_host_stopping:bypass_prebattle", active_mode, token);
                    } else if (host_failed) {
                        log_guard_locked("guard:combat_host_failed:bypass_prebattle", active_mode, token);
                    }
                    if (state_stuck) {
                        if (pgraz_sbg_clear_wait_opponent) pgraz_sbg_clear_wait_opponent();
                        log_guard_locked(stuck_state == 1
                                             ? "guard:watchdog_WaitForOpponentVNext_stuck"
                                             : "guard:watchdog_CombatVNextBattleState_stuck",
                                         active_mode, token);
                    }
                    g_busy.store(false, std::memory_order_release);
                } else {
                    if (!g_last_guard.empty() && g_last_guard.find("early_return:") == std::string::npos) {
                        log_entry("CombatStart", active_mode, token, "combat_guard_cleared", busy_flags_locked());
                        clear_guard_state_locked();
                    }
                    clear_observed_foe_moves_locked();
                    m = MatchState{};
                    m.active = true;
                    m.started = now;
                    m.last_combat = now;
                    m.pod_bait_x100 = 100;
                    started_match = true;
                    reconcile_shields_locked(telemetry, m);
                    if (pgraz_sbg_foe_predictor_reset) pgraz_sbg_foe_predictor_reset();
                    if (pgraz_sbg_match_ledger_reset) pgraz_sbg_match_ledger_reset();
                    g_busy.store(true, std::memory_order_release);
                }
            }
        }
        if (!awaiting_combat) {
        // Reconcile swap commit verification and authoritative switch timers before
        // any decision; an uncommitted swap keeps banked=1 and retries are bounded.
        if (m.active && telemetry.valid) {
            bool swap_committed_now = false;
            reconcile_swap_state_locked(m, telemetry, now, swap_committed_now);
            if (swap_committed_now) {
                ++m.swaps_ok;
                if (__android_log_print) {
                    log_action_locked("SWAP", "smart_battle", "swap-committed", active_mode, token);
                }
            }
        }
        // Latch real opponent moves/types as soon as live combat telemetry is available.
        if (m.active && telemetry.valid) {
            if (telemetry.current_turn > m.turns) m.turns = telemetry.current_turn;
            if (telemetry.current_turn > m.last_turn_seen)
                m.last_turn_seen = telemetry.current_turn;
            // POD foe predictor candidates from telemetry (cold owner thread, fixed-size).
            if (pgraz_sbg_foe_predictor_set_candidate && telemetry.foe_dex > 0) {
                if (m.pod_candidate_dex != telemetry.foe_dex) {
                    m.pod_candidate_dex = telemetry.foe_dex;
                    // Keep this match's pred_hits/pred_misses while swapping the candidate set.
                    if (pgraz_sbg_foe_predictor_reset_candidates)
                        pgraz_sbg_foe_predictor_reset_candidates();
                    else if (pgraz_sbg_foe_predictor_reset)
                        pgraz_sbg_foe_predictor_reset();
                    int slot = 0;
                    for (int i = 0; i < 2 && slot < 4; ++i) {
                        if (telemetry.foe_charge_power[i] <= 0 &&
                            telemetry.foe_charge_energy[i] <= 0)
                            continue;
                        const int32_t id = i == 0
                            ? (telemetry.foe_charge_type[0] > 0 ? telemetry.foe_charge_type[0] : 100)
                            : 100 + (telemetry.foe_charge_type[1] > 0
                                         ? telemetry.foe_charge_type[1]
                                         : (telemetry.foe_charge_type[0] > 0
                                                ? telemetry.foe_charge_type[0]
                                                : 1));
                        pgraz_sbg_foe_predictor_set_candidate(
                            slot, id, telemetry.foe_charge_energy[i],
                            telemetry.foe_charge_power[i], 0, 0);
                        ++slot;
                    }
                }
                if (pgraz_sbg_foe_predictor_observe && telemetry.foe_energy > 0) {
                    pgraz_sbg_foe_predictor_observe(
                        telemetry.foe_energy, telemetry.foe_fast_energy, telemetry.foe_shields,
                        telemetry.foe_hp, telemetry.hp);
                }
            }
            if (pgraz_sbg_foe_predictor_read) {
                pgr_sbg::FoeMovePredictor fp{};
                if (pgraz_sbg_foe_predictor_read(&fp, int(sizeof(fp)))) {
                    m.pod_role = fp.valid ? int(fp.last_role) : 0;
                    m.pod_bait_x100 = pgraz_sbg_foe_predictor_bait_x100
                                          ? int(pgraz_sbg_foe_predictor_bait_x100())
                                          : 100;
                }
            }
            observe_foe_moves_locked(telemetry);
            m.predictor.observe_foe(telemetry.foe_dex, telemetry.foe_energy,
                                    telemetry.foe_fast_type, telemetry.foe_fast_power,
                                    telemetry.foe_fast_energy, telemetry.foe_charge_type,
                                    telemetry.foe_charge_power, telemetry.foe_charge_energy,
                                    telemetry.valid, telemetry.foe_type[0], telemetry.foe_type[1]);
            const bool want_win_ev = active_mode == Mode::AUTO_WIN ||
                                     (active_mode == Mode::SCHEDULED && scheduled_win);
            const pgr_gbl_predict::ShieldEvInput si = make_shield_ev_input(
                telemetry, m.predictor, want_win_ev, m.pod_role, m.pod_bait_x100);
            m.predictor.last_shield_ev = pgr_gbl_predict::shield_ev(si);
            // Arm the monotonic 0-turn post-charge deadline even if the frame that saw the
            // charge land slipped past the old single-tick boolean window.
            if (m.last_charge &&
                pgr_gbl_predict::post_charge_swap_window(now, m.last_charge, kChargeSwitchLockMs,
                                                         telemetry.active_fast_ms)) {
                const uint64_t until = pgr_gbl_predict::post_charge_window_until(
                    m.last_charge, kChargeSwitchLockMs, telemetry.active_fast_ms);
                if (until > m.post_charge_window_until) m.post_charge_window_until = until;
            }
        }
        // Black-screen, minigame and scene-transition pauses must not age the end grace
        // while combat/UI or a transition is still active.
        const bool in_transition = ui_scene_transition_active(now);
        if (combat || in_transition) m.last_combat = now;

        const bool timed_out = m.started && now >= m.started && now - m.started >= kWatchdogMs;
        // A host stopping/failed event ends an active match, but never on the tick that
        // just latched AutoWin from a live battle (brief host flicker).
        const bool host_ended = !started_match && (host_stopping || host_failed);
        const bool grace_expired = m.last_combat && now >= m.last_combat &&
                                   now - m.last_combat >= kEndGraceMs && !in_transition;
        // CompletePvpVNextCombatBattle (0xABD3B44) / EndCombatBattle (0x96EB83C) trace
        // timestamps end the active match on the hook event itself.
        const bool hook_completed = m.active && have_trace &&
            ((combat_trace.complete_last_ms && combat_trace.complete_last_ms >= m.started &&
              combat_trace.complete_last_ms <= now) ||
             (combat_trace.state_end_ms && combat_trace.state_end_ms >= m.started &&
              combat_trace.state_end_ms <= now));
        const bool state_timeout = state_stuck && !m.watchdog_quit;
        const bool battle_over = host_ended || battle_ended_event || grace_expired || hook_completed;
        if ((timed_out || state_timeout) && !m.watchdog_quit) {
            m.watchdog_quit = true;
            m.last_quit = now;
            m.quit_attempts = 1;
            action = Action::QUIT_MATCH;
            if (state_timeout) {
                if (have_trace && pgraz_sbg_clear_wait_opponent) pgraz_sbg_clear_wait_opponent();
                if (__android_log_print) {
                    __android_log_print(4, "PGRazorGBL",
                                        "op=Watchdog state=%s reason=stuck_state turn=%d",
                                        stuck_state == 1 ? "WaitForOpponentVNext"
                                                        : "CombatVNextBattleState",
                                        telemetry.current_turn);
                }
            }
        } else if (battle_over || timed_out || m.ended) {
            m.ended = true;
            m.post_match_silence = true;
            // Hold off re-latching post-match/results-screen combat signals as a new match.
            g_post_match_hold.store(true, std::memory_order_release);
            g_post_match_hold_enter_ms = have_trace ? combat_trace.state_enter_ms : 0;
            if (!m.reported) {
                m.reported = true;
                report = true;
                completion_result = -1;
                if (active_mode == Mode::AUTO_WIN) completion_result = 1;
                else if (active_mode == Mode::AUTO_LOSS) completion_result = 0;
                else completion_result = scheduled_win ? 1 : 0;
                if (telemetry.valid) {
                    const double outcome = completion_result == 1 ? 1.0
                        : (completion_result == 0 ? 0.0 : 0.5);
                    m.predictor.note_result(telemetry.foe_dex, outcome);
                }
                // ONE compact match-end summary at Complete/EndCombatBattle. The persistent
                // POD ledger was finalized by the lifecycle hook before the predictor reset,
                // so party_id, turns, cmp_wins, pred_hits and pred_misses stay populated.
                if (!m.summary_logged) {
                    m.summary_logged = true;
                    pgr_sbg::FoeMovePredictor fp{};
                    int pred_hits = 0, pred_misses = 0;
                    if (pgraz_sbg_foe_predictor_read &&
                        pgraz_sbg_foe_predictor_read(&fp, int(sizeof(fp)))) {
                        pred_hits = fp.pred_hits;
                        pred_misses = fp.pred_misses;
                    }
                    pgr_sbg::MatchLedger ledger{};
                    const bool have_ledger = pgraz_sbg_read_match_ledger &&
                        pgraz_sbg_read_match_ledger(&ledger, int(sizeof(ledger)));
                    if (have_ledger) {
                        if (ledger.pred_hits > pred_hits) pred_hits = ledger.pred_hits;
                        if (ledger.pred_misses > pred_misses) pred_misses = ledger.pred_misses;
                    }
                    int turns = m.turns;
                    if (have_trace && combat_trace.current_turn > turns)
                        turns = combat_trace.current_turn;
                    if (have_ledger && ledger.turns > turns) turns = ledger.turns;
                    int cmp_wins = m.cmp_wins;
                    if (have_ledger && ledger.cmp_wins > cmp_wins) cmp_wins = ledger.cmp_wins;
                    int pid = telemetry.party_id > 0 ? telemetry.party_id : snap.party_id;
                    if (pid <= 0 && have_trace) pid = combat_trace.party_id;
                    if (pid <= 0 && have_ledger) pid = ledger.party_id;
                    const int shields_spent =
                        m.shields_start > 0 && m.shields_spent > m.shields_start
                            ? m.shields_start : m.shields_spent;
                    if (__android_log_print) {
                        __android_log_print(
                            4, "PGRazorGBL",
                            "op=MatchEnd sessionToken=%llu party_id=%d turns=%d swaps_ok=%d swaps_blocked=%d "
                            "cmp_wins=%d shields_spent=%d pred_hits=%d pred_misses=%d outcome=%d",
                            static_cast<unsigned long long>(token),
                            pid, turns, m.swaps_ok, m.swaps_blocked, cmp_wins,
                            shields_spent, pred_hits, pred_misses, completion_result);
                    }
                }
            }
            const bool claim_window_elapsed = m.last_claim && now >= m.last_claim &&
                                              now - m.last_claim >= kClaimCooldownMs;
            // CombatRewardStatus 2 (MaxRewardsReceived) / 3 (PlayerBagFull): do not keep
            // tapping the results screen. Close the match and release busy; the reported
            // result lets Batch GBL back off.
            const bool post_match_backoff = pgr_sbg::get_post_match_continue &&
                pgr_sbg::get_post_match_continue() && pgr_sbg::post_match_decision &&
                pgr_sbg::current_reward_status &&
                pgr_sbg::post_match_decision(pgr_sbg::current_reward_status()) == 2;
            if (post_match_backoff) {
                m = MatchState{};
                clear_pressed_charge();
                g_busy.store(false, std::memory_order_release);
            } else if (!combat && claim_window_elapsed) {
                // Reward dismiss was sent and combat is gone: close the match and release busy.
                g_matches_ended.emplace_back(Action::CLAIM_REWARD, token);
                m = MatchState{};
                clear_pressed_charge();
                g_busy.store(false, std::memory_order_release);
            } else if (!m.last_claim || claim_window_elapsed) {
                // One CLAIM_REWARD tap per cooldown window; no same-tick double taps.
                action = Action::CLAIM_REWARD;
                m.last_claim = now;
            }
        } else if (m.active) {
            const bool want_win = active_mode == Mode::AUTO_WIN ||
                                  (active_mode == Mode::SCHEDULED && scheduled_win);
            action_want_win = want_win;
            if (manual_leave_prompt) {
                // Yield immediately while the user backs out or opens the quit prompt.
                m.last_tap = now;
                m.last_charge = now;
                m.last_shield = now;
                m.charge_ms = 0;
                m.charge_check = false;
                clear_pressed_charge();
                log_guard_locked("guard:manual_leave_prompt", active_mode, token);
            } else {
            bool swap_wait = false;
            // Bounded commit verification: while banked=1 and the active slot has not
            // changed, retry the same swap (only inside an active post-charge/forced window
            // or when the cooldown is actually clear), then stop and back off.
            if (!m.swap_pending && m.swap_verify) {
                const bool post_window = m.post_charge_window_until &&
                    now < m.post_charge_window_until &&
                    (!m.last_charge || now >= m.last_charge + kChargeSwitchLockMs);
                const uint64_t local_elapsed = m.last_switch && now >= m.last_switch
                    ? now - m.last_switch : UINT64_MAX;
                const bool timer_clear = telemetry.switch_timer_ms <= 0 &&
                    (!m.last_switch || local_elapsed >= kSwitchCooldownMs);
                const bool retry_legal = post_window || !m.swap_verify_voluntary ||
                    (timer_clear && !input_blocked);
                if (retry_legal && now >= m.swap_verify_next &&
                    m.swap_verify_attempts < kSwapCommitMaxAttempts) {
                    do_swap = true;
                    swap_target = m.swap_verify_target;
                    swap_slot = m.swap_verify_slot;
                    m.swap_voluntary = m.swap_verify_voluntary;
                    swap_why = "swap-verify-retry";
                    swap_cooldown_ms = kSwitchCooldownMs;
                    action = Action::NONE;
                } else if (retry_legal && now < m.swap_verify_next) {
                    action = Action::NONE;
                    swap_wait = true;
                    swap_why = "swap-verify-wait";
                }
            }
            if (m.swap_pending) {
                if (now >= m.swap_since && now - m.swap_since > kSwapOpenGiveUpMs) {
                    // Swap menu never became usable: stop retrying, log once, and back off briefly
                    // without arming the full 45-second switch timer on a UI failure. Keep the
                    // banked target so a later legal window can retry it (TTL still bounds it).
                    m.swap_pending = false;
                    m.swap_target = 0;
                    m.swap_slot = -1;
                    m.swap_verify = false;
                    m.swap_fail_until = now + kSwapFailBackoffMs;
                    swap_why = "swap-timeout";
                } else if (now < m.swap_next) {
                    // Wait between retries without tapping or re-deciding.
                    action = Action::NONE;
                    swap_wait = true;
                    swap_why = "swap-retry-wait";
                } else {
                    do_swap = true;
                    swap_target = m.swap_target;
                    swap_slot = m.swap_slot;
                    swap_why = "swap-retry";
                    swap_cooldown_ms = kSwitchCooldownMs;
                    action = Action::NONE;
                }
            }
            if (!do_swap && !swap_wait && action == Action::NONE) {
                uint64_t cooldown = 0;
                bool shield_evaluated = false;
                pgr_gbl_predict::ShieldEvResult shield_ev_result{};
                const char *shield_src = "unknown";
                const char *shield_decision = "skip";
                action = choose_action(telemetry, want_win, shield_policy, m, now, input_blocked,
                                       shield_prompt, cooldown, skip_why, shield_why,
                                       manual_leave_prompt || input_blocked,
                                       &shield_evaluated, &shield_ev_result, &shield_src,
                                       &shield_decision);
                charge_why = skip_why;
                // Throttled op=ShieldEV telemetry on every shield evaluation, including
                // skipped/gated decisions (toggle off, shields=0, cooldown, paused).
                if (shield_evaluated) {
                    log_shield_ev_locked(shield_ev_result, telemetry,
                                         m.predictor.bait_ratio(telemetry.foe_dex),
                                         shield_decision, shield_src, m.shields_spent,
                                         active_mode, token);
                }
                if (shield_why == "shields=0" || shield_why == "toggle off" ||
                    shield_why == "cooldown" || shield_why == "shield unknown") {
                    log_gbl_action_locked("SHIELD", "skipped", shield_why.c_str(), "no tap", active_mode, token);
                }
                if (action == Action::NONE && skip_why.empty() &&
                    (telemetry.valid || telemetry.combat_active)) {
                    if (now - m.last_tap < kTapCooldownMs) skip_why = "tap_cooldown";
                    else skip_why = "no_ready_input";
                }
            }
            const Telemetry &sw_t = diag_only ? diag_telemetry : telemetry;
            if (want_win && sw_t.valid && sw_t.bench_count > 0 &&
                !do_swap && !swap_wait) {
                // Smart type-based switching: evaluate on every live combat tick (so logs
                // always show swap_score/foe_types/cooldown) while charge/shield actions
                // keep priority over the actual swap. Respect AUTO_LOSS/tanking and pauses.
                // On transition frames (diag_only) this block only emits diagnostics.
                pgr_gbl_switch::SwitchContext ctx;
                ctx.active_type[0] = sw_t.active_type[0];
                ctx.active_type[1] = sw_t.active_type[1];
                if (!ctx.active_type[0] && !ctx.active_type[1]) {
                    if (sw_t.active_fast_type > 0)
                        ctx.active_type[0] = sw_t.active_fast_type;
                    else if (sw_t.active_charge_type[0] > 0)
                        ctx.active_type[0] = sw_t.active_charge_type[0];
                }
                ctx.active_attack = sw_t.active_attack > 0 ? sw_t.active_attack : 170.0;
                ctx.active_defense = sw_t.active_defense > 0 ? sw_t.active_defense : 170.0;
                ctx.active_hp = sw_t.hp;
                ctx.active_max_hp = sw_t.max_hp;
                ctx.active_energy = sw_t.energy;
                ctx.active_shields = sw_t.shields;
                ctx.active_fast.type = sw_t.active_fast_type;
                ctx.active_fast.power = sw_t.active_fast_power;
                ctx.active_fast.energy = sw_t.active_fast_energy;
                ctx.active_fast.seconds = sw_t.active_fast_ms > 0 ? sw_t.active_fast_ms / 1000.0 : 1.0;
                ctx.active_fast.known = sw_t.active_fast_type != 0;
                for (int i = 0; i < 2; ++i) {
                    ctx.active_charged[i].type = sw_t.active_charge_type[i];
                    ctx.active_charged[i].power = sw_t.active_charge_power[i];
                    ctx.active_charged[i].energy = sw_t.active_charge_energy[i];
                    ctx.active_charged[i].seconds = sw_t.active_charge_ms[i] > 0
                        ? sw_t.active_charge_ms[i] / 1000.0 : 2.0;
                    ctx.active_charged[i].known = sw_t.active_charge_type[i] != 0;
                    ctx.active_charged[i].charged = true;
                }
                ctx.foe_type[0] = sw_t.foe_type[0];
                ctx.foe_type[1] = sw_t.foe_type[1];
                ctx.foe_fast.type = sw_t.foe_fast_type;
                ctx.foe_fast.power = sw_t.foe_fast_power;
                ctx.foe_fast.energy = sw_t.foe_fast_energy;
                ctx.foe_fast.seconds = sw_t.foe_fast_ms > 0 ? sw_t.foe_fast_ms / 1000.0 : 1.0;
                ctx.foe_fast.known = sw_t.foe_fast_type != 0;
                for (int i = 0; i < 2; ++i) {
                    ctx.foe_charged[i].type = sw_t.foe_charge_type[i];
                    ctx.foe_charged[i].power = sw_t.foe_charge_power[i];
                    ctx.foe_charged[i].energy = sw_t.foe_charge_energy[i];
                    ctx.foe_charged[i].seconds = sw_t.foe_charge_ms[i] > 0
                        ? sw_t.foe_charge_ms[i] / 1000.0 : 2.0;
                    ctx.foe_charged[i].known = sw_t.foe_charge_type[i] != 0;
                    ctx.foe_charged[i].charged = true;
                }
                ctx.foe_hp = sw_t.foe_hp;
                ctx.foe_max_hp = sw_t.foe_max_hp;
                ctx.foe_shields = sw_t.foe_shields;
                ctx.foe_energy = sw_t.foe_energy;
                ctx.now_ms = now;
                ctx.last_switch_ms = m.last_switch;
                ctx.last_charge_ms = m.last_charge;
                ctx.last_shield_ms = m.last_shield;
                ctx.game_switch_timer_ms = sw_t.switch_timer_ms > 0 ? uint64_t(sw_t.switch_timer_ms) : 0;
                ctx.guaranteed_faint = sw_t.hp <= 0 || sw_t.guaranteed_faint != 0;
                const pgr_gbl_predict::PhaseInfo phase = m.predictor.phase(
                    now, m.last_charge, sw_t.active_fast_ms);
                ctx.fast_move_phase = phase.fast_move_phase;
                // Monotonic post-charge deadline: active only after the charge animation lock
                // and until the stored deadline, so one slipped frame cannot drop the window.
                const bool in_post_charge_window =
                    m.post_charge_window_until && now < m.post_charge_window_until &&
                    (!m.last_charge || now >= m.last_charge + kChargeSwitchLockMs);
                ctx.post_charge_zero_turn = in_post_charge_window;
                ctx.post_charge_window_until_ms = in_post_charge_window ? m.post_charge_window_until : 0;
                ctx.banked_switch = m.banked_swap;
                ctx.force_swap = sw_t.hp <= 0 || sw_t.guaranteed_faint != 0;
                ctx.species_prior = m.predictor.species_prior(sw_t.foe_dex);
                ctx.bait_ratio = m.predictor.bait_ratio(sw_t.foe_dex);
                // Turn gate (SwapAvailableTurn +0x78) and vNext input/cinematic watermark
                // flags produce explicit block reasons inside pgr_gbl_switch::decide().
                ctx.current_turn = sw_t.current_turn;
                ctx.swap_available_turn = sw_t.swap_available_turn;
                ctx.ui_input_blocked = input_blocked;
                ctx.cinematic_watermark = sw_t.cinematic_watermark != 0 ||
                                          telemetry.cinematic_watermark != 0;
                ctx.voluntary_swap_available = !diag_only && !manual_leave_prompt &&
                    (m.swap_fail_until == 0 || now >= m.swap_fail_until);
                ctx.vnext_gui_missing = g_vnext_gui_missing.load(std::memory_order_acquire) &&
                                        !dobby_in_battle;
                ctx.combat_state_v2_available =
                    g_combat_state_v2_available.load(std::memory_order_acquire) || dobby_in_battle;
                ctx.gesture_disabled = g_gesture_disabled.load(std::memory_order_acquire) || diag_only;
                ctx.observed_move_active =
                    m.predictor.foe_charged_pool.observed_count() > 0 ||
                    m.predictor.foe_fast_pool.observed_count() > 0;
                pgr_gbl_switch::BenchMon bench[5];
                for (int i = 0; i < sw_t.bench_count; ++i) {
                    pgr_gbl_switch::BenchMon &b = bench[i];
                    b.index = sw_t.bench_index[i];
                    b.hp = sw_t.bench_hp[i];
                    b.max_hp = sw_t.bench_max_hp[i];
                    b.type[0] = sw_t.bench_type[i][0];
                    b.type[1] = sw_t.bench_type[i][1];
                    if (!b.type[0] && !b.type[1]) {
                        if (sw_t.bench_fast_type[i] > 0)
                            b.type[0] = sw_t.bench_fast_type[i];
                        else if (sw_t.bench_charge_type[i] > 0)
                            b.type[0] = sw_t.bench_charge_type[i];
                    }
                    b.attack = sw_t.bench_attack[i] > 0 ? sw_t.bench_attack[i] : 170.0;
                    b.defense = sw_t.bench_defense[i] > 0 ? sw_t.bench_defense[i] : 170.0;
                    b.fast.type = sw_t.bench_fast_type[i];
                    b.fast.power = sw_t.bench_fast_power[i];
                    b.fast.energy = sw_t.bench_fast_energy[i];
                    b.fast.seconds = sw_t.bench_fast_ms[i] > 0 ? sw_t.bench_fast_ms[i] / 1000.0 : 1.0;
                    b.fast.known = sw_t.bench_fast_type[i] != 0;
                    b.charged[0].type = sw_t.bench_charge_type[i];
                    b.charged[0].power = sw_t.bench_charge_power[i];
                    b.charged[0].energy = sw_t.bench_charge_energy[i];
                    b.charged[0].seconds = sw_t.bench_charge_ms[i] > 0
                        ? sw_t.bench_charge_ms[i] / 1000.0 : 2.0;
                    b.charged[0].known = sw_t.bench_charge_type[i] != 0;
                    b.charged[0].charged = true;
                    b.known = (b.type[0] || b.type[1]) != 0;
                }
                pgr_gbl_switch::Policy policy;
                policy.cooldown_ms = kSwitchCooldownMs;
                policy.switch_lock_ms = kChargeSwitchLockMs;
                pgr_gbl_switch::Decision decision =
                    pgr_gbl_switch::decide(ctx, bench, sw_t.bench_count, policy);
                swap_score = decision.swap_score;
                swap_cooldown_ms = decision.cooldown_ms;
                swap_why = decision.why;
                swap_foe0 = decision.foe_types[0];
                swap_foe1 = decision.foe_types[1];
                // Count voluntary-swap blocks once per reason change (or 1s), never per frame.
                if (!diag_only && decision.swap_index < 0 && decision.why) {
                    const char *why = decision.why;
                    const bool is_block = std::strcmp(why, "swap_turn_locked") == 0 ||
                        std::strcmp(why, "ui_input_blocked") == 0 ||
                        std::strcmp(why, "cinematic_watermark") == 0 ||
                        std::strcmp(why, "cooldown_active") == 0 ||
                        std::strcmp(why, "no_bench") == 0 ||
                        std::strcmp(why, "delta_below_threshold") == 0 ||
                        std::strcmp(why, "voluntary_swap_unavailable") == 0 ||
                        std::strcmp(why, "vnext-gui-missing") == 0 ||
                        std::strcmp(why, "energy carryover") == 0;
                    if (is_block) {
                        const char *last = m.last_swap_block ? m.last_swap_block : "";
                        if (std::strcmp(last, why) != 0 || !m.last_swap_block_ms ||
                            now < m.last_swap_block_ms || now - m.last_swap_block_ms >= 1000) {
                            ++m.swaps_blocked;
                            m.last_swap_block = why;
                            m.last_swap_block_ms = now;
                        }
                    }
                }
                // Strict cooldown gate: never queue a voluntary swap while switchTimerMs > 0,
                // the local cooldown/lock is active, or a voluntary swap is unavailable.
                // Only forced-KO or an active post-charge deadline window bypasses it.
                const bool fast_tap_paused = fast_tap_paused_ms(m.charge_ms, now);
                const bool action_replaceable = action == Action::TAP_FAST || action == Action::NONE;
                const bool can_execute = !diag_only && !input_blocked && !fast_tap_paused &&
                    now >= m.swap_fail_until && action_replaceable;
                const bool can_execute_window = !diag_only && !input_blocked &&
                    now >= m.swap_fail_until && action_replaceable;
                const bool voluntary_ok = pgr_gbl_switch::has_voluntary_swap_available(ctx);
                const bool cooldown_clear = decision.cooldown_ms == 0 &&
                                            sw_t.switch_timer_ms <= 0 && voluntary_ok;
                const bool swap_window = decision.post_charge_window || decision.force_swap;
                bool queued = false;
                if (!diag_only && decision.swap_index >= 0 &&
                    decision.swap_index < sw_t.bench_count &&
                    ((cooldown_clear && can_execute) || (swap_window && can_execute_window))) {
                    do_swap = true;
                    swap_slot = decision.party_index >= 0 ? decision.party_index : decision.swap_index;
                    swap_target = sw_t.bench_id[decision.swap_index];
                    action = Action::NONE;
                    m.swap_voluntary = decision.voluntary_swap && !decision.force_swap;
                    queued = true;
                }
                if (!diag_only) {
                    // Real banked-switch state: a voluntary swap is retained (banked=1)
                    // until a verified commit or TTL, so an uncommitted tap is retried in
                    // a bounded way instead of being dropped on queue. Forced-KO swaps are
                    // transient and never bank a speculative swap.
                    if (queued) {
                        if (decision.force_swap || !decision.voluntary_swap) {
                            m.banked_swap = false;
                            m.banked_slot = -1;
                            m.banked_target = 0;
                            m.banked_since = 0;
                        } else {
                            if (!m.banked_swap || m.banked_slot != decision.party_index) m.banked_since = now;
                            m.banked_swap = true;
                            m.banked_slot = decision.party_index;
                            m.banked_target = sw_t.bench_id[decision.swap_index];
                        }
                    } else if (decision.swap_index >= 0 && !decision.force_swap) {
                        if (!m.banked_swap) m.banked_since = now;
                        m.banked_swap = true;
                        m.banked_slot = decision.party_index;
                        m.banked_target = sw_t.bench_id[decision.swap_index];
                    } else if (decision.best_index >= 0 && decision.best_index < sw_t.bench_count &&
                               decision.net_delta > 0.0 && !decision.force_swap && voluntary_ok) {
                        if (!m.banked_swap || m.banked_slot != decision.best_party_index) {
                            m.banked_since = now;
                            m.banked_slot = decision.best_party_index;
                            m.banked_target = sw_t.bench_id[decision.best_index];
                        }
                        m.banked_swap = true;
                    } else if (decision.force_swap || !want_win) {
                        m.banked_swap = false;
                        m.banked_slot = -1;
                        m.banked_target = 0;
                        m.banked_since = 0;
                    }
                    if (m.banked_swap) {
                        bool target_alive = false;
                        for (int i = 0; i < sw_t.bench_count; ++i) {
                            if (sw_t.bench_id[i] == m.banked_target && sw_t.bench_hp[i] > 0) {
                                target_alive = true;
                                break;
                            }
                        }
                        if (!target_alive ||
                            (m.banked_since && now >= m.banked_since &&
                             now - m.banked_since > kBankedSwapTtlMs)) {
                            m.banked_swap = false;
                            m.banked_slot = -1;
                            m.banked_target = 0;
                            m.banked_since = 0;
                        }
                    }
                }
                if (!m.post_match_silence)
                    log_switch_decision_locked(decision, sw_t, action_name(action), queued,
                                               active_mode, token);
            }
            if (input_blocked && (action == Action::TAP_FAST || action == Action::CHARGE_1 || action == Action::CHARGE_2)) {
                skip_why = "input_blocked";
                action = Action::NONE;
            }
            if (do_swap) {
                // Swap replaces the fast tap for this tick; charge/shield still take priority.
            }
            else if (action == Action::TAP_FAST) m.last_tap = now;
            else if (action == Action::CHARGE_1 || action == Action::CHARGE_2) {
                // last_charge / charge_ms / charge_check are armed only after the native press succeeds.
            }
            else if (action == Action::SHIELD_YES || action == Action::SHIELD_NO) {
                // Shield cooldown is armed after the native call so a missing prompt is retried.
            }
            else if (action == Action::QUIT_MATCH) {
                m.last_quit = now;
                ++m.quit_attempts;
            }
            }
        }
        }
    }
    if (awaiting_combat) {
        if (drive_ui) {
            const std::string stage = gbl_ui_step(token, now);
            const std::string reason =
                "guard:awaiting_CombatStateV2_or_ICombatChallengeService_telemetry:" + stage;
            std::lock_guard<std::mutex> lock(g_mu);
            if (g_mode == active_mode && g_token == token) {
                log_guard_locked(reason.c_str(), active_mode, token);
            }
        }
        return;
    }
    if (report) report_result(completion_result);
    uint64_t switch_timer_ms = 0;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        const uint64_t since_charge = g_match.last_charge && now >= g_match.last_charge ? now - g_match.last_charge : UINT64_MAX;
        const uint64_t since_shield = g_match.last_shield && now >= g_match.last_shield ? now - g_match.last_shield : UINT64_MAX;
        const uint64_t lock_charge = since_charge < kChargeSwitchLockMs ? kChargeSwitchLockMs - since_charge : 0;
        const uint64_t lock_shield = since_shield < kChargeSwitchLockMs ? kChargeSwitchLockMs - since_shield : 0;
        switch_timer_ms = std::max(lock_charge, lock_shield);
        if (telemetry.switch_timer_ms > 0 && uint64_t(telemetry.switch_timer_ms) > switch_timer_ms)
            switch_timer_ms = uint64_t(telemetry.switch_timer_ms);
    }
    if (do_swap) {
        uint64_t ignored = 0;
        NativeDispatch swap;
        try {
            swap = native_dispatch_swap(swap_target, swap_slot, ignored);
        } catch (const UiFailure &failure) {
            swap.ok = false;
            swap.pending = true;
            swap.path = "smart_battle";
            swap.detail = std::string("swap-ui-error:") + (failure.where ? failure.where : "unknown");
        } catch (...) {
            swap.ok = false;
            swap.pending = true;
            swap.path = "smart_battle";
            swap.detail = "swap-exception";
        }
        bool accepted = false;
        bool keep_pending = false;
        bool timed_out = false;
        {
            std::lock_guard<std::mutex> lock(g_mu);
            if (g_mode == active_mode && g_token == token) {
                MatchState &m = g_match;
                if (swap.ok) {
                    // Do not commit state on dispatch alone: verify the active Pokemon
                    // actually changed before arming cooldown / clearing banked / resetting
                    // the outgoing slot. Retries stay bounded in reconcile_swap_state_locked.
                    if (!m.swap_verify || m.swap_verify_target != swap_target) {
                        m.swap_verify_since = now;
                        m.swap_verify_attempts = 0;
                        m.swap_verify_prev_dex = telemetry.active_dex > 0
                            ? telemetry.active_dex : m.last_active_dex;
                    }
                    m.swap_verify = true;
                    m.swap_verify_voluntary = m.swap_voluntary;
                    m.swap_verify_target = swap_target;
                    m.swap_verify_slot = swap_slot;
                    if (m.swap_verify_attempts < 32) ++m.swap_verify_attempts;
                    m.swap_verify_next = now + kSwapRetryMs;
                    m.swap_pending = false;
                    m.swap_target = 0;
                    m.swap_slot = -1;
                    m.swap_since = 0;
                    m.swap_next = 0;
                    m.swap_fail_until = 0;
                    if (m.swap_voluntary) {
                        // Keep banked=1 while the active slot has not changed.
                        if (!m.banked_swap || m.banked_slot != swap_slot) m.banked_since = now;
                        m.banked_swap = true;
                        m.banked_slot = swap_slot;
                        m.banked_target = swap_target;
                    } else {
                        m.banked_swap = false;
                        m.banked_slot = -1;
                        m.banked_target = 0;
                        m.banked_since = 0;
                    }
                    accepted = true;
                } else {
                    // Failed/not-ready dispatch: keep any banked swap and retry the menu
                    // within the bounded give-up window instead of dropping the bank.
                    m.swap_verify = false;
                    m.swap_verify_attempts = 0;
                    m.swap_verify_next = 0;
                    m.swap_verify_since = 0;
                    if (!m.swap_pending) {
                        m.swap_pending = true;
                        m.swap_target = swap_target;
                        m.swap_slot = swap_slot;
                        m.swap_since = now;
                    }
                    if (now >= m.swap_since && now - m.swap_since > kSwapOpenGiveUpMs) {
                        m.swap_pending = false;
                        m.swap_fail_until = now + kSwapFailBackoffMs;
                        m.swap_target = 0;
                        m.swap_slot = -1;
                        timed_out = true;
                    } else {
                        m.swap_next = now + kSwapRetryMs;
                        keep_pending = true;
                    }
                }
                if (__android_log_print) {
                    log_action_locked("SWAP", swap.path.empty() ? "smart_battle" : swap.path.c_str(),
                                      swap.detail.empty() ? swap_why : swap.detail.c_str(), active_mode, token);
                    const std::string why = std::string(swap_why ? swap_why : "") + ":" +
                        (swap.detail.empty() ? "unknown" : swap.detail) +
                        (keep_pending ? ":pending" : "") + (timed_out ? ":timeout" : "") +
                        (swap.ok ? ":verify" : "");
                    log_decision_locked("SWAP", telemetry.energy, telemetry.incoming_charged_id > 0 ? 1 : 0,
                                        telemetry.shield_choice, switch_timer_ms,
                                        swap.path.empty() ? "smart_battle" : swap.path.c_str(), swap_score,
                                        swap_foe0, swap_foe1, swap_cooldown_ms, why.c_str(),
                                        active_mode, token);
                }
            }
        }
        if (timed_out) native_dismiss_swap_ui();
        if (accepted) deliver_action(Action::SWAP, token);
    } else if (action == Action::CLAIM_REWARD) {
        // Reward dismiss is a screen tap handled by the Java bridge, not a native combat action.
        deliver_action(action, token);
    } else if (action != Action::NONE) {
        // Fast-taps, charged moves and shield decisions go through the same vNext /
        // smart-battle metadata handles that the working Rocket path uses. No shell
        // input / InputManager.injectInputEvent is needed.
        const NativeDispatch native = dispatch_native_combat(action, telemetry);
        {
            std::lock_guard<std::mutex> lock(g_mu);
            if (g_mode == active_mode && g_token == token) {
                MatchState &m = g_match;
                if (action == Action::CHARGE_1 || action == Action::CHARGE_2) {
                    if (native.ok) {
                        m.last_charge = now;
                        m.charge_ms = now;
                        m.charge_check = true;
                        m.post_charge_window_until = pgr_gbl_predict::post_charge_window_until(
                            now, kChargeSwitchLockMs, telemetry.active_fast_ms);
                        // CMP tie-break win: both sides have a charged move ready and our
                        // attack stat is at least the foe's (or the foe's is unknown).
                        int foe_cost = 0;
                        for (int i = 0; i < 2; ++i) {
                            const int c = telemetry.foe_charge_energy[i];
                            if (c > 0 && (!foe_cost || c < foe_cost)) foe_cost = c;
                        }
                        if (foe_cost > 0 && telemetry.foe_energy >= foe_cost &&
                            (telemetry.foe_attack <= 0 ||
                             telemetry.active_attack >= double(telemetry.foe_attack))) {
                            ++m.cmp_wins;
                        }
                    } else {
                        // Any failed charged press did not open the minigame: retry on the next
                        // fast-tap window instead of locking the move at full energy.
                        const uint64_t retry_backoff = kChargeAttemptCooldownMs > kTapCooldownMs
                                                           ? kChargeAttemptCooldownMs - kTapCooldownMs : 0;
                        m.last_charge = now > retry_backoff ? now - retry_backoff : 0;
                        m.charge_ms = 0;
                        m.charge_check = false;
                        m.post_charge_window_until = 0;
                        clear_pressed_charge();
                    }
                } else if (action == Action::SHIELD_YES || action == Action::SHIELD_NO) {
                    const bool prompt_missing = native.detail == "shield-modal-missing" ||
                                                native.detail == "shield-modal-closed";
                    if (native.ok) {
                        m.last_shield = now;
                        if (action == Action::SHIELD_YES) ++m.shields_spent;
                        if (telemetry.valid && telemetry.incoming_charged_id > 0)
                            m.last_incoming = telemetry.incoming_charged_id;
                    } else if (prompt_missing) {
                        const uint64_t retry_backoff = kShieldCooldownMs > kTapCooldownMs
                                                           ? kShieldCooldownMs - kTapCooldownMs : 0;
                        m.last_shield = now > retry_backoff ? now - retry_backoff : 0;
                    } else {
                        m.last_shield = now;
                    }
                }
                if (action == Action::CHARGE_1 || action == Action::CHARGE_2) {
                    if (native.ok) {
                        g_last_charge_skip_energy = -1;
                        log_gbl_action_locked("CHARGE", "triggered", "energy", native.detail.c_str(),
                                              active_mode, token);
                    } else {
                        log_gbl_action_locked("CHARGE", "skipped",
                                              pgr_gbl_combat::charge_failure_reason(native.detail),
                                              native.detail.c_str(), active_mode, token);
                    }
                } else if (action == Action::SHIELD_YES || action == Action::SHIELD_NO) {
                    if (native.ok) {
                        const bool used = action == Action::SHIELD_YES;
                        log_gbl_action_locked(used ? "SHIELD_USE" : "SHIELD_KEEP", "triggered",
                                              used ? "incoming charged attack" : "kPvp keep shield",
                                              native.detail.c_str(), active_mode, token);
                    } else {
                        log_gbl_action_locked("SHIELD", "skipped",
                                              pgr_gbl_combat::shield_failure_reason(native.detail),
                                              native.detail.c_str(), active_mode, token);
                    }
                } else if (action == Action::TAP_FAST && action_want_win && telemetry.valid &&
                           (charge_why == "energy" || charge_why == "cooldown")) {
                    // Energy below the charged move cost is expected while tapping fast;
                    // log it once per energy value instead of spamming every throttle window.
                    const bool log_skip = charge_why != "energy" ||
                                          g_last_charge_skip_energy != telemetry.energy;
                    if (log_skip) {
                        if (charge_why == "energy") g_last_charge_skip_energy = telemetry.energy;
                        log_gbl_action_locked("CHARGE", "skipped", charge_why.c_str(), "fast tap",
                                              active_mode, token);
                    }
                }
                if (__android_log_print && !(m.post_match_silence && action == Action::QUIT_MATCH)) {
                    const uint64_t since_charge = m.last_charge && now >= m.last_charge ? now - m.last_charge : UINT64_MAX;
                    const uint64_t since_shield = m.last_shield && now >= m.last_shield ? now - m.last_shield : UINT64_MAX;
                    const uint64_t lock_charge = since_charge < kChargeSwitchLockMs ? kChargeSwitchLockMs - since_charge : 0;
                    const uint64_t lock_shield = since_shield < kChargeSwitchLockMs ? kChargeSwitchLockMs - since_shield : 0;
                    uint64_t log_switch_timer = std::max(lock_charge, lock_shield);
                    if (telemetry.switch_timer_ms > 0 && uint64_t(telemetry.switch_timer_ms) > log_switch_timer)
                        log_switch_timer = uint64_t(telemetry.switch_timer_ms);
                    if (action == Action::TAP_FAST || action == Action::CHARGE_1 || action == Action::CHARGE_2 ||
                        action == Action::SHIELD_YES || action == Action::SHIELD_NO) {
                        log_action_locked(action_name(action), native.path.empty() ? "native" : native.path.c_str(),
                                          native.detail.empty() ? "unknown" : native.detail.c_str(), active_mode, token);
                    }
                    const std::string detail = !native.detail.empty() ? native.detail
                        : (!skip_why.empty() ? skip_why : (swap_why ? swap_why : "unknown"));
                    log_decision_locked(action_name(action), telemetry.energy,
                                        telemetry.incoming_charged_id > 0 ? 1 : 0, telemetry.shield_choice,
                                        log_switch_timer, native.path.empty() ? "native" : native.path.c_str(),
                                        swap_score, telemetry.foe_type[0], telemetry.foe_type[1],
                                        swap_cooldown_ms, detail.c_str(), active_mode, token);
                }
                // After the first QUIT_MATCH is dispatched, stop Decision/STAY ticks until
                // the match actually closes (no idle post-match log loop).
                if (action == Action::QUIT_MATCH) m.post_match_silence = true;
            }
        }
        // deliver_action re-checks the token; a changed token drops this action.
        deliver_action(action, token);
    } else if (combat && telemetry.valid && !manual_leave_prompt) {
        // Stay decision: still emit the throttled log with energy/shield/switch timer.
        std::lock_guard<std::mutex> lock(g_mu);
        if (g_mode == active_mode && g_token == token &&
            !g_match.ended && !g_match.post_match_silence &&
            !g_post_match_hold.load(std::memory_order_acquire)) {
            const std::string detail = !skip_why.empty() ? skip_why : (swap_why ? swap_why : "none");
            // Rate-limit repeated STAY/wait lines to one per reason per 2.5s window.
            char stay_key[96];
            std::snprintf(stay_key, sizeof(stay_key), "stay:%d:%llu:%s", int(active_mode),
                          static_cast<unsigned long long>(token), detail.c_str());
            if (std::strcmp(g_stay_log_key, stay_key) != 0 || !g_stay_log_ms ||
                now < g_stay_log_ms || now - g_stay_log_ms >= kStayLogMs) {
                std::snprintf(g_stay_log_key, sizeof(g_stay_log_key), "%s", stay_key);
                g_stay_log_ms = now;
                log_decision_locked("STAY", telemetry.energy, telemetry.incoming_charged_id > 0 ? 1 : 0,
                                    telemetry.shield_choice, switch_timer_ms, "wait", swap_score,
                                    swap_foe0, swap_foe1, swap_cooldown_ms, detail.c_str(),
                                    active_mode, token);
            }
            const std::string cwhy = !charge_why.empty() ? charge_why
                                                           : (skip_why == "input_blocked" ? "button not found" : skip_why);
            if (action_want_win && telemetry.valid &&
                (cwhy == "energy" || cwhy == "cooldown" || cwhy == "button not found")) {
                const bool log_skip = cwhy != "energy" ||
                                      g_last_charge_skip_energy != telemetry.energy;
                if (log_skip) {
                    if (cwhy == "energy") g_last_charge_skip_energy = telemetry.energy;
                    log_gbl_action_locked("CHARGE", "skipped", cwhy.c_str(),
                                          skip_why.empty() ? "none" : skip_why.c_str(), active_mode, token);
                }
            }
        }
    }
}

void fault_disarm_from_host(const char *where) noexcept {
    fault_disarm(where ? where : "host", "external caller reported an exception");
}

// Unity owner-thread tick guard. Any uncaught Failure/exception disarms GBL and logs
// to PGRazorGBL instead of terminating UnityMain with SIGABRT.
void tick(uint64_t tid, const PgrSharedMetadataOutput *metadata) noexcept {
    try {
        tick_impl(tid, metadata);
    } catch (const UiFailure &failure) {
        fault_disarm("tick", failure.where);
    } catch (const std::exception &error) {
        fault_disarm("tick", error.what());
    } catch (...) {
        fault_disarm("tick", "unknown exception");
    }
}

}  // namespace pgr_gbl

// Prediction helpers below use the GBL UI/metadata internals defined in pgr_gbl.
using namespace pgr_gbl;

const char *pgr_gbl::league_summary() {
    std::lock_guard<std::mutex> lock(g_ui_mu);
    static thread_local std::string copy;
    copy = g_league_summary;
    return copy.c_str();
}

const char *pgr_gbl::league_json() {
    std::lock_guard<std::mutex> lock(g_ui_mu);
    static thread_local std::string copy;
    copy = g_league_json;
    return copy.c_str();
}

namespace {
std::string matchup_json_escape(const std::string &text) {
    std::string out;
    for (char c : text) {
        if (c == '"' || c == '\\') out += '\\';
        if (static_cast<unsigned char>(c) >= 32 && static_cast<unsigned char>(c) < 127) out += c;
    }
    return out;
}

std::string species_label_for_dex(int dex) {
    if (dex <= 0) return "Unknown";
    const int n = pgr_pvp::species_count();
    int fallback = -1;
    for (int i = 0; i < n; ++i) {
        if (pgr_pvp::species_dex(i) != dex) continue;
        if (pgr_pvp::species_base(i)) return pgr_pvp::species_name(i);
        if (fallback < 0) fallback = i;
    }
    if (fallback >= 0) return pgr_pvp::species_name(fallback);
    return "Dex " + std::to_string(dex);
}

// Cold move-name cache: resolves HoloPokemonMove enum literals once ("COUNTER", "HYDRO_CANNON"),
// with an empty name when metadata is unavailable (host tests). Never throws.
std::mutex g_move_name_mu;
std::map<int, std::string> g_move_names;
bool g_move_names_tried = false;

std::string cold_move_name(int id) {
    if (id <= 0) return {};
    {
        std::lock_guard<std::mutex> lock(g_move_name_mu);
        auto it = g_move_names.find(id);
        if (it != g_move_names.end()) return it->second;
        if (g_move_names_tried) return {};
    }
    std::map<int, std::string> found;
    try {
        ui_ensure_boot();
        void *enum_k = ui_cls_or_null("Holoholo.Rpc", "HoloPokemonMove");
        if (!enum_k) enum_k = ui_cls_or_null("Holoholo.Rpc", "PokemonMove");
        if (!enum_k && g_boot.meta.class_get_field_from_name && g_boot.meta.field_get_type &&
            g_boot.meta.class_from_type) {
            void *proto = ui_cls_or_null("Holoholo.Rpc", "PokemonProto");
            void *field = proto
                ? ui_fn<void *(*)(void *, const char *)>(g_boot.meta.class_get_field_from_name)(
                      proto, "move1_")
                : nullptr;
            if (field) {
                void *type = ui_fn<void *(*)(void *)>(g_boot.meta.field_get_type)(field);
                enum_k = type
                    ? ui_fn<void *(*)(void *)>(g_boot.meta.class_from_type)(type)
                    : nullptr;
            }
        }
        auto next_field = reinterpret_cast<void *(*)(void *, void **)>(
            dlsym(g_boot.handle, "il2cpp_class_get_fields"));
        auto name_of = reinterpret_cast<const char *(*)(void *)>(
            dlsym(g_boot.handle, "il2cpp_field_get_name"));
        auto flags_of = reinterpret_cast<int (*)(void *)>(
            dlsym(g_boot.handle, "il2cpp_field_get_flags"));
        auto static_get = reinterpret_cast<void (*)(void *, void *)>(
            dlsym(g_boot.handle, "il2cpp_field_static_get_value"));
        if (enum_k && next_field && name_of && static_get) {
            void *iter = nullptr;
            while (void *f = next_field(enum_k, &iter)) {
                if (flags_of && (flags_of(f) & 0x8050) != 0x8050) continue;
                int value = 0;
                static_get(f, &value);
                std::string name = pgr_format_pokemon_move_name(name_of(f));
                if (!name.empty()) found.emplace(value, std::move(name));
            }
        }
    } catch (...) {
        found.clear();
    }
    std::lock_guard<std::mutex> lock(g_move_name_mu);
    g_move_names = std::move(found);
    g_move_names_tried = true;
    auto it = g_move_names.find(id);
    return it != g_move_names.end() ? it->second : std::string();
}

std::string move_buff_tags(int mask) {
    std::string out;
    auto add = [&](const char *tag) {
        if (!out.empty()) out += ' ';
        out += tag;
    };
    if (mask & pgr_sbg::kMoveBuffAtkDown) add("ATK-");
    if (mask & pgr_sbg::kMoveBuffAtkUp) add("ATK+");
    if (mask & pgr_sbg::kMoveBuffDefDown) add("DEF-");
    if (mask & pgr_sbg::kMoveBuffDefUp) add("DEF+");
    if (mask & pgr_sbg::kMoveBuffStat) add("STAT");
    return out;
}

struct MoveDisplay {
    int type = 0, power = 0, energy = 0;
    int id = 0, turns = 1;
    int fast_moves = -1, turns_to_charge = -1;
    int buff_mask = 0;
    std::string name;
};

struct SideDisplay {
    int dex = 0, types[2] = {0, 0}, hp = 0, max_hp = 0, energy = 0;
    MoveDisplay fast;
    MoveDisplay charged[2];
    MoveDisplay predicted[2];
    int predicted_count = 0;
    int move_count = 0;
    bool move_count_certain = false;
};

// Fills fast-move / turn projection for one charged move: fast moves needed from current
// energy, and total turns (fast moves * fast move turns). -1 when inputs are unknown.
void fill_move_projection(MoveDisplay &m, int current_energy, int fast_energy, int fast_turns) {
    m.fast_moves = -1;
    m.turns_to_charge = -1;
    if (m.energy <= 0 || fast_energy <= 0) return;
    const int current = std::max(0, current_energy);
    const int need = std::max(0, m.energy - current);
    m.fast_moves = (need + fast_energy - 1) / fast_energy;
    m.turns_to_charge = m.fast_moves * std::max(1, fast_turns);
}

std::string move_json(const MoveDisplay &m) {
    std::string out = "{\"type\":" + std::to_string(m.type) +
                      ",\"power\":" + std::to_string(m.power) +
                      ",\"energy\":" + std::to_string(m.energy);
    out += ",\"id\":" + std::to_string(m.id);
    out += ",\"name\":\"" + matchup_json_escape(m.name) + "\"";
    out += ",\"turns\":" + std::to_string(m.turns);
    out += ",\"fastMoves\":" + std::to_string(m.fast_moves);
    out += ",\"turnsToCharge\":" + std::to_string(m.turns_to_charge);
    out += ",\"buffMask\":" + std::to_string(m.buff_mask);
    out += ",\"buffTags\":\"" + move_buff_tags(m.buff_mask) + "\"}";
    return out;
}

std::string side_matchup_json(const SideDisplay &s) {
    std::string out = "{\"name\":\"" + matchup_json_escape(species_label_for_dex(s.dex)) + "\"";
    out += ",\"dex\":" + std::to_string(s.dex);
    out += ",\"types\":[" + std::to_string(s.types[0]) + "," + std::to_string(s.types[1]) + "]";
    out += ",\"hp\":" + std::to_string(s.hp) + ",\"maxHp\":" + std::to_string(s.max_hp) +
           ",\"energy\":" + std::to_string(s.energy);
    out += ",\"fast\":" + move_json(s.fast);
    out += ",\"charged\":[";
    for (int i = 0; i < 2; ++i) {
        if (i) out += ",";
        out += move_json(s.charged[i]);
    }
    out += "],\"predicted\":[";
    for (int i = 0; i < s.predicted_count && i < 2; ++i) {
        if (i) out += ",";
        out += move_json(s.predicted[i]);
    }
    out += "]";
    out += ",\"moveCount\":" + std::to_string(s.move_count);
    out += ",\"moveCountCertain\":" + std::to_string(s.move_count_certain ? 1 : 0);
    out += "}";
    return out;
}

// Charged-move count indicator: 2 when two distinct moves are known, 1 when only one is
// known and the second is ruled out/absent, otherwise 1 with certain=false (rendered "1/2?").
void set_move_count(SideDisplay &s, bool first, bool second, bool purified_exclusive, bool own_side,
                    int candidates, int seen, int ruled_out) {
    if (first && second) {
        s.move_count = 2;
        s.move_count_certain = true;
        return;
    }
    if (!first && !second) {
        s.move_count = 0;
        s.move_count_certain = false;
        return;
    }
    s.move_count = 1;
    if (purified_exclusive || own_side) {
        s.move_count_certain = true;
        return;
    }
    if (candidates > 0) {
        if (seen >= 2) {
            s.move_count = 2;
            s.move_count_certain = true;
        } else {
            s.move_count_certain = (seen + ruled_out >= candidates);
        }
    } else {
        s.move_count_certain = false;
    }
}
}  // namespace

const char *pgr_gbl::matchup_json() {
    try {
        Telemetry t;
        FoeObservedMoves observed{};
        bool active = false;
        bool live_mode = false;
        {
            std::lock_guard<std::mutex> lock(g_mu);
            t = g_last_telemetry;
            active = g_match.active;
            live_mode = g_mode != Mode::OFF && g_token != 0;
            if (const FoeObservedMoves *cached = find_observed_foe_locked(0, t.foe_dex, false))
                observed = *cached;
        }
        const bool in_battle = live_mode && active && t.valid && t.combat_active;
        // Display-only copies: fallback guesses never mutate t.foe_charge_type or the switch /
        // shield telemetry. Latched real observations win over guesses.
        int display_fast_type = t.foe_fast_type;
        int display_fast_power = t.foe_fast_power;
        int display_fast_energy = t.foe_fast_energy;
        if (display_fast_type <= 0) {
            if (observed.fast.type > 0) {
                display_fast_type = observed.fast.type;
                display_fast_power = observed.fast.power;
                display_fast_energy = observed.fast.energy;
            } else {
                display_fast_type = t.foe_type[0] > 0 ? t.foe_type[0] : t.foe_type[1];
            }
        }
        int display_charge_type[2] = {t.foe_charge_type[0], t.foe_charge_type[1]};
        int display_charge_power[2] = {t.foe_charge_power[0], t.foe_charge_power[1]};
        int display_charge_energy[2] = {t.foe_charge_energy[0], t.foe_charge_energy[1]};
        bool observed_used[2] = {false, false};
        for (int i = 0; i < 2; ++i) {
            if (display_charge_type[i] <= 0) continue;
            for (int j = 0; j < observed.charge_count && j < 2; ++j) {
                if (!observed_used[j] && observed.charged[j].type == display_charge_type[i]) {
                    observed_used[j] = true;
                    break;
                }
            }
        }
        for (int i = 0; i < 2; ++i) {
            if (display_charge_type[i] > 0) continue;
            for (int j = 0; j < observed.charge_count && j < 2; ++j) {
                if (observed_used[j]) continue;
                observed_used[j] = true;
                display_charge_type[i] = observed.charged[j].type;
                display_charge_power[i] = observed.charged[j].power;
                display_charge_energy[i] = observed.charged[j].energy;
                break;
            }
        }
        // Real charged slots (before display-only fallback fills) for the move-count indicator.
        const int real_charge_type[2] = {display_charge_type[0], display_charge_type[1]};
        if (display_charge_type[0] <= 0 && display_charge_type[1] <= 0) {
            display_charge_type[0] = t.foe_type[0];
            display_charge_type[1] = t.foe_type[1] > 0 ? t.foe_type[1] : t.foe_type[0];
        } else if (display_charge_type[0] <= 0 || display_charge_type[1] <= 0) {
            const int missing = display_charge_type[0] <= 0 ? 0 : 1;
            const int other = display_charge_type[1 - missing];
            int fill = other;
            if (t.foe_type[0] > 0 && t.foe_type[0] != other) fill = t.foe_type[0];
            else if (t.foe_type[1] > 0 && t.foe_type[1] != other) fill = t.foe_type[1];
            display_charge_type[missing] = fill;
        }

        // Smart PvP predictor POD (read-only): predicted foe charged pool with buff masks.
        pgr_sbg::FoeMovePredictor fp{};
        bool have_fp = false;
        if (pgraz_sbg_foe_predictor_read &&
            pgraz_sbg_foe_predictor_read(&fp, int(sizeof(fp))) && fp.valid) {
            have_fp = true;
        }
        int cand_count = 0, seen_count = 0, ruled_count = 0;
        for (int c = 0; c < pgr_sbg::kFoePredictorCandidates; ++c) {
            if (fp.candidate_move_ids[c] <= 0) continue;
            ++cand_count;
            if (fp.seen_mask & (1u << c)) ++seen_count;
            if (fp.ruled_out_mask & (1u << c)) ++ruled_count;
        }

        // Active side: detected fast move + known charged moves, with fast-move / turn
        // projections from the live energy and fast-move EnergyDelta.
        const int active_fast_turns =
            pgr_tactics::fast_move_turns_aligned(t.active_fast_turns, t.active_fast_ms);
        SideDisplay act;
        act.dex = t.active_dex;
        act.types[0] = t.active_type[0];
        act.types[1] = t.active_type[1];
        act.hp = t.hp;
        act.max_hp = t.max_hp;
        act.energy = t.energy;
        act.fast.type = t.active_fast_type;
        act.fast.power = t.active_fast_power;
        act.fast.energy = t.active_fast_energy;
        act.fast.id = t.active_fast_id;
        act.fast.turns = active_fast_turns;
        act.fast.name = cold_move_name(t.active_fast_id);
        for (int i = 0; i < 2; ++i) {
            MoveDisplay &m = act.charged[i];
            m.type = t.active_charge_type[i];
            m.power = t.active_charge_power[i];
            m.energy = t.active_charge_energy[i];
            m.id = t.active_charge_id[i];
            m.turns = pgr_tactics::fast_move_turns_aligned(0, t.active_charge_ms[i]);
            m.buff_mask = t.active_charge_buff[i];
            m.name = cold_move_name(m.id);
            if (m.buff_mask == 0 && !m.name.empty())
                m.buff_mask = pgr_gbl_predict::move_buff_bits(m.name.c_str());
            fill_move_projection(m, t.energy, t.active_fast_energy, active_fast_turns);
            if (m.type > 0 || m.id > 0) act.predicted[act.predicted_count++] = m;
        }
        {
            const int k0 = (t.active_charge_id[0] > 0) ? t.active_charge_id[0]
                : (t.active_charge_type[0] > 0 ? 1000 + t.active_charge_type[0] : 0);
            const int k1 = (t.active_charge_id[1] > 0) ? t.active_charge_id[1]
                : (t.active_charge_type[1] > 0 ? 1000 + t.active_charge_type[1] : 0);
            const bool two = k0 != 0 && k1 != 0 && k0 != k1;
            set_move_count(act, k0 != 0 || k1 != 0, two, t.move2_purified_exclusive != 0, true, 0,
                           0, 0);
        }

        // Foe side: display slots plus Smart PvP predictions (seen candidates first, then
        // candidates not ruled out; buff tags come from the candidate buff mask).
        const int foe_fast_turns = pgr_tactics::fast_move_turns_aligned(0, t.foe_fast_ms);
        SideDisplay foe;
        foe.dex = t.foe_dex;
        foe.types[0] = t.foe_type[0];
        foe.types[1] = t.foe_type[1];
        foe.hp = t.foe_hp;
        foe.max_hp = t.foe_max_hp;
        foe.energy = t.foe_energy;
        foe.fast.type = display_fast_type;
        foe.fast.power = display_fast_power;
        foe.fast.energy = display_fast_energy;
        foe.fast.id = t.foe_fast_id;
        foe.fast.turns = foe_fast_turns;
        foe.fast.name = cold_move_name(t.foe_fast_id);
        int foe_id[2] = {t.foe_charge_id[0], t.foe_charge_id[1]};
        int foe_buff[2] = {t.foe_charge_buff[0], t.foe_charge_buff[1]};
        bool cand_used[pgr_sbg::kFoePredictorCandidates] = {};
        if (have_fp) {
            for (int i = 0; i < 2; ++i) {
                if (foe_id[i] <= 0) {
                    for (int c = 0; c < pgr_sbg::kFoePredictorCandidates; ++c) {
                        if (cand_used[c] || fp.candidate_move_ids[c] <= 0) continue;
                        if (fp.candidate_costs[c] == display_charge_energy[i]) {
                            foe_id[i] = fp.candidate_move_ids[c];
                            foe_buff[i] = fp.candidate_buff_mask[c];
                            cand_used[c] = true;
                            break;
                        }
                    }
                } else {
                    for (int c = 0; c < pgr_sbg::kFoePredictorCandidates; ++c) {
                        if (fp.candidate_move_ids[c] == foe_id[i]) {
                            if (foe_buff[i] == 0) foe_buff[i] = fp.candidate_buff_mask[c];
                            cand_used[c] = true;
                            break;
                        }
                    }
                }
            }
        }
        for (int i = 0; i < 2; ++i) {
            MoveDisplay &m = foe.charged[i];
            m.type = display_charge_type[i];
            m.power = display_charge_power[i];
            m.energy = display_charge_energy[i];
            m.id = foe_id[i];
            m.turns = pgr_tactics::fast_move_turns_aligned(0, t.foe_charge_ms[i]);
            m.buff_mask = foe_buff[i];
            m.name = cold_move_name(m.id);
            if (m.buff_mask == 0 && !m.name.empty())
                m.buff_mask = pgr_gbl_predict::move_buff_bits(m.name.c_str());
            if (real_charge_type[i] > 0 || m.id > 0)
                fill_move_projection(m, t.foe_energy, display_fast_energy, foe_fast_turns);
        }
        auto add_pred = [&](const MoveDisplay &src) {
            if (foe.predicted_count >= 2) return;
            if (src.id <= 0 && src.type <= 0) return;
            for (int k = 0; k < foe.predicted_count; ++k) {
                if (src.id > 0 && foe.predicted[k].id == src.id && src.type == foe.predicted[k].type)
                    return;
                if (src.id <= 0 && foe.predicted[k].id <= 0 && src.type == foe.predicted[k].type)
                    return;
            }
            foe.predicted[foe.predicted_count++] = src;
        };
        for (int i = 0; i < 2; ++i) {
            if (foe_id[i] > 0) add_pred(foe.charged[i]);
        }
        if (have_fp) {
            for (int pass = 0; pass < 2; ++pass) {
                for (int c = 0; c < pgr_sbg::kFoePredictorCandidates; ++c) {
                    if (fp.candidate_move_ids[c] <= 0) continue;
                    if (fp.ruled_out_mask & (1u << c)) continue;
                    const bool seen = (fp.seen_mask & (1u << c)) != 0;
                    if ((pass == 0) != seen) continue;
                    MoveDisplay m;
                    m.id = fp.candidate_move_ids[c];
                    m.energy = fp.candidate_costs[c];
                    m.power = fp.candidate_power[c];
                    m.turns = fp.candidate_turns[c] > 0 ? fp.candidate_turns[c] : 1;
                    m.buff_mask = fp.candidate_buff_mask[c];
                    m.name = cold_move_name(m.id);
                    if (m.buff_mask == 0 && !m.name.empty())
                        m.buff_mask = pgr_gbl_predict::move_buff_bits(m.name.c_str());
                    for (int i = 0; i < 2; ++i) {
                        if (foe.charged[i].id == m.id) m.type = foe.charged[i].type;
                    }
                    fill_move_projection(m, t.foe_energy, display_fast_energy, foe_fast_turns);
                    add_pred(m);
                }
            }
        }
        if (foe.predicted_count == 0) {
            for (int i = 0; i < 2; ++i) {
                if (real_charge_type[i] > 0 || foe.charged[i].id > 0) add_pred(foe.charged[i]);
            }
        }
        {
            const int k0 = (foe_id[0] > 0) ? foe_id[0]
                : (real_charge_type[0] > 0 ? 1000 + real_charge_type[0] : 0);
            const int k1 = (foe_id[1] > 0) ? foe_id[1]
                : (real_charge_type[1] > 0 ? 1000 + real_charge_type[1] : 0);
            int distinct = 0;
            int keys[2] = {0, 0};
            if (k0) keys[distinct++] = k0;
            if (k1 && (distinct == 0 || k1 != keys[0])) keys[distinct++] = k1;
            const int shown_seen = have_fp ? seen_count : 0;
            set_move_count(foe, distinct >= 1 || shown_seen >= 1, distinct >= 2 || shown_seen >= 2,
                           t.move2_purified_exclusive != 0, false, have_fp ? cand_count : 0,
                           shown_seen, have_fp ? ruled_count : 0);
        }

        std::string out = "{";
        out += "\"valid\":" + std::to_string(t.valid ? 1 : 0);
        out += ",\"inBattle\":" + std::to_string(in_battle ? 1 : 0);
        out += ",\"matchActive\":" + std::to_string(active ? 1 : 0);
        out += ",\"active\":" + side_matchup_json(act);
        out += ",\"foe\":" + side_matchup_json(foe);
        out += ",\"moveCount\":" + std::to_string(t.foe_fast_count);
        out += ",\"headroom\":" + std::to_string(t.overfarm_headroom);
        out += ",\"catchState\":" + std::to_string(t.catch_state);
        out += ",\"fastToCharge\":" + std::to_string(t.catch_fast_to_charge);
        out += ",\"foeFastCount\":" + std::to_string(t.foe_fast_count);
        out += ",\"overfarmHeadroom\":" + std::to_string(t.overfarm_headroom);
        out += ",\"catchFastToCharge\":" + std::to_string(t.catch_fast_to_charge);
        out += ",\"shieldPolicy\":\"kPvp\",\"shieldChoice\":" + std::to_string(t.shield_choice);
        out += ",\"prediction\":{";
        out += "\"foeFastCount\":" + std::to_string(t.foe_fast_count);
        out += ",\"overfarmHeadroom\":" + std::to_string(t.overfarm_headroom);
        out += ",\"catchState\":" + std::to_string(t.catch_state);
        out += ",\"catchFastToCharge\":" + std::to_string(t.catch_fast_to_charge);
        out += ",\"shieldPolicy\":\"kPvp\",\"shieldChoice\":" + std::to_string(t.shield_choice);
        out += ",\"foeMoveCount\":" + std::to_string(foe.move_count);
        out += ",\"foeMoveCountCertain\":" + std::to_string(foe.move_count_certain ? 1 : 0);
        out += ",\"activeMoveCount\":" + std::to_string(act.move_count);
        out += "}";
        const char *hint = "";
        if (t.catch_state == 3) hint = "foe charge ready";
        else if (t.catch_state == 2) hint = "catch swap: next fast move charges";
        else if (t.catch_state == 1) hint = "foe building energy";
        out += ",\"catchHint\":\"";
        out += hint;
        out += "\"}";
        // Throttled lookup log under PGRazorGBL (never changes a combat decision).
        const std::string key = std::to_string(int(in_battle)) + "|" +
            std::to_string(t.active_dex) + "|" + std::to_string(t.foe_dex) + "|" +
            std::to_string(t.catch_state);
        bool log_now = false;
        {
            std::lock_guard<std::mutex> lock(g_ui_mu);
            if (g_matchup_last_log != key) {
                g_matchup_last_log = key;
                log_now = true;
            }
        }
        if (log_now && __android_log_print) {
            __android_log_print(4, "PGRazorGBL",
                                "op=MatchupCard inBattle=%d active=%s foe=%s moves=%d headroom=%d catch=%d fastToCharge=%d",
                                in_battle ? 1 : 0, species_label_for_dex(t.active_dex).c_str(),
                                species_label_for_dex(t.foe_dex).c_str(), t.foe_fast_count,
                                t.overfarm_headroom, t.catch_state, t.catch_fast_to_charge);
        }
        static thread_local std::string copy;
        copy = out;
        return copy.c_str();
    } catch (...) {
        return "{\"valid\":0,\"inBattle\":0}";
    }
}

extern "C" bool pgr_autopvp_busy() {
    return pgr_gbl::busy();
}

extern "C" const char *pgraz_gbl_combat_state_reader_label() {
    return pgr_gbl::combat_state_reader_label_public();
}

extern "C" const char *pgraz_gbl_challenge_service_reader_label() {
    return pgr_gbl::challenge_service_reader_label_public();
}

extern "C" void pgr_gbl_fault_disarm(const char *where) noexcept {
    try {
        pgr_gbl::fault_disarm_from_host(where);
    } catch (...) {
    }
}
