#include "gbl_autopvp.h"

#include "combat_host.h"
#include "smart_battle.h"

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <string>
#include <time.h>
#include <utility>
#include <vector>

// Weak reference keeps focused host tests linkable without liblog. The game
// core links liblog, so the production symbol resolves normally.
extern "C" int __android_log_print(int, const char *, const char *, ...)
    __attribute__((weak, format(printf, 3, 4)));

// Optional strong symbol supplied by batch_gbl.cpp. The weak reference keeps this
// translation unit usable in focused host tests without the full batch engine.
extern "C" void pgr_gbl_report_match_end(int result) __attribute__((weak));

namespace pgr_gbl {
namespace {

constexpr uint64_t kTickMinMs = 100;
constexpr uint64_t kTapCooldownMs = 240;
constexpr uint64_t kChargeCooldownMs = 900;
constexpr uint64_t kShieldCooldownMs = 1600;
constexpr uint64_t kQuitFirstDelayMs = 450;
constexpr uint64_t kQuitRetryMinMs = 1800;
constexpr uint64_t kQuitRetryMaxMs = 8000;
constexpr uint64_t kClaimCooldownMs = 900;
constexpr uint64_t kEndGraceMs = 1400;
constexpr uint64_t kWatchdogMs = 180000;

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
    uint64_t last_shield = 0;
    uint64_t last_quit = 0;
    uint64_t last_claim = 0;
    int last_incoming = 0;
    int quit_attempts = 0;
};

std::mutex g_mu;
Mode g_mode = Mode::OFF;
uint64_t g_token = 0;
bool g_scheduled_win = true;
bool g_shield_policy = true;
ActionCallback g_callback = nullptr;
void *g_callback_user = nullptr;
MatchState g_match{};
Telemetry g_last_telemetry{};
std::atomic<bool> g_busy{false};
std::atomic<bool> g_in_callback{false};
std::vector<std::pair<Action, uint64_t>> g_matches_ended;
std::string g_last_guard;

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

void log_entry(const char *op, Mode mode, uint64_t token, const char *guard_reason,
               unsigned busy_flags, int day = 0, int set = 0,
               const char *runtime_enabled = "unknown",
               const char *foreground_gate = "unknown") {
    if (!__android_log_print) return;
    char line[512];
    std::snprintf(line, sizeof(line),
                  "op=%s mode=%d(%s) day=%d set=%d sessionToken=%llu runtimeEnabled=%s "
                  "foregroundGate=%s busyFlags=0x%x guardReason=%s CombatStateV2=n/a "
                  "ICombatChallengeService=n/a",
                  op ? op : "GBL", int(mode), mode_name(mode), day, set,
                  static_cast<unsigned long long>(token),
                  runtime_enabled ? runtime_enabled : "unknown",
                  foreground_gate ? foreground_gate : "unknown", busy_flags,
                  guard_reason ? guard_reason : "none");
    __android_log_print(4, "PGRazorGBL", "%s", line);
}

void log_guard_locked(const char *reason, Mode mode, uint64_t token) {
    const std::string key = std::to_string(int(mode)) + ":" + std::to_string(token) + ":" + reason;
    if (g_last_guard == key) return;
    g_last_guard = key;
    log_entry("Guard", mode, token, reason, busy_flags_locked());
}

void clear_match_locked() {
    g_match = MatchState{};
    g_matches_ended.clear();
}

void report_result(int result) {
    if (pgr_gbl_report_match_end) pgr_gbl_report_match_end(result);
}

uint64_t retry_backoff(int attempts) {
    uint64_t delay = kQuitRetryMinMs;
    for (int i = 1; i < attempts && delay < kQuitRetryMaxMs; ++i) delay *= 2;
    return std::min(delay, kQuitRetryMaxMs);
}

Action choose_action(const Telemetry &t, bool want_win, bool shield_policy,
                     const MatchState &m, uint64_t now, uint64_t &cooldown) {
    cooldown = 0;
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
    if (t.valid) {
        // Shield prompt: the VNext observer reports an incoming charged move when
        // one is queued. One decision per incoming move, with a debounce.
        if (shield_policy && t.incoming_charged_id > 0 && t.shield_choice >= 0 &&
            (t.incoming_charged_id != m.last_incoming || m.last_shield == 0 ||
             now - m.last_shield >= kShieldCooldownMs)) {
            cooldown = kShieldCooldownMs;
            return t.shield_choice > 0 ? Action::SHIELD_YES : Action::SHIELD_NO;
        }
        if (t.energy >= 0 && t.charge_choice >= 0 && t.charge_choice <= 1 &&
            now - m.last_charge >= kChargeCooldownMs) {
            cooldown = kChargeCooldownMs;
            return t.charge_choice == 0 ? Action::CHARGE_1 : Action::CHARGE_2;
        }
    }
    // Tap the fast-attack zone when no charged move is selected (or the state is
    // not readable yet but combat is active).
    if (now - m.last_tap >= kTapCooldownMs) {
        cooldown = kTapCooldownMs;
        return Action::TAP_FAST;
    }
    return Action::NONE;
}

}  // namespace

void set_action_callback(ActionCallback cb, void *user_data) {
    std::lock_guard<std::mutex> lock(g_mu);
    g_callback = cb;
    g_callback_user = user_data;
}

