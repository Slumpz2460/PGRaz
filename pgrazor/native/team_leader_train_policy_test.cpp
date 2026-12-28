// Host compile/run check for Team Leader Training RPC constants and Result enum policy.
#include "team_leader_train_policy.h"
#include "smart_battle_gen/offsets_pvp_predictor.hpp"

#include <cstdio>
#include <cstring>
#include <initializer_list>

static int failures = 0;

static void check(bool ok, const char *what) {
  if (!ok) {
    ++failures;
    std::printf("FAIL: %s\n", what);
  }
}

int main() {
  using namespace pgr_team_leader;
  // Verified RVAs, slots and proto field offsets.
  static_assert(pgr_sbg::rva::CombatChallengeRpcService::kOpenTeamLeaderVNextCombatSession == 0xABCEFC0ULL,
                "OpenTeamLeaderVNextCombatSession RVA");
  static_assert(pgr_sbg::rva::CombatChallengeRpcService::kCompleteTeamLeaderVNextCombatSession == 0xABCF0D0ULL,
                "CompleteTeamLeaderVNextCombatSession RVA");
  static_assert(pgr_sbg::rva::CombatChallengeService::kCompleteNpcBattle == 0xABD3A8CULL,
                "CompleteNpcBattle RVA");
  static_assert(pgr_sbg::off::StartTeamLeaderBattleProto::kRoster == 0x10, "Roster +0x10");
  static_assert(pgr_sbg::off::StartTeamLeaderBattleProto::kNpcTemplateId == 0x18, "Start NpcTemplateId +0x18");
  static_assert(pgr_sbg::off::StartTeamLeaderBattleOutProto::kResult == 0x10, "Start Result +0x10");
  static_assert(pgr_sbg::off::StartTeamLeaderBattleOutProto::kPvpBattleDetail == 0x18, "PvpBattleDetail +0x18");
  static_assert(pgr_sbg::off::CompleteTeamLeaderBattleProto::kNpcTemplateId == 0x10, "Complete NpcTemplateId +0x10");
  static_assert(pgr_sbg::off::CompleteTeamLeaderBattleOutProto::kResult == 0x10, "Complete Result +0x10");
  static_assert(pgr_sbg::off::CompleteTeamLeaderBattleOutProto::kBattleResults == 0x18, "BattleResults +0x18");

  const char *start_names[] = {"Unset", "Success", "ErrorPlayerBelowMinimumLevel",
      "ErrorPokemonLineupIneligibleForLeague", "ErrorPlayerIneligibleForCombat",
      "ErrorVnextDisabled", "ErrorRvnConnection", "Error"};
  for (int i = 0; i < 8; ++i) {
    check(std::strcmp(start_result_name(i), start_names[i]) == 0, "Start Result name");
  }
  const char *complete_names[] = {"Unset", "Success", "ErrorBattleRecordNotFound",
      "ErrorBattleNotCompleted", "Error"};
  for (int i = 0; i < 5; ++i) {
    check(std::strcmp(complete_result_name(i), complete_names[i]) == 0, "Complete Result name");
  }
  check(classify_start(1) == kOutcomeSuccess, "Start Success");
  for (int i = 2; i <= 5; ++i) check(classify_start(i) == kOutcomeHardStop, "Start hard stop 2..5");
  for (int code : {0, 6, 7, 42}) check(classify_start(code) == kOutcomeTransient, "Start transient");
  check(classify_complete(1) == kOutcomeSuccess, "Complete Success");
  for (int code : {0, 2, 3, 4, 42}) check(classify_complete(code) == kOutcomeTransient, "Complete transient");

  check(backoff_ms(0) == 0 && backoff_ms(1) == 1000 && backoff_ms(2) == 2000 && backoff_ms(3) == 4000,
        "backoff growth");
  check(backoff_ms(5) == 16000 && backoff_ms(20) == 30000, "backoff cap");
  check(kPresetPlatinum == 2000 && kPresetBronze == 10 && kPresetSilver == 100 && kPresetGold == 1000,
        "medal presets");
  check(std::strcmp(medal_tier(10), "Bronze") == 0 && std::strcmp(medal_tier(100), "Silver") == 0 &&
        std::strcmp(medal_tier(1000), "Gold") == 0 && std::strcmp(medal_tier(2000), "Platinum") == 0 &&
        std::strcmp(medal_tier(999999), "Platinum") == 0 && std::strcmp(medal_tier(0), "Bronze") == 0,
        "medal tier names match Java for clamped targets");
  check(progress_percent(0, 2000) == 0 && progress_percent(1000, 2000) == 50 &&
        progress_percent(2000, 2000) == 100 && progress_percent(5000, 2000) == 100 &&
        progress_percent(-5, 100) == 0 && progress_percent(1, 3) == 33 && progress_percent(2, 3) == 67,
        "progress percent clamps and rounds like Java");
  check(clamp_cooldown_ms(-1) == 0 && clamp_cooldown_ms(999999) == 600000 &&
        clamp_jitter_ms(-1) == 0 && clamp_jitter_ms(99999) == 60000,
        "cooldown/jitter clamps");
  check(cooldown_with_jitter_ms(500, 0, 10) == 500 && cooldown_with_jitter_ms(500, 50, 10) == 510 &&
        cooldown_with_jitter_ms(500, 50, -10) == 541,
        "cooldown jitter parity with Java");
  check(normalize_leader(10) == 10 && normalize_leader(11) == 11 && normalize_leader(77) == 9, "leader normalize");
  check(std::strcmp(default_template_id(9), "9") == 0 && std::strcmp(default_template_id(10), "10") == 0 &&
        std::strcmp(default_template_id(11), "11") == 0, "leader template ids");
  check(clamp_target(0) == 1 && clamp_target(500000) == 100000 && clamp_pause_threshold(0) == 1,
        "clamps");
  check(std::strcmp(kGameBuildLabel, "0.441.2/2026121002") == 0, "build label for guard logs");
  check(std::strcmp(local_error_reason(kLocalNoServiceInstance), "no_service_instance") == 0 &&
        std::strcmp(local_error_reason(kLocalEmptyOpponentId), "empty_opponent_id") == 0 &&
        std::strcmp(local_error_reason(kLocalEmptyRoster), "empty_roster") == 0 &&
        std::strcmp(local_error_reason(kLocalNullMethodInfo), "null_method_info") == 0 &&
        std::strcmp(local_error_reason(kLocalPromiseNull), "promise_null") == 0 &&
        is_guard_reason("ui_entry_timeout") && is_guard_reason(" null_method_info ") &&
        !is_guard_reason("some_other_error") && !is_guard_reason(nullptr),
        "explicit guard reasons");
  check(is_raw_template_id("9") && is_raw_template_id("10") && is_raw_template_id("11") &&
        !is_raw_template_id("CharacterBlanche") && !is_raw_template_id(nullptr),
        "raw leader enum is not an opponentId");
  check(is_capture_pending(kLocalNullMethodInfo) && !is_capture_pending(kLocalPromiseNull),
        "null_method_info is capture-pending, not a permanent build dead-end");
  check(std::strcmp(local_error_recovery(kLocalNullMethodInfo),
                    "open_team_leader_battle_once_or_retry") == 0,
        "capture-pending recovery hint");
  check(local_error_recovery(kLocalNoServiceInstance)[0] != '\0' &&
        local_error_recovery(kLocalEmptyOpponentId)[0] != '\0' &&
        local_error_recovery(kLocalEmptyRoster)[0] != '\0' &&
        local_error_recovery(kLocalPromiseNull)[0] != '\0' &&
        local_error_recovery(8)[0] != '\0' &&
        local_error_recovery(999)[0] != '\0',
        "every local error has an explicit recovery diagnostic");
  check(std::strcmp(ui_recovery_hint("ui_hub_spawner_missing"),
                    "missing_symbol:ICombatHubSpawner") == 0 &&
        std::strcmp(ui_recovery_hint("ui_hub_spawn_exception:SpawnCombatHub"),
                    "missing_interface:ICombatHubSpawner") == 0 &&
        std::strcmp(ui_recovery_hint("ui_hub_unavailable"),
                    "missing_activity:CombatHubGuiController") == 0 &&
        std::strcmp(ui_recovery_hint("ui_entry_timeout"),
                    "missing_screen:CombatVNextGuiController") == 0 &&
        ui_recovery_hint(nullptr)[0] != '\0',
        "UI fallback names the missing symbol/interface/activity/screen");

  if (failures) {
    std::printf("team_leader_train_policy_test: %d failure(s)\n", failures);
    return 1;
  }
  std::printf("PASS team_leader_train_policy\n");
  return 0;
}
