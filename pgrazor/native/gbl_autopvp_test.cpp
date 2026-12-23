// Focused tests for Auto PvP action decisions, stale token rejection and match end.
#include "gbl_autopvp.h"
#include "combat_host.h"
#include "smart_battle.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <time.h>

namespace {
PgrGblTelemetry telemetry{};
bool telemetry_valid = false;
bool fake_host_stopping = false;
int report_count = 0;
int last_report = -1;
pgr_gbl::Action last_action = pgr_gbl::Action::NONE;
uint64_t last_action_token = 0;
int callback_count = 0;

void on_action(pgr_gbl::Action action, uint64_t token, void *) {
    last_action = action;
    last_action_token = token;
    ++callback_count;
}

void sleep_ms(int ms) {
    timespec ts{};
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = static_cast<long>(ms % 1000) * 1000000L;
    nanosleep(&ts, nullptr);
}
}  // namespace

void pgr_smart_battle_prepare(uint64_t, const PgrSharedMetadataOutput *) {}
int pgr_smart_battle_pick_charge(void *const *, const bool *, int, int) { return -2; }
int pgr_smart_battle_pick_charge_gbl(void *const *, const bool *, int) { return -2; }
int pgr_smart_battle_shield_gbl(void *const *, int, int) { return -1; }
int pgr_smart_battle_telemetry(PgrGblTelemetry *out) {
    if (!out || out->version != 1 || out->size != sizeof(PgrGblTelemetry)) return -1;
    *out = PgrGblTelemetry{};
    out->version = 1;
    out->size = sizeof(PgrGblTelemetry);
    if (telemetry_valid) *out = telemetry;
    return 0;
}
int fake_sample(PgrCombatHostSample *out) {
    if (!out) return PGR_CBH_ERR_INVALID_ARG;
    out->version = 1;
    out->size = sizeof(PgrCombatHostSample);
    out->stopping = fake_host_stopping ? 1u : 0u;
    return 0;
}
int fake_next_event(PgrCombatHostEvent *, char *, uint32_t) { return 0; }
const PgrCombatHostApi kFakeHost = {
    1, sizeof(PgrCombatHostApi), nullptr, nullptr, nullptr, nullptr, nullptr,
    &fake_sample, &fake_next_event, nullptr
};
extern "C" const void *pgrazor_combat_host_api(uint32_t version) {
    return version == 1 ? &kFakeHost : nullptr;
}
extern "C" __attribute__((weak)) void pgr_gbl_report_match_end(int result) {
    ++report_count;
    last_report = result;
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Waddress"
#include "pvp_rank.cpp"
#include "gbl_autopvp.cpp"
#pragma GCC diagnostic pop

int main() {
    pgr_gbl::set_action_callback(&on_action, nullptr);
    pgr_gbl::reset_for_test();
    pgr_gbl::set_action_callback(&on_action, nullptr);

    // (b) Stale session tokens are dropped; current token is delivered.
    pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 100);
    callback_count = 0;
    assert(!pgr_gbl::deliver_action(pgr_gbl::Action::TAP_FAST, 99));
    assert(callback_count == 0);
    assert(pgr_gbl::deliver_action(pgr_gbl::Action::TAP_FAST, 100));
    assert(callback_count == 1);
    assert(last_action == pgr_gbl::Action::TAP_FAST && last_action_token == 100);

    // AUTO_WIN: fast tap when no charged move is ready.
    pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 101);
    callback_count = 0;
    telemetry_valid = true;
    telemetry.valid = 1;
    telemetry.combat_active = 1;
    telemetry.hp = 120;
    telemetry.max_hp = 120;
    telemetry.energy = 10;
    telemetry.shields = 1;
    telemetry.incoming_charged_id = 0;
    telemetry.charge_choice = -1;
    telemetry.shield_choice = -1;
    pgr_gbl::tick(1, nullptr);
    assert(callback_count == 1);
    assert(last_action == pgr_gbl::Action::TAP_FAST && last_action_token == 101);

    // Shield decision uses the kPvp tactic result reported by VNext telemetry.
    sleep_ms(110);
    telemetry.incoming_charged_id = 55;
    telemetry.shield_choice = 1;
    pgr_gbl::tick(1, nullptr);
    assert(callback_count == 2);
    assert(last_action == pgr_gbl::Action::SHIELD_YES && last_action_token == 101);

    // Charged attack triggers as soon as energy meets the known move cost, even when the
    // kPvp policy holds (-1) or the move table is unknown (-2).
    pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 104);
    callback_count = 0;
    telemetry.incoming_charged_id = 0;
    telemetry.shield_choice = -1;
    telemetry.energy = 40;
    telemetry.charge_choice = -1;
    telemetry.active_charge_energy[0] = 35;
    telemetry.active_charge_energy[1] = 60;
    pgr_gbl::tick(1, nullptr);
    assert(callback_count == 1);
    assert(last_action == pgr_gbl::Action::CHARGE_1 && last_action_token == 104);

    // Unknown move costs: 33+ energy still triggers a charged button scan.
    pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 105);
    callback_count = 0;
    telemetry.energy = 35;
    telemetry.charge_choice = -2;
    telemetry.active_charge_energy[0] = 0;
    telemetry.active_charge_energy[1] = 0;
    pgr_gbl::tick(1, nullptr);
    assert(callback_count == 1);
    assert(last_action == pgr_gbl::Action::CHARGE_1 && last_action_token == 105);

    // SCHEDULED win sets use the same charged attack wiring; loss sets do not.
    pgr_gbl::set_scheduled_win(true);
    pgr_gbl::set_mode(pgr_gbl::Mode::SCHEDULED, 106);
    callback_count = 0;
    pgr_gbl::tick(1, nullptr);
    assert(callback_count == 1);
    assert(last_action == pgr_gbl::Action::CHARGE_1 && last_action_token == 106);

    // Protect Shields toggle OFF: the incoming prompt never triggers a shield tap.
    pgr_gbl::set_shield_policy(false);
    pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 107);
    callback_count = 0;
    telemetry.energy = 0;
    telemetry.charge_choice = -1;
    telemetry.active_charge_energy[0] = 35;
    telemetry.active_charge_energy[1] = 60;
    telemetry.incoming_charged_id = 77;
    telemetry.shield_choice = 1;
    telemetry.shields = 1;
    pgr_gbl::tick(1, nullptr);
    assert(last_action != pgr_gbl::Action::SHIELD_YES && last_action != pgr_gbl::Action::SHIELD_NO);
    pgr_gbl::set_shield_policy(true);
    // shields=0: no shield tap even with the toggle ON.
    telemetry.shields = 0;
    telemetry.incoming_charged_id = 78;
    pgr_gbl::tick(1, nullptr);
    assert(last_action != pgr_gbl::Action::SHIELD_YES && last_action != pgr_gbl::Action::SHIELD_NO);
    telemetry.shields = 1;
    telemetry.incoming_charged_id = 0;

    // Changing the token cancels the old session immediately.
    pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 102);
    assert(!pgr_gbl::token_current(101));
    assert(!pgr_gbl::deliver_action(pgr_gbl::Action::TAP_FAST, 101));
    assert(pgr_gbl::deliver_action(pgr_gbl::Action::TAP_FAST, 102));

    // AUTO_LOSS: confirmed combat leads to QUIT_MATCH, then battle end claims reward.
    pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_LOSS, 103);
    callback_count = 0;
    telemetry.incoming_charged_id = 0;
    telemetry.shield_choice = -1;
    pgr_gbl::tick(1, nullptr);  // starts the match; first quit waits 450 ms
    sleep_ms(500);
    pgr_gbl::tick(1, nullptr);
    assert(callback_count == 1);
    assert(last_action == pgr_gbl::Action::QUIT_MATCH && last_action_token == 103);

    // A stopping/failed combat host or ended event is battle end: CLAIM_REWARD + report.
    sleep_ms(110);
    fake_host_stopping = true;
    pgr_gbl::tick(1, nullptr);
    assert(callback_count == 2);
    assert(last_action == pgr_gbl::Action::CLAIM_REWARD && last_action_token == 103);
    assert(report_count >= 1 && last_report == 0);

    // OFF cancels and drops everything.
    pgr_gbl::set_mode(pgr_gbl::Mode::OFF, 103);
    assert(pgr_gbl::mode() == pgr_gbl::Mode::OFF);
    assert(!pgr_gbl::deliver_action(pgr_gbl::Action::CLAIM_REWARD, 103));
    assert(pgr_gbl::last_telemetry().valid);

    std::puts("PASS gbl_autopvp stale token, actions, shield, tank and watchdog gates");
    return 0;
}
