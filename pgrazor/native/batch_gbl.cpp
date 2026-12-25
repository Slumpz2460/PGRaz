#include "batch_gbl.h"

#include "batch_evolution.h"
#include "batch_purify.h"
#include "evolve_transfer.h"
#include "gbl_autopvp.h"

#include <atomic>
#include <cerrno>
#include <exception>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

// Weak reference keeps focused host tests linkable without liblog.
extern "C" int __android_log_print(int, const char *, const char *, ...)
    __attribute__((weak, format(printf, 3, 4)));
// Weak Smart Battle Gen post-match gate. Focused host tests stay linkable without the
// smart_battle_gen translation unit; the full core links its strong definitions.
namespace pgr_sbg {
bool get_post_match_continue() __attribute__((weak));
int post_match_decision(int) __attribute__((weak));
int current_reward_status() __attribute__((weak));
}  // namespace pgr_sbg

// Weak fallbacks keep focused host tests (which stub pgr_gbl) linkable; the strong
// definitions live in gbl_autopvp.cpp in the full core.
namespace pgr_gbl {
__attribute__((weak)) const char *league_summary() { return ""; }
__attribute__((weak)) const char *league_json() { return ""; }
}  // namespace pgr_gbl

namespace {

constexpr const char *kStateFile = "pgrazor-gbl-state.json";
constexpr uint64_t kPersistIntervalMs = 2000;

// Encoded 6 x 5 schedule: {wins, losses}. Day 6 Set 4's cap is Pikachu Libre's 3 wins.
struct RawPlan { int wins; int losses; };
constexpr RawPlan kSchedule[6][5] = {
    {{0, 5}, {0, 5}, {0, 5}, {0, 5}, {0, 5}},
    {{1, 4}, {1, 4}, {1, 4}, {1, 4}, {0, 5}},
    {{5, 0}, {3, 2}, {3, 2}, {4, 1}, {3, 2}},
    {{4, 1}, {4, 1}, {0, 5}, {5, 0}, {5, 0}},
    {{5, 0}, {5, 0}, {5, 0}, {5, 0}, {5, 0}},
    {{5, 0}, {5, 0}, {0, 5}, {3, 2}, {0, 5}},
};

std::mutex g_mu;
bool g_active = false;
uint64_t g_token = 0;
int g_mode = 0;  // pgr_gbl::Mode
std::string g_data_dir, g_account_id, g_day_key;
GblProgress g_progress{};
GblScheduleConfig g_config{};
std::string g_phase = "idle";
std::string g_message = "Choose a mode and day/set, then start.";
uint64_t g_started_ms = 0;
bool g_pending_report = false;
int g_pending_result = -1;
std::atomic<bool> g_session_active{false};
std::atomic<bool> g_ticking{false};

uint64_t clock_ms() {
    timespec t{};
    if (clock_gettime(CLOCK_BOOTTIME, &t) != 0) {
        if (clock_gettime(CLOCK_MONOTONIC, &t) != 0) return 0;
    }
    return uint64_t(t.tv_sec) * 1000 + uint64_t(t.tv_nsec) / 1000000;
}

std::string escape_json(const std::string &text) {
    std::string out;
    out.reserve(text.size() + 8);
    for (unsigned char c : text) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 32) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", unsigned(c));
                    out += buf;
                } else {
                    out += char(c);
                }
        }
    }
    return out;
}

bool json_find_value(const std::string &doc, const char *key, size_t &pos) {
    const std::string needle = std::string("\"") + key + "\"";
    const size_t at = doc.find(needle);
    if (at == std::string::npos) return false;
    const size_t colon = doc.find(':', at + needle.size());
    if (colon == std::string::npos) return false;
    pos = colon + 1;
    while (pos < doc.size() && (doc[pos] == ' ' || doc[pos] == '\t' || doc[pos] == '\n' || doc[pos] == '\r')) ++pos;
    return pos < doc.size();
}

bool json_string(const std::string &doc, const char *key, std::string &out) {
    size_t pos = 0;
    if (!json_find_value(doc, key, pos) || doc[pos] != '"') return false;
    ++pos;
    std::string value;
    while (pos < doc.size()) {
        const char c = doc[pos++];
        if (c == '"') {
            out = value;
            return true;
        }
        if (c == '\\' && pos < doc.size()) {
            const char e = doc[pos++];
            switch (e) {
                case 'n': value += '\n'; break;
                case 'r': value += '\r'; break;
                case 't': value += '\t'; break;
                case '"': value += '"'; break;
                case '\\': value += '\\'; break;
                default: value += e; break;
            }
        } else {
            value += c;
        }
    }
    return false;
}

