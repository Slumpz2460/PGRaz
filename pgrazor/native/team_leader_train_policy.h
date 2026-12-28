#pragma once
// Pure Team Leader Training rules shared with the host C++ checks. Mirrors
// pgrazor/src/dev/pgrazor/TeamLeaderTrainPolicy.java (Java 8) for the exact Result enums,
// leader template ids, preset sizing and backoff schedule.
#include <cstdint>
#include <cstring>

namespace pgr_team_leader {

constexpr int kLeaderBlanche = 9;
constexpr int kLeaderCandela = 10;
constexpr int kLeaderSpark = 11;

constexpr int kPresetBronze = 10;
constexpr int kPresetSilver = 100;
constexpr int kPresetGold = 1000;
constexpr int kPresetPlatinum = 2000;

constexpr int kMinTarget = 1;
constexpr int kMaxTarget = 100000;
constexpr int kMinCooldownMs = 0;
constexpr int kMaxCooldownMs = 600000;
constexpr int kMinJitterMs = 0;
constexpr int kMaxJitterMs = 60000;
constexpr int kMinPauseThreshold = 1;
constexpr int kMaxPauseThreshold = 100;
constexpr int kDefaultPauseThreshold = 3;
constexpr long long kBaseBackoffMs = 1000;
constexpr long long kMaxBackoffMs = 30000;

// Local bridge guard codes for missing capture state (separate from RPC Result enums).
constexpr int kLocalNoServiceInstance = 10;
constexpr int kLocalNullMethodInfo = 11;
constexpr int kLocalEmptyOpponentId = 12;
constexpr int kLocalEmptyRoster = 13;
constexpr int kLocalPromiseNull = 14;

// Game profile the Team Leader RPC layout was verified against (for guard/unsupported logs).
constexpr const char *kGameBuildLabel = "0.441.2/2026121002";

constexpr const char *local_error_reason(int code) noexcept {
  switch (code) {
    case kLocalNoServiceInstance: return "no_service_instance";
    case kLocalNullMethodInfo: return "null_method_info";
    case kLocalEmptyOpponentId: return "empty_opponent_id";
    case kLocalEmptyRoster: return "empty_roster";
    case kLocalPromiseNull: return "promise_null";
    // Missing RPC MethodInfo is a capture-pending guard: preserve captured roots and
    // allow retry after the live VNext/legacy service is observed once.
    default: return "";
  }
}

inline bool is_capture_pending(int code) noexcept { return code == kLocalNullMethodInfo; }

constexpr const char *kReasonUiEntryTimeout = "ui_entry_timeout";

inline bool is_guard_reason(const char *reason) noexcept {
  if (!reason) return false;
  const char *r = reason;
  while (*r == ' ' || *r == '\t' || *r == '\n' || *r == '\r') ++r;
  char clean[48]{};
  size_t n = 0;
  while (r[n] && n + 1 < sizeof(clean)) {
    clean[n] = r[n];
    ++n;
  }
  while (n > 0 && (clean[n - 1] == ' ' || clean[n - 1] == '\t' || clean[n - 1] == '\n' || clean[n - 1] == '\r'))
    --n;
  clean[n] = '\0';
  return std::strcmp(clean, "no_service_instance") == 0 ||
         std::strcmp(clean, "empty_opponent_id") == 0 ||
         std::strcmp(clean, "empty_roster") == 0 ||
         std::strcmp(clean, "null_method_info") == 0 ||
         std::strcmp(clean, "promise_null") == 0 ||
         std::strcmp(clean, kReasonUiEntryTimeout) == 0;
}

inline const char *local_error_recovery(int code) noexcept {
  switch (code) {
    case 1: return "check_runtime_bootstrap_and_foreground";
    case 2: return "open_team_leader_battle_once_or_retry";
    case 3: return "missing_interface:ICombatChallengeRpcService_open_battle_once_then_retry";
    case 4: return "missing_symbol:TeamLeaderBattleProto_open_battle_once";
    case 5: return "missing_method:TeamLeaderVNextRpc_open_battle_once_or_retry";
    case 6: return "retry_start_round";
    case 7: return "retry_start_round";
    case 8: return "missing_screen_or_state:reopen_battle_hub_and_retry";
    case 9: return "stopped";
    case kLocalNoServiceInstance:
      return "missing_interface:ICombatChallengeRpcService_open_battle_once_then_retry";
    case kLocalNullMethodInfo: return "open_team_leader_battle_once_or_retry";
    case kLocalEmptyOpponentId:
      return "missing_symbol:opponentId_open_battle_once_then_retry";
    case kLocalEmptyRoster:
      return "missing_symbol:StartTeamLeaderBattleProto.Roster_open_battle_once_then_retry";
    case kLocalPromiseNull: return "retry_start_round";
    default: return "check_log_and_retry";
  }
}

// Explicit recovery diagnostics for the safe UI navigation fallback (dailies.cpp).
// Names the missing symbol, interface, activity or screen instead of leaving recovery= blank.
inline const char *ui_recovery_hint(const char *detail) noexcept {
  if (!detail || !detail[0]) return "missing_screen:CombatVNextGuiController";
  if (std::strstr(detail, "ui_hub_spawner_missing")) return "missing_symbol:ICombatHubSpawner";
  if (std::strstr(detail, "ui_hub_spawner_exception") ||
      std::strstr(detail, "ui_hub_spawn_exception"))
    return "missing_interface:ICombatHubSpawner";
  if (std::strstr(detail, "ui_hub_unavailable")) return "missing_activity:CombatHubGuiController";
  if (std::strstr(detail, "ui_leader_unavailable")) return "missing_symbol:NpcTrainerWidget";
  if (std::strstr(detail, "ui_party_rejected"))
    return "missing_screen:CombatPokemonPartyWidget";
  if (std::strstr(detail, "ui_no_open_league")) return "missing_screen:CombatLeagueWidget";
  if (std::strstr(detail, "ui_entry_timeout"))
    return "missing_screen:CombatVNextGuiController";
  if (std::strstr(detail, "ui_entry_exception")) return "missing_screen:open_battle_once_or_retry";
  if (std::strstr(detail, "ui_hub_spawner") || std::strstr(detail, "ui_hub_spawn"))
    return "missing_interface:ICombatHubSpawner";
  return "missing_screen:retry_or_open_battle_hub";
}

enum Outcome { kOutcomeSuccess = 0, kOutcomeTransient = 1, kOutcomeHardStop = 2 };

// StartTeamLeaderBattleOutProto.Types.Result
constexpr const char *start_result_name(int code) noexcept {
  switch (code) {
    case 0: return "Unset";
    case 1: return "Success";
    case 2: return "ErrorPlayerBelowMinimumLevel";
    case 3: return "ErrorPokemonLineupIneligibleForLeague";
    case 4: return "ErrorPlayerIneligibleForCombat";
    case 5: return "ErrorVnextDisabled";
    case 6: return "ErrorRvnConnection";
    case 7: return "Error";
    default: return "Unknown";
  }
}

// CompleteTeamLeaderBattleOutProto.Types.Result
constexpr const char *complete_result_name(int code) noexcept {
  switch (code) {
    case 0: return "Unset";
    case 1: return "Success";
    case 2: return "ErrorBattleRecordNotFound";
    case 3: return "ErrorBattleNotCompleted";
    case 4: return "Error";
    default: return "Unknown";
  }
}

inline int classify_start(int code) noexcept {
  if (code == 1) return kOutcomeSuccess;
  if (code >= 2 && code <= 5) return kOutcomeHardStop;
  // 6 ErrorRvnConnection, 7 Error, and unset/unknown replies retry with backoff.
  return kOutcomeTransient;
}

inline int classify_complete(int code) noexcept {
  if (code == 1) return kOutcomeSuccess;
  // 2 ErrorBattleRecordNotFound, 3 ErrorBattleNotCompleted, 4 Error and unset retry.
  return kOutcomeTransient;
}

inline long long backoff_ms(int consecutive_failures) noexcept {
  if (consecutive_failures <= 0) return 0;
  long long delay = kBaseBackoffMs;
  for (int i = 1; i < consecutive_failures && delay < kMaxBackoffMs; ++i) delay *= 2;
  return delay > kMaxBackoffMs ? kMaxBackoffMs : delay;
}

inline int clamp_target(int value) noexcept {
  if (value < kMinTarget) return kMinTarget;
  if (value > kMaxTarget) return kMaxTarget;
  return value;
}

inline int clamp_pause_threshold(int value) noexcept {
  if (value < kMinPauseThreshold) return kMinPauseThreshold;
  if (value > kMaxPauseThreshold) return kMaxPauseThreshold;
  return value;
}

inline int clamp_cooldown_ms(int value) noexcept {
  if (value < kMinCooldownMs) return kMinCooldownMs;
  if (value > kMaxCooldownMs) return kMaxCooldownMs;
  return value;
}

inline int clamp_jitter_ms(int value) noexcept {
  if (value < kMinJitterMs) return kMinJitterMs;
  if (value > kMaxJitterMs) return kMaxJitterMs;
  return value;
}

// Ace Trainer medal tier for a chosen medal win count (mirrors Java medalTier).
// Presets stay Bronze=10, Silver=100, Gold=1000, Platinum=2000 wins.
inline const char *medal_tier(int target) noexcept {
  const int value = clamp_target(target);
  if (value >= kPresetPlatinum) return "Platinum";
  if (value >= kPresetGold) return "Gold";
  if (value >= kPresetSilver) return "Silver";
  return "Bronze";
}

// Progress toward the chosen medal win count, clamped to 0..100 (Java Math.round).
inline int progress_percent(int completed, int target) noexcept {
  const int goal = clamp_target(target);
  int done = completed < 0 ? 0 : (completed > goal ? goal : completed);
  return static_cast<int>((done * 100.0 / goal) + 0.5);
}

// Cooldown plus bounded jitter sample (caller supplies sample in [0, jitter]); mirrors Java.
inline long long cooldown_with_jitter_ms(int cooldown_ms, int jitter_ms, int jitter_sample) noexcept {
  const long long cooldown = clamp_cooldown_ms(cooldown_ms);
  const int jitter = clamp_jitter_ms(jitter_ms);
  if (jitter <= 0) return cooldown;
  const long long span = static_cast<long long>(jitter) + 1;
  long long sample = static_cast<long long>(jitter_sample) % span;
  if (sample < 0) sample += span;
  return cooldown + sample;
}

inline bool is_raw_template_id(const char *value) noexcept {
  return value && (std::strcmp(value, "9") == 0 || std::strcmp(value, "10") == 0 ||
                   std::strcmp(value, "11") == 0);
}

inline int normalize_leader(int leader_id) noexcept {
  if (leader_id == kLeaderCandela || leader_id == kLeaderSpark) return leader_id;
  return kLeaderBlanche;
}

inline const char *default_template_id(int leader_id) noexcept {
  switch (normalize_leader(leader_id)) {
    case kLeaderCandela: return "10";
    case kLeaderSpark: return "11";
    default: return "9";
  }
}

inline const char *leader_name(int leader_id) noexcept {
  switch (normalize_leader(leader_id)) {
    case kLeaderCandela: return "Candela";
    case kLeaderSpark: return "Spark";
    default: return "Blanche";
  }
}

}  // namespace pgr_team_leader