void set_mode(Mode mode, uint64_t session_token) {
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
        g_token = session_token;
        if (mode == Mode::OFF || changed) {
            clear_match_locked();
            g_busy.store(false, std::memory_order_release);
        }
        g_last_guard.clear();
        flags = busy_flags_locked();
    }
    const bool invalid = int(mode) != requested;
    const char *op = mode == Mode::OFF ? "Stop" : "ModeChange";
    const char *reason = invalid ? "early_return:invalid_mode_coerced" :
                         mode == Mode::OFF ? "stop_mode_off" :
                         changed ? "start_or_mode_change" : "mode_unchanged";
    log_entry(op, mode, session_token, reason, flags, 0, 0, "n/a", "n/a");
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

bool deliver_action(Action action, uint64_t session_token) {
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

Telemetry last_telemetry() {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_last_telemetry;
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
        clear_match_locked();
        g_last_guard.clear();
    }
    g_busy.store(false, std::memory_order_release);
    g_in_callback.store(false, std::memory_order_release);
    set_action_callback(cb, user);
}

void tick(uint64_t tid, const PgrSharedMetadataOutput *metadata) {
    (void)metadata;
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
            log_guard_locked("early_return:tick_throttle", active_mode, token);
            return;
        }
        g_match.last_tick = now;
    }

    // Prepare the read-only VNext observer without enabling Smart battling.
    pgr_smart_battle_prepare(tid, metadata);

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
    }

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
    const bool combat = telemetry.valid || telemetry.combat_active || combat_scope;

    Action action = Action::NONE;
    bool report = false;
    int completion_result = -1;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        if (g_mode == Mode::OFF || g_token != token) {
            log_guard_locked("early_return:session_changed", active_mode, token);
            return;
        }
        g_last_telemetry = telemetry;
        MatchState &m = g_match;
        if (!m.active) {
            if (!combat || host_stopping || host_failed) {
                const char *reason = host_stopping ? "guard:combat_host_stopping" :
                                     host_failed ? "guard:combat_host_failed" :
                                     "guard:awaiting_CombatStateV2_or_ICombatChallengeService_telemetry";
                log_guard_locked(reason, active_mode, token);
                g_busy.store(false, std::memory_order_release);
                return;
            }
            if (!g_last_guard.empty() && g_last_guard.find("early_return:") == std::string::npos) {
                log_entry("CombatStart", active_mode, token, "combat_guard_cleared", busy_flags_locked());
                g_last_guard.clear();
            }
            m = MatchState{};
            m.active = true;
            m.started = now;
            m.last_combat = now;
            g_busy.store(true, std::memory_order_release);
        }
        if (combat) m.last_combat = now;

        const bool timed_out = m.started && now >= m.started && now - m.started >= kWatchdogMs;
        const bool battle_over = host_stopping || host_failed || battle_ended_event ||
                                 (m.last_combat && now >= m.last_combat && now - m.last_combat >= kEndGraceMs);
        if (timed_out && !m.watchdog_quit) {
            m.watchdog_quit = true;
            m.last_quit = now;
            m.quit_attempts = 1;
            action = Action::QUIT_MATCH;
        } else if (battle_over || timed_out) {
            m.ended = true;
            if (now - m.last_claim >= kClaimCooldownMs) {
                action = Action::CLAIM_REWARD;
                m.last_claim = now;
            }
            if (!m.reported) {
                m.reported = true;
                report = true;
                completion_result = -1;
                if (active_mode == Mode::AUTO_WIN) completion_result = 1;
                else if (active_mode == Mode::AUTO_LOSS) completion_result = 0;
                else completion_result = scheduled_win ? 1 : 0;
            }
            if (!combat && m.last_claim && now >= m.last_claim && now - m.last_claim >= kClaimCooldownMs) {
                g_matches_ended.emplace_back(Action::CLAIM_REWARD, token);
                m = MatchState{};
                g_busy.store(false, std::memory_order_release);
            }
        } else if (m.active) {
            const bool want_win = active_mode == Mode::AUTO_WIN ||
                                  (active_mode == Mode::SCHEDULED && scheduled_win);
            if (action == Action::NONE) {
                uint64_t cooldown = 0;
                action = choose_action(telemetry, want_win, shield_policy, m, now, cooldown);
            }
            if (action == Action::TAP_FAST) m.last_tap = now;
            else if (action == Action::CHARGE_1 || action == Action::CHARGE_2) m.last_charge = now;
            else if (action == Action::SHIELD_YES || action == Action::SHIELD_NO) {
                m.last_shield = now;
                if (telemetry.valid && telemetry.incoming_charged_id > 0)
                    m.last_incoming = telemetry.incoming_charged_id;
            }
            else if (action == Action::QUIT_MATCH) {
                m.last_quit = now;
                ++m.quit_attempts;
            } else if (action == Action::CLAIM_REWARD) m.last_claim = now;
        }
    }
    if (report) report_result(completion_result);
    if (action != Action::NONE) {
        // deliver_action re-checks the token; a changed token drops this action.
        deliver_action(action, token);
    }
}

}  // namespace pgr_gbl

extern "C" bool pgr_autopvp_busy() {
    return pgr_gbl::busy();
}