bool json_int(const std::string &doc, const char *key, int64_t &out) {
    size_t pos = 0;
    if (!json_find_value(doc, key, pos)) return false;
    bool negative = false;
    if (doc[pos] == '-') {
        negative = true;
        ++pos;
    }
    if (pos >= doc.size() || doc[pos] < '0' || doc[pos] > '9') return false;
    int64_t value = 0;
    while (pos < doc.size() && doc[pos] >= '0' && doc[pos] <= '9') {
        value = value * 10 + (doc[pos] - '0');
        ++pos;
    }
    out = negative ? -value : value;
    return true;
}

int option_int(const std::string &options, const char *key, int fallback) {
    const std::string needle = std::string(key);
    size_t at = options.find(needle);
    if (at == std::string::npos) return fallback;
    size_t pos = at + needle.size();
    while (pos < options.size() && (options[pos] == '"' || options[pos] == ' ')) ++pos;
    if (pos >= options.size() || (options[pos] != '=' && options[pos] != ':')) return fallback;
    ++pos;
    while (pos < options.size() && (options[pos] == ' ' || options[pos] == '"')) ++pos;
    bool negative = false;
    if (pos < options.size() && options[pos] == '-') {
        negative = true;
        ++pos;
    }
    if (pos >= options.size() || options[pos] < '0' || options[pos] > '9') return fallback;
    int value = 0;
    while (pos < options.size() && options[pos] >= '0' && options[pos] <= '9') {
        value = value * 10 + (options[pos] - '0');
        ++pos;
        if (value > 1000) return fallback;
    }
    return negative ? -value : value;
}

std::string option_str(const std::string &options, const char *key, const std::string &fallback,
                       size_t max_len = 64) {
    if (!key || !*key) return fallback;
    std::string quoted = std::string("\"") + key + "\"";
    size_t at = options.find(quoted);
    size_t skip = quoted.size();
    if (at == std::string::npos) {
        at = options.find(key);
        skip = std::strlen(key);
    }
    if (at == std::string::npos) return fallback;
    size_t pos = at + skip;
    while (pos < options.size() && (options[pos] == ' ' || options[pos] == '\t')) ++pos;
    if (pos >= options.size() || (options[pos] != '=' && options[pos] != ':')) return fallback;
    ++pos;
    while (pos < options.size() && (options[pos] == ' ' || options[pos] == '\t' || options[pos] == '"')) ++pos;
    std::string out;
    while (pos < options.size() && options[pos] != ',' && options[pos] != '}' &&
           options[pos] != '"' && options[pos] != ' ' && options[pos] != '\t') {
        if (options[pos] == '\\' && pos + 1 < options.size()) ++pos;
        if (out.size() < max_len) out += options[pos];
        ++pos;
    }
    return out.empty() ? fallback : out;
}

std::string state_path(const std::string &data_dir) {
    if (data_dir.empty()) return {};
    if (data_dir.back() == '/') return data_dir + kStateFile;
    return data_dir + "/" + kStateFile;
}

void set_status_locked(const std::string &phase, const std::string &message) {
    g_phase = phase;
    g_message = message;
}

void update_progress_message_locked() {
    const GblSetPlan plan = gbl_schedule(g_progress.day, g_progress.set_index, g_config);
    char buf[192];
    std::snprintf(buf, sizeof(buf), "Day %d Set %d: %d/%d (set %d/%d, completed sets %d)",
                  g_progress.day, g_progress.set_index, g_progress.wins, g_progress.losses,
                  plan.wins, plan.losses, g_progress.completed_sets);
    g_message = buf;
}

bool save_locked() {
    if (g_data_dir.empty()) return false;
    g_progress.session_token = g_token;
    return gbl_state_save(g_data_dir, g_progress);
}

