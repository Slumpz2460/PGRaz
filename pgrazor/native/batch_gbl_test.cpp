// Focused tests for Batch GBL schedule, persistence and busy-yield behavior.
#include "batch_gbl.h"
#include "gbl_autopvp.h"
#include "team_leader_train_policy.h"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace {
bool purify_busy = false;
bool autopvp_busy = false;
int tick_calls = 0;
std::string stub_mode = "OFF";
uint64_t stub_token = 0;
bool stub_match_active = false;
bool stub_scheduled_win = true;
bool stub_shield = true;
std::string stub_league = "auto";
int stub_team_slot = 0;
std::string stub_team_name;
bool stub_auto_team = true;
}  // namespace

bool pgr_evolve_transfer_busy() { return false; }
bool pgr_evolution_busy() { return false; }
bool pgr_purify_busy() { return purify_busy; }

namespace pgr_gbl {
void set_action_callback(ActionCallback, void *) {}
void set_mode(Mode mode, uint64_t token) noexcept {
    static const char *names[] = {"OFF", "AUTO_WIN", "AUTO_LOSS", "SCHEDULED"};
    stub_mode = names[int(mode)];
    stub_token = token;
}
Mode mode() {
    if (stub_mode == "AUTO_WIN") return Mode::AUTO_WIN;
    if (stub_mode == "AUTO_LOSS") return Mode::AUTO_LOSS;
    if (stub_mode == "SCHEDULED") return Mode::SCHEDULED;
    return Mode::OFF;
}
uint64_t session_token() { return stub_token; }
bool match_active() { return stub_match_active; }
void set_scheduled_win(bool win) { stub_scheduled_win = win; }
void set_shield_policy(bool enabled) { stub_shield = enabled; }
void set_league_config(const char *league, int slot, const char *name, bool auto_team) noexcept {
    stub_league = league ? league : "";
    stub_team_slot = slot;
    stub_team_name = name ? name : "";
    stub_auto_team = auto_team;
}
void tick(uint64_t, const PgrSharedMetadataOutput *) noexcept { ++tick_calls; }
}  // namespace pgr_gbl

extern "C" bool pgr_autopvp_busy() { return autopvp_busy; }

#include "batch_gbl.cpp"

namespace {
const int kExpected[6][5][2] = {
    {{0,5}, {0,5}, {0,5}, {0,5}, {0,5}},
    {{1,4}, {1,4}, {1,4}, {1,4}, {0,5}},
    {{5,0}, {3,2}, {3,2}, {4,1}, {3,2}},
    {{4,1}, {4,1}, {0,5}, {5,0}, {5,0}},
    {{5,0}, {5,0}, {5,0}, {5,0}, {5,0}},
    {{5,0}, {5,0}, {0,5}, {3,2}, {0,5}},
};

bool file_exists(const std::string &path) {
    struct stat st{};
    return ::stat(path.c_str(), &st) == 0;
}
}  // namespace

