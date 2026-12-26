#pragma once
#include <stdint.h>
struct PgrSharedMetadataOutput;
// EZ Button Dailies: one daily task at a time, as Java asks for it (transport string slot 12,
// "D1|token|step|options|latitude|longitude"): the Shop's free box, Buddy hearts, a rested Mega
// Evolution, the free Raid Pass and a field research stamp. Each goes through the game's own services;
// progress is reported as "ez-dailies" events. Unity owner thread only.
void pgr_dailies_tick(uint64_t tid,const PgrSharedMetadataOutput *metadata);
void pgr_dailies_stop();
// True while a Team Leader training battle runs, so the charged-attack minigame collector (feature 6,
// otherwise Rocket battles only) helps there too. Any thread.
bool pgr_dailies_training_battle();
// GBL-style auto-battle loop for Team Leader training (no instant-win RPC). Drives the live
// CombatVNextGuiController with fast taps, Smart-battle charged attacks and shields. Returns
// 0 = battle screen not visible, 1 = battle in progress, 2 = results screen visible, -1 = error.
int pgr_team_leader_auto_battle(uint64_t now_ms, const PgrSharedMetadataOutput *metadata);
// Closes the result screen after a completed Team Leader battle. Returns 1 when handled.
int pgr_team_leader_close_result(uint64_t now_ms, const PgrSharedMetadataOutput *metadata);