void advance_locked(int result) {
    if (!g_active) return;
    const GblSetPlan plan = gbl_schedule(g_progress.day, g_progress.set_index, g_config);
    if (!plan.valid) {
        g_progress.day = 1;
        g_progress.set_index = 1;
        g_progress.wins = g_progress.losses = 0;
    }
    const GblSetPlan current = gbl_schedule(g_progress.day, g_progress.set_index, g_config);
    const int match_index = g_progress.wins + g_progress.losses;
    bool won = false;
    if (result == 1) won = true;
    else if (result == 0) won = false;
    else won = match_index < current.wins;
    if (won) ++g_progress.wins;
    else ++g_progress.losses;
    g_progress.match_index = g_progress.wins + g_progress.losses;
    if (g_progress.wins + g_progress.losses >= current.wins + current.losses) {
        ++g_progress.completed_sets;
        g_progress.wins = g_progress.losses = 0;
        g_progress.match_index = 0;
        ++g_progress.set_index;
        if (g_progress.set_index > 5) {
            g_progress.set_index = 1;
            ++g_progress.day;
            if (g_progress.day > 6) g_progress.day = 1;
        }
    }
    update_progress_message_locked();
    save_locked();
}

bool current_role_locked(bool &want_win) {
    const GblSetPlan plan = gbl_schedule(g_progress.day, g_progress.set_index, g_config);
    if (!plan.valid) return false;
    const int match_index = g_progress.wins + g_progress.losses;
    if (g_mode == int(pgr_gbl::Mode::AUTO_WIN)) {
        want_win = true;
    } else if (g_mode == int(pgr_gbl::Mode::AUTO_LOSS)) {
        want_win = false;
    } else {
        want_win = match_index < plan.wins;
    }
    return true;
}

}  // namespace

GblSetPlan gbl_schedule(int day, int set_index) {
    GblScheduleConfig config;
    return gbl_schedule(day, set_index, config);
}

GblSetPlan gbl_schedule(int day, int set_index, const GblScheduleConfig &config) {
    GblSetPlan out;
    if (day < 1 || day > 6 || set_index < 1 || set_index > 5) return out;
    RawPlan raw = kSchedule[day - 1][set_index - 1];
    if (day == 6 && set_index == 5) {
        const int wins = config.day6_set5_wins;
        const int losses = config.day6_set5_losses;
        if (wins >= 0 && losses >= 0 && wins + losses >= 0 && wins + losses <= 5) {
            raw.wins = wins;
            raw.losses = losses;
        }
    }
    out.wins = raw.wins;
    out.losses = raw.losses;
    out.win_cap = raw.wins;
    out.loss_cap = raw.losses;
    if (day == 6 && set_index == 4) out.win_cap = 3;  // Pikachu Libre cap
    out.valid = true;
    return out;
}

// Log a batch-GBL fault to PGRazorGBL and disarm the session instead of aborting UnityMain.
void gbl_fault(const char *where, const char *detail) noexcept {
    uint64_t token = 0;
    try {
        {
            std::lock_guard<std::mutex> lock(g_mu);
            token = g_token;
            g_active = false;
            g_pending_report = false;
            g_phase = "error";
            g_message = "Batch GBL paused after an internal error";
            g_session_active.store(false, std::memory_order_release);
        }
        if (__android_log_print) {
            __android_log_print(6, "PGRazorGBL",
                                "op=Fault where=%s detail=%s",
                                where ? where : "unknown", detail ? detail : "unknown");
        }
        pgr_gbl::set_mode(pgr_gbl::Mode::OFF, token);
    } catch (...) {
        // A guard must never terminate UnityMain.
    }
}

bool gbl_state_save(const std::string &data_dir, const GblProgress &progress) {
    const std::string path = state_path(data_dir);
    if (path.empty()) return false;
    mkdir(data_dir.c_str(), 0700);
    const std::string temp = path + ".tmp";
    std::string json = "{";
    json += "\"account_id\":\"" + escape_json(progress.account_id) + "\",";
    json += "\"day_key\":\"" + escape_json(progress.day_key) + "\",";
    json += "\"day\":" + std::to_string(progress.day) + ",";
    json += "\"set_index\":" + std::to_string(progress.set_index) + ",";
    json += "\"match_index\":" + std::to_string(progress.match_index) + ",";
    json += "\"wins\":" + std::to_string(progress.wins) + ",";
    json += "\"losses\":" + std::to_string(progress.losses) + ",";
    json += "\"completed_sets\":" + std::to_string(progress.completed_sets) + ",";
    json += "\"session_token\":" + std::to_string(progress.session_token);
    json += "}\n";
    const int fd = ::open(temp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return false;
    size_t written = 0;
    bool ok = true;
    while (written < json.size()) {
        const ssize_t n = ::write(fd, json.data() + written, json.size() - written);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            ok = false;
            break;
        }
        written += size_t(n);
    }
    if (ok && ::fsync(fd) != 0) ok = false;
    if (::close(fd) != 0) ok = false;
    if (!ok) {
        ::unlink(temp.c_str());
        return false;
    }
    if (::rename(temp.c_str(), path.c_str()) != 0) {
        ::unlink(temp.c_str());
        return false;
    }
    return true;
}

