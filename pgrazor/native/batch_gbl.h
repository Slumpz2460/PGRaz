#pragma once
#include <stdint.h>
#include <string>

struct PgrSharedMetadataOutput;

// Six-day, five-set GBL tanking/farming schedule and persistent progress. The
// schedule is data only: no outcome is spoofed. Each match asks Auto PvP to play
// for a win or to forfeit according to the current set plan.
struct GblSetPlan {
    int wins = 0;
    int losses = 0;
    int win_cap = 0;
    int loss_cap = 0;
    bool valid = false;
};

struct GblScheduleConfig {
    int day6_set5_wins = 0;
    int day6_set5_losses = 5;
};

// day is 1..6, set_index is 1..5. Day 6 Set 4 has win_cap 3 (Pikachu Libre).
GblSetPlan gbl_schedule(int day, int set_index);
GblSetPlan gbl_schedule(int day, int set_index, const GblScheduleConfig &config);

struct GblProgress {
    std::string account_id;
    std::string day_key;
    int day = 1;
    int set_index = 1;
    int match_index = 0;
    int wins = 0;
    int losses = 0;
    int completed_sets = 0;
    uint64_t session_token = 0;
};

// Atomic JSON state persistence under the app-private data directory.
bool gbl_state_save(const std::string &data_dir, const GblProgress &progress);
bool gbl_state_load(const std::string &data_dir, GblProgress &progress);

// Session control used by the JNI bridge. `mode` is pgr_gbl::Mode 1..3.
bool pgr_gbl_start(const std::string &data_dir, const std::string &account_id,
                   const std::string &day_key, int start_day, int start_set,
                   int mode, uint64_t session_token, const std::string &options) noexcept;
void pgr_gbl_stop() noexcept;
bool pgr_gbl_active();
std::string pgr_gbl_status_json() noexcept;

// Called by gbl_autopvp when a match reaches battle-end/results. result is 1 for
// a win, 0 for a loss and -1 when unknown (the scheduled role is then counted).
extern "C" void pgr_gbl_report_match_end(int result) noexcept;

extern "C" bool pgr_gbl_busy();
extern "C" void pgr_gbl_tick(uint64_t tid, const PgrSharedMetadataOutput *metadata) noexcept;
