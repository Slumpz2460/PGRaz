#pragma once
#include <cstddef>
#include <cstdint>

struct PgrSharedMetadataOutput;

// Team Leader VNext Training bridge. Java queues one round through JNI; the game owner
// thread (encounter_host tick) resolves CombatChallengeRpcService from the scene container,
// invokes OpenTeamLeaderVNextCombatSession and CompleteTeamLeaderVNextCombatSession (with
// CombatChallengeService.CompleteNpcBattle kept as fallback), and publishes the Result codes.
// The owner-thread tick never allocates heap memory.
void pgr_team_leader_tick(uint64_t owner_tid, const PgrSharedMetadataOutput *metadata) noexcept;

bool pgr_team_leader_start_round(const char *npc_template_id, int32_t completed, int32_t target,
                                 int32_t cooldown_ms, int32_t backoff_ms) noexcept;
void pgr_team_leader_stop_round() noexcept;
bool pgr_team_leader_status_json(char *out, size_t cap) noexcept;