bool gbl_state_load(const std::string &data_dir, GblProgress &progress) {
    const std::string path = state_path(data_dir);
    if (path.empty()) return false;
    const int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) return false;
    std::string doc;
    char buf[512];
    for (;;) {
        const ssize_t n = ::read(fd, buf, sizeof(buf));
        if (n < 0) {
            if (errno == EINTR) continue;
            ::close(fd);
            return false;
        }
        if (n == 0) break;
        doc.append(buf, size_t(n));
        if (doc.size() > 16384) {
            ::close(fd);
            return false;
        }
    }
    ::close(fd);
    GblProgress out;
    int64_t value = 0;
    if (!json_string(doc, "account_id", out.account_id)) return false;
    if (!json_string(doc, "day_key", out.day_key)) return false;
    if (!json_int(doc, "day", value) || value < 1 || value > 6) return false;
    out.day = int(value);
    if (!json_int(doc, "set_index", value) || value < 1 || value > 5) return false;
    out.set_index = int(value);
    if (!json_int(doc, "match_index", value) || value < 0 || value > 5) return false;
    out.match_index = int(value);
    if (!json_int(doc, "wins", value) || value < 0 || value > 5) return false;
    out.wins = int(value);
    if (!json_int(doc, "losses", value) || value < 0 || value > 5) return false;
    out.losses = int(value);
    if (!json_int(doc, "completed_sets", value) || value < 0) return false;
    out.completed_sets = int(value);
    if (!json_int(doc, "session_token", value) || value < 0) out.session_token = 0;
    else out.session_token = uint64_t(value);
    if (out.wins + out.losses != out.match_index || out.match_index > 5) return false;
    progress = out;
    return true;
}

bool pgr_gbl_start_impl(const std::string &data_dir, const std::string &account_id,
                        const std::string &day_key, int start_day, int start_set,
                        int mode, uint64_t session_token, const std::string &options) {
    if (data_dir.empty() || account_id.empty() || day_key.empty()) return false;
    if (mode < 1 || mode > 3 || session_token == 0) return false;
    if (start_day < 1 || start_day > 6 || start_set < 1 || start_set > 5) return false;
    GblScheduleConfig config;
    const int d6w = option_int(options, "day6_set5_wins", option_int(options, "d6s5win", 0));
    const int d6l = option_int(options, "day6_set5_losses", option_int(options, "d6s5loss", 5));
    if (d6w >= 0 && d6l >= 0 && d6w + d6l <= 5) {
        config.day6_set5_wins = d6w;
        config.day6_set5_losses = d6l;
    }
    int shield = option_int(options, "shield", option_int(options, "shield_policy", 1));
    if (shield != 0 && shield != 1) shield = 1;
    const std::string league_tab = option_str(options, "league",
                                              option_str(options, "leagueTab", "auto", 16), 16);
    const int team_slot = option_int(options, "team_slot", option_int(options, "teamSlot", 0));
    const std::string team_name = option_str(options, "team_name",
                                             option_str(options, "teamName", "", 64), 64);
    const int auto_team = option_int(options, "auto_team",
                                     option_int(options, "autoTeam", option_int(options, "auto_pick_team", 1)));

    {
        std::lock_guard<std::mutex> lock(g_mu);
        if (g_active) {
            // Starting a new session cancels the old one immediately.
            g_active = false;
            g_session_active.store(false, std::memory_order_release);
            g_pending_report = false;
        }
        g_data_dir = data_dir;
        g_account_id = account_id;
        g_day_key = day_key;
        g_mode = mode;
        g_token = session_token;
        g_config = config;
        g_progress = GblProgress{};
        GblProgress stored;
        if (gbl_state_load(data_dir, stored) && stored.account_id == account_id && stored.day_key == day_key) {
            g_progress = stored;
        } else {
            g_progress.account_id = account_id;
            g_progress.day_key = day_key;
            g_progress.day = start_day;
            g_progress.set_index = start_set;
        }
        g_progress.account_id = account_id;
        g_progress.day_key = day_key;
        g_progress.session_token = session_token;
        if (g_progress.wins + g_progress.losses >= 5) {
            g_progress.wins = g_progress.losses = g_progress.match_index = 0;
        }
        g_progress.match_index = g_progress.wins + g_progress.losses;
        g_active = true;
        g_pending_report = false;
        g_pending_result = -1;
        g_started_ms = clock_ms();
        set_status_locked("running", "Starting Batch GBL...");
        update_progress_message_locked();
        save_locked();
        g_session_active.store(true, std::memory_order_release);
    }
    // Fresh Settings start: clear any leftover native battle/session state before the new run.
    pgr_gbl::set_mode(pgr_gbl::Mode::OFF, 0);
    pgr_gbl::set_shield_policy(shield != 0);
    pgr_gbl::set_league_config(league_tab.c_str(), team_slot, team_name.c_str(), auto_team != 0);
    pgr_gbl::set_mode(static_cast<pgr_gbl::Mode>(mode), session_token);
    return true;
}