int main() {
    // (a) Full 6x5 schedule, including Day 6 Set 4's Pikachu Libre win_cap == 3.
    for (int day = 1; day <= 6; ++day) {
        for (int set = 1; set <= 5; ++set) {
            const GblSetPlan plan = gbl_schedule(day, set);
            assert(plan.valid);
            assert(plan.wins == kExpected[day - 1][set - 1][0]);
            assert(plan.losses == kExpected[day - 1][set - 1][1]);
            assert(plan.win_cap == plan.wins);
            assert(plan.loss_cap == plan.losses);
        }
    }
    const GblSetPlan libre = gbl_schedule(6, 4);
    assert(libre.valid && libre.wins == 3 && libre.losses == 2 && libre.win_cap == 3);
    assert(!gbl_schedule(0, 1).valid && !gbl_schedule(7, 1).valid);
    assert(!gbl_schedule(1, 0).valid && !gbl_schedule(1, 6).valid);

    GblScheduleConfig custom;
    custom.day6_set5_wins = 2;
    custom.day6_set5_losses = 3;
    const GblSetPlan custom_plan = gbl_schedule(6, 5, custom);
    assert(custom_plan.valid && custom_plan.wins == 2 && custom_plan.losses == 3);
    const GblSetPlan default_plan = gbl_schedule(6, 5);
    assert(default_plan.wins == 0 && default_plan.losses == 5);
    GblScheduleConfig schedule_defaults;
    assert(schedule_defaults.day6_set5_wins == 0 && schedule_defaults.day6_set5_losses == 5);
    assert(gbl_schedule(6, 4, custom).wins == 3 && gbl_schedule(1, 1, custom).wins == 0);
    // Medal-count targets stay 10/100/1000/2000 so batch progress cannot silently rescale.
    assert(pgr_team_leader::kPresetBronze == 10 && pgr_team_leader::kPresetSilver == 100 &&
           pgr_team_leader::kPresetGold == 1000 && pgr_team_leader::kPresetPlatinum == 2000);

    // Persistence: atomic write-temp-and-rename with all required fields.
    char dir_template[] = "/tmp/pgrazor-gbl-test-XXXXXX";
    char *dir = ::mkdtemp(dir_template);
    assert(dir != nullptr);
    GblProgress saved;
    saved.account_id = "acct-123";
    saved.day_key = "20261222";
    saved.day = 6;
    saved.set_index = 4;
    saved.match_index = 2;
    saved.wins = 1;
    saved.losses = 1;
    saved.completed_sets = 9;
    saved.session_token = 1234567;
    assert(gbl_state_save(dir, saved));
    const std::string path = std::string(dir) + "/pgrazor-gbl-state.json";
    const std::string temp = path + ".tmp";
    assert(file_exists(path));
    assert(!file_exists(temp));
    GblProgress loaded;
    assert(gbl_state_load(dir, loaded));
    assert(loaded.account_id == saved.account_id);
    assert(loaded.day_key == saved.day_key);
    assert(loaded.day == saved.day && loaded.set_index == saved.set_index);
    assert(loaded.match_index == saved.match_index);
    assert(loaded.wins == saved.wins && loaded.losses == saved.losses);
    assert(loaded.completed_sets == saved.completed_sets);
    assert(loaded.session_token == saved.session_token);

    // Start a session and verify option parsing plus the busy-yield to pgr_purify_busy().
    assert(pgr_gbl_start(dir, "acct-123", "20261223", 3, 1, 3, 777,
                         "{\"shield\":0,\"league\":\"great\",\"team_slot\":2,"
                         "\"team_name\":\"Pikachu\",\"auto_team\":0}"));
    assert(!stub_shield);
    assert(stub_league == "great");
    assert(stub_team_slot == 2);
    assert(stub_team_name == "Pikachu");
    assert(!stub_auto_team);
    assert(pgr_gbl_busy());
    assert(pgr_gbl::mode() == pgr_gbl::Mode::SCHEDULED);
    assert(pgr_gbl::session_token() == 777);
    tick_calls = 0;
    purify_busy = true;
    pgr_gbl_tick(100, nullptr);
    assert(tick_calls == 0);  // yielded while Purify is busy
    purify_busy = false;
    autopvp_busy = true;
    pgr_gbl_tick(100, nullptr);
    assert(tick_calls == 0);  // yields to another Auto PvP owner
    autopvp_busy = false;
    pgr_gbl_tick(100, nullptr);
    assert(tick_calls == 1);
    assert(stub_scheduled_win);  // Day 3 Set 1 is 5/0

    // Match completion advances and persists progress.
    pgr_gbl_report_match_end(1);
    pgr_gbl_tick(100, nullptr);
    GblProgress after;
    assert(gbl_state_load(dir, after));
    assert(after.wins == 1 && after.losses == 0 && after.match_index == 1);
    assert(after.session_token == 777);

    pgr_gbl_stop();
    assert(!pgr_gbl_busy());
    assert(pgr_gbl::mode() == pgr_gbl::Mode::OFF);

    ::unlink(path.c_str());
    ::rmdir(dir);
    std::puts("PASS batch_gbl schedule, persistence, busy yield and progress");
    return 0;
}
