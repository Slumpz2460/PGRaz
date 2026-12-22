#include "gbl_autopvp.h"

#include "combat_host.h"
#include "runtime_bootstrap.h"
#include "runtime_metadata.h"
#include "shared_metadata.h"
#include "smart_battle.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <map>
#include <mutex>
#include <string>
#include <time.h>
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

namespace pgr_gbl {
namespace {

using namespace pgr_shared_meta;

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
constexpr uint64_t kGuardHeartbeatMs = 15000;
constexpr uint64_t kTickThrottleLogMs = 5000;
constexpr uint64_t kUiActionMs = 650;
constexpr int64_t kGreatLeagueId = 1;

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
uint64_t g_last_guard_ms = 0;
uint64_t g_last_tick_guard_ms = 0;
std::map<std::string, uint64_t> g_guard_seen_ms;
const PgrSharedMetadataOutput *g_metadata = nullptr;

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
                  "busyFlags=0x%x guardReason=%s CombatStateV2=n/a ICombatChallengeService=n/a",
                  int(mode), mode_name(mode), static_cast<unsigned long long>(token),
                  action_name ? action_name : "NONE", path ? path : "unknown",
                  detail ? detail : "unknown", busy_flags_locked(), "native_dispatch");
    __android_log_print(4, "PGRazorGBL", "%s", line);
}

void clear_match_locked() {
    g_match = MatchState{};
    g_matches_ended.clear();
}

void clear_ui_stage_locked();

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
std::string g_ui_stage = "idle";
uint64_t g_ui_league_clicked = 0;
int g_ui_league_clicks = 0;
uint64_t g_ui_party_clicked = 0;
int g_ui_party_clicks = 0;
int g_ui_hub_attempts = 0;

void clear_ui_stage_locked() {
    std::lock_guard<std::mutex> ui_lock(g_ui_mu);
    g_ui_stage = "idle";
    g_ui_last_action = 0;
    g_ui_league_clicks = 0;
    g_ui_league_clicked = 0;
    g_ui_party_clicks = 0;
    g_ui_party_clicked = 0;
    g_ui_hub_attempts = 0;
}

std::string ui_set_stage(const std::string &stage) {
    std::lock_guard<std::mutex> lock(g_ui_mu);
    g_ui_stage = stage;
    return stage;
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
        return ui_typename(ui_fn<void *(*)(void *)>(g_boot.meta.class_get_type)(ui_klass(o)));
    } catch (...) {
        return "unknown";
    }
}