bool pgr_gbl_start(const std::string &data_dir, const std::string &account_id,
                   const std::string &day_key, int start_day, int start_set,
                   int mode, uint64_t session_token, const std::string &options) noexcept {
    try {
        return pgr_gbl_start_impl(data_dir, account_id, day_key, start_day, start_set,
                                  mode, session_token, options);
    } catch (const std::exception &error) {
        gbl_fault("start", error.what());
    } catch (...) {
        gbl_fault("start", "unknown exception");
    }
    return false;
}

void pgr_gbl_stop_impl() {
    uint64_t token = 0;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        token = g_token;
        g_active = false;
        g_pending_report = false;
        g_phase = "stopped";
        g_message = "Batch GBL stopped.";
        save_locked();
        g_session_active.store(false, std::memory_order_release);
    }
    pgr_gbl::set_mode(pgr_gbl::Mode::OFF, 0);
}

void pgr_gbl_stop() noexcept {
    try {
        pgr_gbl_stop_impl();
    } catch (const std::exception &error) {
        gbl_fault("stop", error.what());
    } catch (...) {
        gbl_fault("stop", "unknown exception");
    }
}

bool pgr_gbl_active() {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_active;
}

std::string pgr_gbl_status_json_impl() {
    std::lock_guard<std::mutex> lock(g_mu);
    const GblSetPlan plan = gbl_schedule(g_progress.day, g_progress.set_index, g_config);
    std::string out = "{";
    out += "\"kind\":\"batch-gbl\"";
    out += ",\"mode\":" + std::to_string(g_mode);
    out += ",\"token\":" + std::to_string(g_token);
    out += ",\"sessionToken\":" + std::to_string(g_token);
    out += ",\"phase\":\"" + escape_json(g_phase) + "\"";
    out += ",\"message\":\"" + escape_json(g_message) + "\"";
    out += ",\"day\":" + std::to_string(g_progress.day);
    out += ",\"set\":" + std::to_string(g_progress.set_index);
    out += ",\"setIndex\":" + std::to_string(g_progress.set_index);
    out += ",\"matchIndex\":" + std::to_string(g_progress.wins + g_progress.losses);
    out += ",\"wins\":" + std::to_string(g_progress.wins);
    out += ",\"losses\":" + std::to_string(g_progress.losses);
    out += ",\"winCap\":" + std::to_string(plan.valid ? plan.win_cap : 0);
    out += ",\"lossCap\":" + std::to_string(plan.valid ? plan.loss_cap : 0);
    out += ",\"completedSets\":" + std::to_string(g_progress.completed_sets);
    const char *leagues = pgr_gbl::league_json();
    out += ",\"leagues\":";
    out += (leagues && *leagues) ? leagues : "{}";
    out += ",\"leagueSummary\":\"" + escape_json(pgr_gbl::league_summary()) + "\"";
    out += ",\"active\":";
    out += g_active ? "true" : "false";
    out += "}";
    return out;
}

std::string pgr_gbl_status_json() noexcept {
    try {
        return pgr_gbl_status_json_impl();
    } catch (const std::exception &error) {
        gbl_fault("status", error.what());
    } catch (...) {
        gbl_fault("status", "unknown exception");
    }
    return "{\"kind\":\"batch-gbl\",\"active\":false,\"phase\":\"error\"}";
}

extern "C" void pgr_gbl_report_match_end_impl(int result) {
    std::lock_guard<std::mutex> lock(g_mu);
    if (!g_active) return;
    g_pending_report = true;
    g_pending_result = result;
}

extern "C" void pgr_gbl_report_match_end(int result) noexcept {
    try {
        pgr_gbl_report_match_end_impl(result);
    } catch (const std::exception &error) {
        gbl_fault("report_match_end", error.what());
    } catch (...) {
        gbl_fault("report_match_end", "unknown exception");
    }
}

extern "C" bool pgr_gbl_busy() {
    if (g_session_active.load(std::memory_order_acquire)) return true;
    return pgr_autopvp_busy();
}

extern "C" void pgr_gbl_tick_impl(uint64_t tid, const PgrSharedMetadataOutput *metadata) {
    if (!tid) return;
    if (pgr_evolve_transfer_busy() || pgr_evolution_busy() || pgr_purify_busy()) return;

    // Guard against re-entrant ticks; no lock is held across the engine callback.
    if (g_ticking.exchange(true, std::memory_order_acq_rel)) return;
    struct Reset {
        ~Reset() { g_ticking.store(false, std::memory_order_release); }
    } reset;

    bool active = false;
    int mode = 0;
    uint64_t token = 0;
    bool want_win = true;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        active = g_active;
        mode = g_mode;
        token = g_token;
    }

    // Yield to an unrelated Auto PvP match. Batch GBL may continue driving its own
    // match, because pgr_gbl_tick is what advances both engines.
    if (pgr_autopvp_busy()) {
        // Yield unless the busy flag is this batch session's own running match.
        if (!active || !pgr_gbl::match_active() ||
            pgr_gbl::mode() != static_cast<pgr_gbl::Mode>(mode) ||
            pgr_gbl::session_token() != token) {
            return;
        }
    }

    if (!active) {
        if (pgr_gbl::mode() != pgr_gbl::Mode::OFF) pgr_gbl::tick(tid, metadata);
        return;
    }

    // Smart Battle Gen post-match gate: when the user enabled auto-continue, a reward
    // status of 2 (MaxRewardsReceived) or 3 (PlayerBagFull) backs off instead of
    // continuing cleanly on 1 (RewardsGranted), 4 (NoRewards) or 5 (RewardsEligible).
    auto process_report = [&](int result) -> bool {
        bool backoff = false;
        int decision = 0;
        {
            std::lock_guard<std::mutex> lock(g_mu);
            if (pgr_sbg::get_post_match_continue && pgr_sbg::get_post_match_continue()) {
                const int status = pgr_sbg::current_reward_status ? pgr_sbg::current_reward_status() : 0;
                decision = pgr_sbg::post_match_decision ? pgr_sbg::post_match_decision(status) : 0;
                if (decision != 1) {  // 1 = kPostMatchContinue
                    g_phase = decision == 2 ? "backoff" : "halted";
                    g_message = decision == 2
                        ? "Reward status prevents continuing; backing off."
                        : "Post-match auto-continue halted.";
                    g_active = false;
                    g_session_active.store(false, std::memory_order_release);
                    save_locked();
                    backoff = true;
                }
            }
            if (!backoff) advance_locked(result);
        }
        if (backoff) pgr_gbl::set_mode(pgr_gbl::Mode::OFF, 0);
        return backoff;
    };

    // Process any match completion reported by Auto PvP before setting the next role.
    {
        bool report = false;
        int result = -1;
        {
            std::lock_guard<std::mutex> lock(g_mu);
            if (g_pending_report) {
                report = true;
                result = g_pending_result;
                g_pending_report = false;
            }
        }
        if (report && process_report(result)) return;
    }

    {
        std::lock_guard<std::mutex> lock(g_mu);
        if (!g_active) return;
        if (g_progress.wins + g_progress.losses >= 5) advance_locked(-1);
        current_role_locked(want_win);
        token = g_token;
    }
    pgr_gbl::set_scheduled_win(want_win);
    pgr_gbl::tick(tid, metadata);

    // A match may report completion synchronously during the engine tick above.
    {
        bool report = false;
        int result = -1;
        {
            std::lock_guard<std::mutex> lock(g_mu);
            if (g_pending_report) {
                report = true;
                result = g_pending_result;
                g_pending_report = false;
            }
        }
        if (report) (void)process_report(result);
    }
}

extern "C" void pgr_gbl_tick(uint64_t tid, const PgrSharedMetadataOutput *metadata) noexcept {
    try {
        pgr_gbl_tick_impl(tid, metadata);
    } catch (const std::exception &error) {
        gbl_fault("tick", error.what());
    } catch (...) {
        gbl_fault("tick", "unknown exception");
    }
}