std::string ui_typename(void *type) {
    char *raw = ui_fn<char *(*)(void *)>(g_boot.meta.type_get_name)(type);
    ui_require(raw != nullptr, "type name");
    std::string out(raw);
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

template <class T>
T ui_read(void *o, void *f) {
    T value{};
    ui_fn<void (*)(void *, void *, void *)>(g_boot.runtime.field_get_value)(o, f, &value);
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
    T value{};
    std::memcpy(&value, p, sizeof(value));
    return value;
}

std::string ui_text(void *s) {
    if (!s) return {};
    const int n = ui_fn<int (*)(void *)>(ui_exp("string_length"))(s);
    if (n <= 0 || n > 256) return {};
    const uint16_t *chars = ui_fn<const uint16_t *(*)(void *)>(g_boot.runtime.string_chars)(s);
    std::string out;
    for (int i = 0; i < n; ++i) {
        uint32_t c = chars[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < n && chars[i + 1] >= 0xDC00 && chars[i + 1] < 0xE000) {
            c = 0x10000 + ((c - 0xD800) << 10) + (chars[++i] - 0xDC00);
        } else if (c >= 0xD800 && c < 0xE000) {
            c = '?';
        }
        if (c < 0x80) out += char(c);
        else if (c < 0x800) {
            out += char(0xC0 | (c >> 6));
            out += char(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += char(0xE0 | (c >> 12));
            out += char(0x80 | ((c >> 6) & 0x3F));
            out += char(0x80 | (c & 0x3F));
        } else {
            out += char(0xF0 | (c >> 18));
            out += char(0x80 | ((c >> 12) & 0x3F));
            out += char(0x80 | ((c >> 6) & 0x3F));
            out += char(0x80 | (c & 0x3F));
        }
    }
    return out;
}

bool ui_alive(void *o) {
    if (!o) return false;
    static void *m = nullptr;
    if (!m) m = ui_method(ui_cls("UnityEngine", "Object"), "op_Implicit", 1);
    void *args[] = {o};
    return ui_unbox<bool>(ui_invoke(m, nullptr, args));
}

void *ui_type_object(void *k) {
    return ui_fn<void *(*)(void *)>(ui_exp("type_get_object"))(
        ui_fn<void *(*)(void *)>(g_boot.meta.class_get_type)(k));
}

UiRoot ui_find_active(void *k) {
    if (!k) return UiRoot();
    static void *find = nullptr;
    if (!find) find = ui_method(ui_cls("UnityEngine", "Object"), "FindObjectsOfType", 1);
    void *args[] = {ui_type_object(k)};
    return UiRoot(ui_invoke(find, nullptr, args));
}

size_t ui_array_length(void *a) {
    return a ? ui_fn<size_t (*)(void *)>(ui_exp("array_length"))(a) : 0;
}

void *ui_element(void *a, size_t i) {
    return reinterpret_cast<void **>(static_cast<char *>(a) + 32)[i];
}

int32_t ui_gui_state(void *gui) {
    static void *f = nullptr;
    if (!f) f = ui_field_info(ui_cls("Niantic.Holoholo.NUI", "GuiController"), "currentState");
    return ui_read<int32_t>(gui, f);
}

UiRoot ui_screen(void *k, bool opening_too = false) {
    if (!k) return UiRoot();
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
    int size = ui_fn<int (*)(void *, int *)>(g_boot.meta.class_value_size)(klass, &align);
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
    void *field = ui_field_info(ui_klass(panel), "OnClick");
    void *handler = ui_read<void *>(panel, field);
    ui_invoke_delegate(handler, "OnClick");
}

std::string ui_panel_text(void *panel) {
    if (!panel) return {};
    void *field = ui_find_field(ui_klass(panel), "Text");
    if (!field) return {};
    void *text_object = ui_read<void *>(panel, field);
    if (!text_object) return {};
    try {
        std::string value = ui_text(ui_call(text_object, "get_text"));
        if (!value.empty()) return value;
    } catch (const UiFailure &) {
    }
    try {
        return ui_text(text_object);
    } catch (const UiFailure &) {
        return {};
    }
}

bool ui_panel_future(void *panel) {
    if (!panel) return true;
    void *field = ui_find_field(ui_klass(panel), "FutureLeague");
    if (!field) return false;
    int64_t value = 0;
    if (!ui_field_number(panel, field, value)) return false;
    return value != 0;
}

bool ui_battle_present() {
    try {
        ui_ensure_boot();
        return bool(ui_live(ui_cls("Niantic.Holoholo.Combat.UI", "CombatVNextGuiController")));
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
    if (checked_at && now >= checked_at && now - checked_at < 400) return cached;
    checked_at = now;
    cached = false;
    try {
        ui_ensure_boot();
        static void *gui = nullptr;
        if (!gui) gui = ui_cls("Niantic.Holoholo.NUI", "GuiController");
        if (!gui) return false;
        static void *find = nullptr;
        if (!find) find = ui_method(ui_cls("UnityEngine", "Object"), "FindObjectsOfTypeAll", 1);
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
            std::string name = ui_typename(
                ui_fn<void *(*)(void *)>(g_boot.meta.class_get_type)(ui_klass(o)));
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

std::string ui_setup_league(uint64_t now) {
    UiRoot widget = ui_live(ui_cls("Niantic.Holoholo.Combat.LeagueState", "CombatLeagueWidget"));
    if (!widget) {
        std::lock_guard<std::mutex> lock(g_ui_mu);
        g_ui_league_clicks = 0;
        g_ui_league_clicked = 0;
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
    // Safe fallback: the configured league is already selected, continue to the party/queue button.
    if (have_current && current == kGreatLeagueId) return {};

    UiRoot panels = ui_find_active(ui_cls("Niantic.Holoholo.Combat.LeagueState", "CombatLeaguePanel"));
    void *first = nullptr;
    void *target = nullptr;
    if (panels) {
        const size_t n = ui_array_length(panels.get());
        for (size_t i = 0; i < n && i < 16; ++i) {
            void *panel = ui_element(panels.get(), i);
            if (!panel || !ui_alive(panel) || ui_panel_future(panel)) continue;
            if (!first) first = panel;
            std::string label = ui_panel_text(panel);
            for (char &c : label) c = char(std::tolower(static_cast<unsigned char>(c)));
            if (label.find("great") != std::string::npos) {
                target = panel;
                break;
            }
            int64_t id = 0;
            if (void *field = ui_find_field(ui_klass(panel), "data")) {
                void *data = ui_read<void *>(panel, field);
                if (ui_object_league_id(data, id) && id == kGreatLeagueId) {
                    target = panel;
                    break;
                }
            }
        }
    }
    bool can_click = true;
    {
        std::lock_guard<std::mutex> lock(g_ui_mu);
        if (g_ui_league_clicked && now >= g_ui_league_clicked && now - g_ui_league_clicked > 8000) {
            g_ui_league_clicks = 0;
        }
        if (g_ui_league_clicked && now >= g_ui_league_clicked && now - g_ui_league_clicked < 1200) {
            return "league_pick_pending";
        }
        if (g_ui_league_clicks >= 3) can_click = false;
    }
    if (!can_click) return "league_wait";
    void *chosen = target ? target : first;
    if (!chosen) return "league_no_panels";
    ui_click_panel(chosen);
    {
        std::lock_guard<std::mutex> lock(g_ui_mu);
        ++g_ui_league_clicks;
        g_ui_league_clicked = now;
    }
    return target ? "league_selected" : "league_fallback_selected";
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

// ----- Native vNext / smart-battle action dispatch --------------------------
struct NativeDispatch {
    bool ok = false;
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

NativeDispatch native_dispatch_fast(uint64_t &out_ms) {
    NativeDispatch r;
    r.path = "vnext";
    void *rvui_cls = native_class(OC_RVUI);
    if (!rvui_cls) rvui_cls = ui_cls_or_null("Niantic.Holoholo.Combat.UI", "CombatVNextGuiController");
    UiRoot gui = ui_live(rvui_cls);
    if (!gui) { r.detail = "vnext-gui-missing"; return r; }
    void *gesture_field = native_handle(H_RK_VN_GESTURE);
    void *fast_method = native_handle(H_RK_VN_FAST_M);
    void *tap_field = native_handle(H_RK_VN_TAP);
    if (!gesture_field || !fast_method || !tap_field) { r.detail = "vnext-handles-missing"; return r; }
    void *gesture = ui_read<void *>(gui.get(), gesture_field);
    if (!gesture || !ui_alive(gesture)) { r.detail = "vnext-gesture-missing"; return r; }
    void *enabled_field = native_handle(H_RK_VN_ENABLED);
    if (enabled_field) {
        try {
            if (!ui_read<uint8_t>(gesture, enabled_field)) { r.detail = "vnext-gesture-disabled"; return r; }
        } catch (const UiFailure &) {
        }
    }
    void *tap = ui_read<void *>(gesture, tap_field);
    if (!tap) { r.detail = "vnext-tap-missing"; return r; }
    void *args[] = {tap};
    ui_invoke(fast_method, gesture, args);
    r.ok = true;
    r.detail = "fast-ok";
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
    UiRoot ready_objs[8];
    void *ready_ptrs[8] = {nullptr};
    int ready_n = 0;
    for (size_t i = 0; i < n && i < 16 && ready_n < 8; ++i) {
        void *o = ui_element(buttons.get(), i);
        if (!o || !ui_alive(o)) continue;
        bool charged = true, visible = true;
        try {
            if (charged_m) charged = ui_unbox<bool>(ui_invoke(charged_m, o));
            if (visible_m && charged) visible = ui_unbox<bool>(ui_invoke(visible_m, o));
        } catch (const UiFailure &) { continue; }
        if (!charged || !visible) continue;
        if (button_field) {
            void *button = ui_read<void *>(o, button_field);
            if (!button || !ui_alive(button)) continue;
            if (interactable_m) {
                try { if (!ui_unbox<bool>(ui_invoke(interactable_m, button))) continue; }
                catch (const UiFailure &) { continue; }
            }
        }
        ready_objs[ready_n] = UiRoot(o);
        ready_ptrs[ready_n] = ready_objs[ready_n].get();
        if (ready_ptrs[ready_n]) ++ready_n;
    }
    if (ready_n <= 0) { r.detail = "vnext-charge-not-ready"; return r; }
    int pick = wanted_charge;
    if (pick < 0 || pick >= ready_n) pick = 0;
    void *target = ready_ptrs[pick];
    if (!target) { r.detail = "vnext-charge-target-missing"; return r; }
    ui_invoke(charge_method, target);
    r.ok = true;
    r.detail = pick == 0 ? "charge-1-ok" : "charge-2-ok";
    out_ms = clock_ms();
    return r;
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

NativeDispatch dispatch_native_combat(Action action, const Telemetry &telemetry) {
    NativeDispatch out;
    if (!native_metadata_ready()) { out.detail = "metadata-unavailable"; return out; }
    if (action != Action::TAP_FAST && action != Action::CHARGE_1 && action != Action::CHARGE_2 &&
        action != Action::SHIELD_YES && action != Action::SHIELD_NO) {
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
        default: return "NONE";
    }
}

// One navigation action per call; returns the current state name for throttled logs.
std::string gbl_ui_step(uint64_t token, uint64_t now) {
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

        {
            std::string league = ui_setup_league(now);
            if (!league.empty()) return ui_set_stage(league);
        }

        // League already chosen: the battle party is submitted through its own button.
        if (UiRoot party = ui_live(ui_cls("Niantic.Holoholo.Combat.PokemonPartyState", "CombatPokemonPartyWidget"))) {
            bool can_click = true;
            {
                std::lock_guard<std::mutex> lock(g_ui_mu);
                if (g_ui_party_clicked && now >= g_ui_party_clicked && now - g_ui_party_clicked > 8000) {
                    g_ui_party_clicks = 0;
                }
                if (g_ui_party_clicked && now >= g_ui_party_clicked && now - g_ui_party_clicked < 1200) {
                    return ui_set_stage("party_confirm_pending");
                }
                if (g_ui_party_clicks >= 3) can_click = false;
            }
            if (!can_click) return ui_set_stage("party_wait");
            ui_call(party.get(), "SubmitButtonPressed");
            {
                std::lock_guard<std::mutex> lock(g_ui_mu);
                ++g_ui_party_clicks;
                g_ui_party_clicked = now;
            }
            return ui_set_stage("party_submitted");
        }
        {
            std::lock_guard<std::mutex> lock(g_ui_mu);
            g_ui_party_clicks = 0;
            g_ui_party_clicked = 0;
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
            void *entry_cls = ui_cls("Niantic.Holoholo.Combat.VsSeeker", "GoBattleLeagueEntryGuiController");
            UiRoot entry = ui_screen(entry_cls, true);
            if (!entry) entry = ui_live(entry_cls);
            if (entry) {
                ui_call(entry.get(), "OnClick");
                return ui_set_stage("gbl_entry_click");
            }
        }

        // Battle hub opened but the GBL entry was not there yet: show its entry sequence.
        if (UiRoot hub = ui_screen(ui_cls("Niantic.Holoholo.Combat.HubState", "CombatHubGuiController"), true)) {
            int attempts = 0;
            {
                std::lock_guard<std::mutex> lock(g_ui_mu);
                attempts = ++g_ui_hub_attempts;
            }
            if (attempts <= 2) {
                int32_t show = 1;
                void *args[] = {&show};
                ui_call(hub.get(), "ShowEntrySequence", 1, args);
                return ui_set_stage("hub_entry_sequence");
            }
            if (attempts <= 4) {
                int32_t open = 1;
                void *args[] = {&open};
                ui_call(hub.get(), "OpenBattleNowGui", 1, args);
                return ui_set_stage("hub_battle_now");
            }
            return ui_set_stage("hub_wait");
        }
        {
            std::lock_guard<std::mutex> lock(g_ui_mu);
            g_ui_hub_attempts = 0;
        }

        // Map main menu: open it, then press the game's Battle hub button.
        if (UiRoot menu = ui_screen(ui_cls("Niantic.Holoholo.Map.UI", "MainMenuGuiController"), true)) {
            bool open = false;
            if (void *m = ui_method_or_null(ui_klass(menu.get()), "get_MenuOpen", 0)) {
                open = ui_unbox<bool>(ui_invoke(m, menu.get()));
            }
            if (!open) {
                ui_call(menu.get(), "OpenMenu");
                return ui_set_stage("open_menu");
            }
            ui_call(menu.get(), "ClickCombatHub");
            return ui_set_stage("click_combat_hub");
        }
        return ui_set_stage("waiting_for_battle_ui");
    } catch (const UiFailure &failure) {
        return ui_set_stage(std::string("ui_error:") + failure.where);
    } catch (...) {
        return ui_set_stage("ui_error:unknown");
    }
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
            clear_ui_stage_locked();
            g_metadata = nullptr;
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
        clear_ui_stage_locked();
        clear_guard_state_locked();
        g_metadata = nullptr;
    }
    g_busy.store(false, std::memory_order_release);
    g_in_callback.store(false, std::memory_order_release);
    set_action_callback(cb, user);
}

void tick(uint64_t tid, const PgrSharedMetadataOutput *metadata) {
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
    const bool ui_battle = (!telemetry.valid && !telemetry.combat_active && !combat_scope) ?
                           ui_battle_present() : false;
    const bool combat = telemetry.valid || telemetry.combat_active || combat_scope || ui_battle;
    const bool manual_leave_prompt = combat && ui_manual_leave_prompt();

    Action action = Action::NONE;
    bool report = false;
    bool awaiting_combat = false;
    bool drive_ui = false;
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
                awaiting_combat = true;
                // Always drive the pre-battle UI while combat telemetry is unavailable;
                // never stall on CombatStateV2=n/a / ICombatChallengeService=n/a or a
                // stopped/disabled combat host from another feature.
                drive_ui = true;
                if (host_stopping) {
                    log_guard_locked("guard:combat_host_stopping:bypass_prebattle", active_mode, token);
                } else if (host_failed) {
                    log_guard_locked("guard:combat_host_failed:bypass_prebattle", active_mode, token);
                }
                g_busy.store(false, std::memory_order_release);
            } else {
                if (!g_last_guard.empty() && g_last_guard.find("early_return:") == std::string::npos) {
                    log_entry("CombatStart", active_mode, token, "combat_guard_cleared", busy_flags_locked());
                    clear_guard_state_locked();
                }
                m = MatchState{};
                m.active = true;
                m.started = now;
                m.last_combat = now;
                g_busy.store(true, std::memory_order_release);
            }
        }
        if (!awaiting_combat) {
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
            if (manual_leave_prompt) {
                // Yield immediately while the user backs out or opens the quit prompt.
                m.last_tap = now;
                m.last_charge = now;
                m.last_shield = now;
                log_guard_locked("guard:manual_leave_prompt", active_mode, token);
            } else {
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
    if (action != Action::NONE) {
        // Fast-taps, charged moves and shield decisions go through the same vNext /
        // smart-battle metadata handles that the working Rocket path uses. No shell
        // input / InputManager.injectInputEvent is needed.
        if (action == Action::TAP_FAST || action == Action::CHARGE_1 || action == Action::CHARGE_2 ||
            action == Action::SHIELD_YES || action == Action::SHIELD_NO) {
            const NativeDispatch native = dispatch_native_combat(action, telemetry);
            if (__android_log_print) {
                std::lock_guard<std::mutex> lock(g_mu);
                if (g_mode == active_mode && g_token == token) {
                    log_action_locked(action_name(action), native.path.empty() ? "native" : native.path.c_str(),
                                      native.detail.empty() ? "unknown" : native.detail.c_str(), active_mode, token);
                }
            }
        }
        // deliver_action re-checks the token; a changed token drops this action.
        deliver_action(action, token);
    }
}

}  // namespace pgr_gbl

extern "C" bool pgr_autopvp_busy() {
    return pgr_gbl::busy();
}
