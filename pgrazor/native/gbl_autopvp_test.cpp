// Focused tests for Auto PvP action decisions, stale token rejection and match end.
#include "gbl_autopvp.h"
#include "combat_host.h"
#include "gbl_predict.h"
#include "smart_battle.h"

#include <cassert>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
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
std::string captured_log;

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

// Strong log sink for focused assertions on op=ShieldEV / op=Switch telemetry lines.
extern "C" int __android_log_print(int, const char *, const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    captured_log += buf;
    captured_log += '\n';
    if (captured_log.size() > 400000) captured_log.erase(0, 200000);
    return 0;
}

namespace {
// Minimal metadata/runtime fakes for the field-size guard tests. field_get_value writes the
// field's declared size, matching il2cpp; an unguarded 16-byte value type would smash the stack.
struct FakeFieldType {
    bool value = true;
    int size = 4;
};
int field_get_value_calls = 0;
void *fake_field_get_type(void *field) { return field; }
void *fake_class_from_type(void *type) { return type; }
bool fake_class_is_valuetype(void *klass) { return static_cast<FakeFieldType *>(klass)->value; }
int fake_class_value_size(void *klass, int *align) {
    if (align) *align = 1;
    return static_cast<FakeFieldType *>(klass)->size;
}
char *fake_type_get_name(void *) {
    static char name[] = "System.Int32";
    return name;
}
void fake_mem_free(void *) {}
void fake_field_get_value(void *, void *field, void *out) {
    ++field_get_value_calls;
    const int size = static_cast<FakeFieldType *>(field)->size;
    if (size == 1) {
        static const unsigned char one = 1;
        std::memcpy(out, &one, 1);
        return;
    }
    static const unsigned char bytes[16] = {0x78, 0x56, 0x34, 0x12, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    std::memcpy(out, bytes, size_t(size));
}
void *fake_object_get_class(void *object) { return object; }
void *fake_class_get_type(void *klass) { return klass; }
void *fake_object_unbox(void *object) { return object; }
}  // namespace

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

    // Shield decision: EV path decides a lethal incoming move shields even when kPvp
    // telemetry says use (SHIELD_YES) and emits op=ShieldEV telemetry.
    sleep_ms(110);
    telemetry.incoming_charged_id = 55;
    telemetry.shield_choice = 1;
    telemetry.hp = 40;
    telemetry.max_hp = 100;
    telemetry.active_type[0] = 12;
    telemetry.active_type[1] = 0;
    telemetry.active_defense = 150.0;
    telemetry.foe_type[0] = 11;
    telemetry.foe_type[1] = 15;
    telemetry.foe_dex = 131;
    telemetry.foe_charge_type[0] = 15;
    telemetry.foe_charge_power[0] = 90;
    telemetry.foe_charge_energy[0] = 60;
    captured_log.clear();
    pgr_gbl::tick(1, nullptr);
    assert(callback_count == 2);
    assert(last_action == pgr_gbl::Action::SHIELD_YES && last_action_token == 101);
    assert(captured_log.find("op=ShieldEV") != std::string::npos);
    assert(captured_log.find("decision=use") != std::string::npos);
    assert(captured_log.find("move_source=incoming") != std::string::npos);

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

    // After QUIT_MATCH the idle pre-end ticks must not loop Decision/STAY logs.
    sleep_ms(110);
    captured_log.clear();
    callback_count = 0;
    pgr_gbl::tick(1, nullptr);
    assert(captured_log.find("decision=STAY") == std::string::npos);
    assert(callback_count == 0);
    callback_count = 1;
    captured_log.clear();

    // A stopping/failed combat host or ended event is battle end: CLAIM_REWARD + report.
    sleep_ms(110);
    fake_host_stopping = true;
    pgr_gbl::tick(1, nullptr);
    assert(callback_count == 2);
    assert(last_action == pgr_gbl::Action::CLAIM_REWARD && last_action_token == 103);
    assert(report_count >= 1 && last_report == 0);

    // OFF cancels and drops everything, and clears the stale session token/latches.
    fake_host_stopping = false;
    {
        std::lock_guard<std::mutex> lock(pgr_gbl::g_ui_mu);
        pgr_gbl::g_ui_hub_attempts = 2;
        pgr_gbl::g_ui_league_clicks = 3;
        pgr_gbl::g_ui_party_clicks = 3;
        pgr_gbl::g_league_no_panels_streak = 2;
        pgr_gbl::g_party_widget = reinterpret_cast<const void *>(static_cast<uintptr_t>(0x99));
    }
    pgr_gbl::set_mode(pgr_gbl::Mode::OFF, 103);
    assert(pgr_gbl::mode() == pgr_gbl::Mode::OFF);
    assert(pgr_gbl::session_token() == 0);
    assert(!pgr_gbl::deliver_action(pgr_gbl::Action::CLAIM_REWARD, 103));
    assert(!pgr_gbl::token_current(103));
    {
        std::lock_guard<std::mutex> lock(pgr_gbl::g_ui_mu);
        assert(pgr_gbl::g_ui_hub_attempts == 0);
        assert(pgr_gbl::g_ui_league_clicks == 0);
        assert(pgr_gbl::g_ui_party_clicks == 0);
        assert(pgr_gbl::g_league_no_panels_streak == 0);
        assert(pgr_gbl::g_party_widget == nullptr);
        assert(pgr_gbl::g_ui_stage == "idle");
    }
    // Restart after Stop/Map: a new session can drive the UI again with a fresh token.
    pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 104);
    assert(pgr_gbl::mode() == pgr_gbl::Mode::AUTO_WIN);
    assert(pgr_gbl::session_token() == 104);
    pgr_gbl::set_mode(pgr_gbl::Mode::OFF, 104);
    assert(!pgr_gbl::last_telemetry().valid);
    assert(!pgr_gbl::g_last_telemetry.valid);
    assert(!pgr_gbl::g_last_telemetry.combat_active);

    // --- Null/unloaded managed object guards --------------------------------------------
    {
        bool still = true;
        assert(!pgr_gbl::pressed_charge_still(still) && !still);
        assert(pgr_gbl::ui_text(nullptr).empty());
        assert(!pgr_gbl::ui_battle_present());
        assert(!pgr_gbl::ui_manual_leave_prompt());
    }

    // --- Scene transition cooldown gate ------------------------------------------------
    {
        pgr_gbl::clear_ui_stage_locked();
        assert(!pgr_gbl::ui_scene_transition_active(0));
        pgr_gbl::ui_mark_scene_transition(5000);
        assert(pgr_gbl::ui_scene_transition_active(5000));
        assert(pgr_gbl::ui_scene_transition_active(5899));
        assert(!pgr_gbl::ui_scene_transition_active(5900));
        // A later click extends the hold; an ignored zero timestamp never arms it.
        pgr_gbl::ui_mark_scene_transition(5100);
        assert(pgr_gbl::ui_scene_transition_active(5950));
        pgr_gbl::ui_mark_scene_transition(0);
        assert(pgr_gbl::ui_scene_transition_active(5950));
        assert(!pgr_gbl::ui_scene_transition_active(6000));
        pgr_gbl::clear_ui_stage_locked();
    }

    // --- Field-size guards: stale/oversized value types cannot overwrite stack slots ---
    {
        const PgrBootBinding saved_boot = pgr_gbl::g_boot;
        const bool saved_ready = pgr_gbl::g_boot_ready;
        pgr_gbl::g_boot = PgrBootBinding{};
        pgr_gbl::g_boot_ready = true;
        pgr_gbl::g_boot.meta.field_get_type = reinterpret_cast<void *>(&fake_field_get_type);
        pgr_gbl::g_boot.meta.class_from_type = reinterpret_cast<void *>(&fake_class_from_type);
        pgr_gbl::g_boot.meta.class_is_valuetype = reinterpret_cast<void *>(&fake_class_is_valuetype);
        pgr_gbl::g_boot.meta.class_value_size = reinterpret_cast<void *>(&fake_class_value_size);
        pgr_gbl::g_boot.meta.type_get_name = reinterpret_cast<void *>(&fake_type_get_name);
        pgr_gbl::g_boot.meta.mem_free = reinterpret_cast<void *>(&fake_mem_free);
        pgr_gbl::g_boot.meta.class_get_type = reinterpret_cast<void *>(&fake_class_get_type);
        pgr_gbl::g_boot.runtime.field_get_value = reinterpret_cast<void *>(&fake_field_get_value);
        pgr_gbl::g_boot.runtime.object_get_class = reinterpret_cast<void *>(&fake_object_get_class);
        pgr_gbl::g_boot.runtime.object_unbox = reinterpret_cast<void *>(&fake_object_unbox);
        unsigned char payload[16] = {0};
        FakeFieldType int32_type{true, 4};
        FakeFieldType bool_type{true, 1};
        FakeFieldType oversized_type{true, 16};
        FakeFieldType reference_type{false, 8};

        field_get_value_calls = 0;
        int64_t number = 0;
        assert(pgr_gbl::ui_field_number(payload, &int32_type, number));
        assert(number == 0x12345678 && field_get_value_calls == 1);
        assert(pgr_gbl::ui_read<int32_t>(payload, &int32_type) == 0x12345678);
        assert(pgr_gbl::ui_read<bool>(payload, &bool_type));

        // Oversized value types are refused before field_get_value can write past the slot.
        field_get_value_calls = 0;
        number = 777;
        assert(!pgr_gbl::ui_field_number(payload, &oversized_type, number));
        assert(number == 777 && field_get_value_calls == 0);
        bool threw = false;
        try {
            (void)pgr_gbl::ui_read<uint32_t>(payload, &oversized_type);
        } catch (const pgr_gbl::UiFailure &) {
            threw = true;
        }
        assert(threw && field_get_value_calls == 0);
        // A 4-byte field is never copied into a 1-byte stack variable.
        threw = false;
        try {
            (void)pgr_gbl::ui_read<bool>(payload, &int32_type);
        } catch (const pgr_gbl::UiFailure &) {
            threw = true;
        }
        assert(threw);
        // Reference fields stay pointer-width and read normally.
        assert(pgr_gbl::ui_read<void *>(payload, &reference_type) != nullptr);

        pgr_gbl::g_boot = saved_boot;
        pgr_gbl::g_boot_ready = saved_ready;
    }

    // --- choose_action telemetry-gap and fallback states --------------------------------
    {
        pgr_gbl::MatchState m{};
        pgr_gbl::Telemetry t{};  // valid=false, charge_choice=-2, shield_choice=-1
        uint64_t cooldown = 0;
        std::string why, shield_why;
        const uint64_t now = 1000000;
        // Live shield prompt with unavailable kPvp choice goes through should_shield_ev:
        // a lethal incoming move shields, and the evaluation outputs EV/source/decision.
        pgr_gbl::Telemetry prompt{};
        prompt.valid = true;
        prompt.combat_active = true;
        prompt.incoming_charged_id = 55;
        prompt.shield_choice = -1;
        prompt.shields = 1;
        prompt.foe_shields = 1;
        prompt.hp = 40;
        prompt.max_hp = 100;
        prompt.active_type[0] = 12;
        prompt.active_defense = 150.0;
        prompt.foe_type[0] = 11;
        prompt.foe_type[1] = 15;
        prompt.foe_dex = 131;
        prompt.foe_charge_type[0] = 15;
        prompt.foe_charge_power[0] = 90;
        prompt.foe_charge_energy[0] = 60;
        bool shield_eval = false;
        pgr_gbl_predict::ShieldEvResult ev_out{};
        const char *move_src = "";
        const char *decision_out = "";
        auto chosen = pgr_gbl::choose_action(prompt, true, true, m, now, false, true,
                                             cooldown, why, shield_why, false,
                                             &shield_eval, &ev_out, &move_src, &decision_out);
        assert(chosen == pgr_gbl::Action::SHIELD_YES && why == "shield_ev_use");
        assert(shield_eval && std::strcmp(move_src, "incoming") == 0);
        assert(std::strcmp(decision_out, "use") == 0 && ev_out.ko_prob > 0.0);
        // Telemetry gap: fast tap still fires while the charged-minigame pause is clear.
        m.last_tap = now - pgr_gbl::kTapCooldownMs;
        chosen = pgr_gbl::choose_action(t, true, true, m, now, false, false,
                                        cooldown, why, shield_why);
        assert(chosen == pgr_gbl::Action::TAP_FAST);
        // Manual minigame window: kFastTapPauseMs blocks fast taps during telemetry gaps.
        m.last_tap = now - pgr_gbl::kTapCooldownMs;
        m.charge_ms = now - 1000;
        chosen = pgr_gbl::choose_action(t, true, true, m, now, false, false,
                                        cooldown, why, shield_why);
        assert(chosen == pgr_gbl::Action::NONE);
        // After the pause expires the fast tap resumes.
        m.charge_ms = now - pgr_gbl::kFastTapPauseMs;
        m.last_tap = now - pgr_gbl::kTapCooldownMs;
        chosen = pgr_gbl::choose_action(t, true, true, m, now, false, false,
                                        cooldown, why, shield_why);
        assert(chosen == pgr_gbl::Action::TAP_FAST);
        // Tanking (want_win=false) must still choose QUIT_MATCH and never charge from the
        // new overfarm/headroom telemetry.
        {
            pgr_gbl::Telemetry tank = t;
            tank.valid = true;
            tank.combat_active = true;
            tank.energy = 100;
            tank.active_charge_energy[0] = 35;
            tank.active_charge_energy[1] = 55;
            pgr_gbl::MatchState fresh{};
            fresh.started = now - 1000;
            chosen = pgr_gbl::choose_action(tank, false, true, fresh, now, false, false,
                                            cooldown, why, shield_why);
            assert(chosen == pgr_gbl::Action::QUIT_MATCH);
        }
        // kPvp keep-shield choice (0) answers the prompt with SHIELD_NO.
        pgr_gbl::Telemetry keep = t;
        keep.valid = true;
        keep.combat_active = true;
        keep.incoming_charged_id = 42;
        keep.shield_choice = 0;
        keep.shields = 2;
        chosen = pgr_gbl::choose_action(keep, true, true, m, now, false, true,
                                        cooldown, why, shield_why);
        assert(chosen == pgr_gbl::Action::SHIELD_NO);
        // charge_choice 1 selects the second charged slot even with unknown costs/energy.
        pgr_gbl::Telemetry slot = keep;
        slot.incoming_charged_id = 0;
        slot.shield_choice = -1;
        slot.energy = 0;
        slot.charge_choice = 1;
        chosen = pgr_gbl::choose_action(slot, true, true, m, now, false, false,
                                        cooldown, why, shield_why);
        assert(chosen == pgr_gbl::Action::CHARGE_2);
    }

    // --- League retry budget and party-rank state survive scene transitions -------------
    {
        pgr_gbl::clear_ui_stage_locked();
        {
            std::lock_guard<std::mutex> lock(pgr_gbl::g_ui_mu);
            pgr_gbl::g_ui_league_clicks = 3;
            pgr_gbl::g_ui_league_clicked = 1000;
        }
        pgr_gbl::prune_league_click_state_locked(2000);
        assert(pgr_gbl::g_ui_league_clicks == 3);
        // After the 8 s retry window the AUTO/rotate budget resets instead of wedging.
        pgr_gbl::prune_league_click_state_locked(9001);
        assert(pgr_gbl::g_ui_league_clicks == 0 && pgr_gbl::g_ui_league_clicked == 0);
        // A stale cap without a timestamp or with a backwards clock also resets.
        pgr_gbl::g_ui_league_clicks = 3;
        pgr_gbl::g_ui_league_clicked = 0;
        pgr_gbl::prune_league_click_state_locked(5000);
        assert(pgr_gbl::g_ui_league_clicks == 0);
        pgr_gbl::g_ui_league_clicks = 3;
        pgr_gbl::g_ui_league_clicked = 9000;
        pgr_gbl::prune_league_click_state_locked(1000);
        assert(pgr_gbl::g_ui_league_clicks == 0);
        pgr_gbl::set_league_config("auto", 0, "", true);
        assert(pgr_gbl::g_league_tab == pgr_gbl_league::LeagueTab::AUTO);
        assert(pgr_gbl::g_ui_league_clicks == 0);

        // Party confirm retry budget resets on timeout and on widget/league changes.
        {
            std::lock_guard<std::mutex> lock(pgr_gbl::g_ui_mu);
            pgr_gbl::reset_party_click_budget_locked();
            pgr_gbl::g_ui_party_clicks = 3;
            pgr_gbl::g_ui_party_clicked = 2000;
            pgr_gbl::prune_party_click_state_locked(4000);
            assert(pgr_gbl::g_ui_party_clicks == 3);
            pgr_gbl::prune_party_click_state_locked(2000 + pgr_gbl::kPartyClickRetryWindowMs + 1);
            assert(pgr_gbl::g_ui_party_clicks == 0 && pgr_gbl::g_ui_party_clicked == 0);
            // Widget/league change drops the budget immediately.
            pgr_gbl::g_party_widget = reinterpret_cast<const void *>(static_cast<uintptr_t>(0x1111));
            pgr_gbl::g_party_league_id = 1500;
            pgr_gbl::g_ui_party_clicks = 3;
            pgr_gbl::g_ui_party_clicked = 5000;
            assert(pgr_gbl::note_party_context_locked(
                reinterpret_cast<const void *>(static_cast<uintptr_t>(0x2222)), 1500));
            assert(pgr_gbl::g_ui_party_clicks == 0 && pgr_gbl::g_ui_party_clicked == 0);
            assert(!pgr_gbl::note_party_context_locked(
                reinterpret_cast<const void *>(static_cast<uintptr_t>(0x2222)), 1500));
            // League change also drops the budget.
            pgr_gbl::g_ui_party_clicks = 3;
            pgr_gbl::g_ui_party_clicked = 5100;
            assert(pgr_gbl::note_party_context_locked(
                reinterpret_cast<const void *>(static_cast<uintptr_t>(0x2222)), 2500));
            assert(pgr_gbl::g_ui_party_clicks == 0 && pgr_gbl::g_ui_party_clicked == 0);
            pgr_gbl::reset_party_state_locked();
        }

        // Party rank state survives a single-tick widget flicker, then clears after grace.
        pgr_gbl::g_party_widget = reinterpret_cast<const void *>(static_cast<uintptr_t>(0x1234));
        pgr_gbl::g_party_rank_done = true;
        pgr_gbl::g_party_league_id = 1500;
        pgr_gbl::g_party_rank_ms = 1000;
        pgr_gbl::g_party_last_seen_ms = 1000;
        pgr_gbl::prune_party_state_locked(1200);
        assert(pgr_gbl::g_party_widget != nullptr);
        assert(pgr_gbl::g_party_rank_done);
        assert(pgr_gbl::g_party_league_id == 1500);
        pgr_gbl::prune_party_state_locked(1000 + pgr_gbl::kPartyStateGraceMs + 1);
        assert(pgr_gbl::g_party_widget == nullptr);
        assert(!pgr_gbl::g_party_rank_done);
        assert(pgr_gbl::g_party_league_id == 0);
        pgr_gbl::clear_ui_stage_locked();
    }

    // --- AUTO disabled-league fallback: bounded scroll retries, then hub re-entry --------
    {
        pgr_gbl::clear_ui_stage_locked();
        {
            std::lock_guard<std::mutex> lock(pgr_gbl::g_ui_mu);
            // All panels locked/disabled -> scroll retry plan, never a click on a disabled panel.
            pgr_gbl::g_league_scroll_attempts = 0;
            auto plan = pgr_gbl::plan_league_no_panels_locked(10000, 3, 3);
            assert(plan.scroll && !plan.hub_retry && plan.reset_clicks);
            assert(std::strcmp(plan.stage, "league_no_open_scroll") == 0);
            // Same-millisecond retries are throttled (no spin).
            plan = pgr_gbl::plan_league_no_panels_locked(10100, 3, 3);
            assert(!plan.scroll && !plan.hub_retry);
            // Second retry, then the bounded hub-navigation fallback.
            plan = pgr_gbl::plan_league_no_panels_locked(10000 + pgr_gbl::kLeagueNoPanelsMinGapMs + 1, 3, 3);
            assert(plan.scroll);
            plan = pgr_gbl::plan_league_no_panels_locked(10000 + 2 * (pgr_gbl::kLeagueNoPanelsMinGapMs + 1), 3, 3);
            assert(plan.hub_retry && !plan.scroll && std::strcmp(plan.stage, "league_hub_retry") == 0);
            assert(pgr_gbl::g_league_no_panels_streak == 0 && pgr_gbl::g_league_scroll_attempts == 0);
            // Open panels are never treated as the disabled fallback.
            plan = pgr_gbl::plan_league_no_panels_locked(90000, 3, 2);
            assert(!plan.scroll && !plan.hub_retry && std::strcmp(plan.stage, "league_no_panels") == 0);
        }
        pgr_gbl::clear_ui_stage_locked();
    }

    // --- AutoWin latch, pre-battle awaiting and post-win claim pacing -------------------
    {
        pgr_gbl::reset_for_test();
        fake_host_stopping = true;
        telemetry_valid = true;
        telemetry = PgrGblTelemetry{};
        telemetry.version = 1;
        telemetry.size = sizeof(PgrGblTelemetry);
        telemetry.valid = 1;
        telemetry.combat_active = 1;
        telemetry.hp = 100;
        telemetry.max_hp = 100;
        telemetry.energy = 10;
        telemetry.shields = 1;
        telemetry.charge_choice = -1;
        telemetry.shield_choice = -1;
        pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 201);
        callback_count = 0;
        last_action = pgr_gbl::Action::NONE;
        // host_stopping flicker with live combat telemetry must latch, not await.
        pgr_gbl::tick(1, nullptr);
        assert(pgr_gbl::match_active());
        assert(callback_count == 1 && last_action == pgr_gbl::Action::TAP_FAST);
        fake_host_stopping = false;

        // No combat telemetry or battle UI: stay in pre-battle awaiting without a match.
        pgr_gbl::reset_for_test();
        telemetry_valid = false;
        fake_host_stopping = false;
        pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 202);
        callback_count = 0;
        pgr_gbl::tick(1, nullptr);
        assert(!pgr_gbl::match_active() && !pgr_gbl::busy());
        assert(callback_count == 0);

        // Post-win reward claim: one tap per cooldown, then MatchState/busy reset.
        pgr_gbl::reset_for_test();
        telemetry_valid = true;
        telemetry = PgrGblTelemetry{};
        telemetry.version = 1;
        telemetry.size = sizeof(PgrGblTelemetry);
        telemetry.valid = 1;
        telemetry.combat_active = 1;
        telemetry.hp = 100;
        telemetry.max_hp = 100;
        telemetry.shields = 1;
        telemetry.charge_choice = -1;
        telemetry.shield_choice = -1;
        report_count = 0;
        last_report = -1;
        callback_count = 0;
        pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 203);
        pgr_gbl::tick(1, nullptr);
        assert(pgr_gbl::match_active() && pgr_gbl::busy());
        sleep_ms(110);
        telemetry_valid = false;
        fake_host_stopping = true;
        callback_count = 0;
        last_action = pgr_gbl::Action::NONE;
        pgr_gbl::tick(1, nullptr);
        assert(callback_count == 1 && last_action == pgr_gbl::Action::CLAIM_REWARD);
        assert(report_count == 1 && last_report == 1);
        assert(pgr_gbl::match_active() && pgr_gbl::busy());
        assert(pgr_gbl::g_match.last_claim != 0);
        // Inside the cooldown the claim is not repeated (no double tap).
        sleep_ms(110);
        callback_count = 0;
        pgr_gbl::tick(1, nullptr);
        assert(callback_count == 0 && pgr_gbl::match_active());
        // After the cooldown with no combat, MatchState and busy reset cleanly.
        sleep_ms(920);
        callback_count = 0;
        pgr_gbl::tick(1, nullptr);
        assert(callback_count == 0);
        assert(!pgr_gbl::match_active() && !pgr_gbl::busy());
        int ended_action = -1;
        assert(pgr_gbl::take_match_end(&ended_action));
        assert(ended_action == int(pgr_gbl::Action::CLAIM_REWARD));
        assert(!pgr_gbl::take_match_end(&ended_action));
        fake_host_stopping = false;
        telemetry_valid = false;
        pgr_gbl::reset_for_test();
    }

    // --- Offline matchup card JSON, foe fast-move count, catch hint and overfarm -------
    {
        pgr_gbl::reset_for_test();
        fake_host_stopping = false;
        telemetry_valid = true;
        telemetry = PgrGblTelemetry{};
        telemetry.version = 1;
        telemetry.size = sizeof(PgrGblTelemetry);
        telemetry.valid = 1;
        telemetry.combat_active = 1;
        telemetry.hp = 90;
        telemetry.max_hp = 120;
        telemetry.energy = 100;
        telemetry.shields = 1;
        telemetry.active_dex = 6;
        telemetry.active_type[0] = 10;  // fire
        telemetry.active_type[1] = 3;   // flying
        telemetry.active_fast_type = 10;
        telemetry.active_fast_power = 10;
        telemetry.active_fast_energy = 8;
        telemetry.active_charge_type[0] = 10;
        telemetry.active_charge_power[0] = 55;
        telemetry.active_charge_energy[0] = 35;
        telemetry.active_charge_type[1] = 3;
        telemetry.active_charge_power[1] = 80;
        telemetry.active_charge_energy[1] = 55;
        telemetry.foe_dex = 9;
        telemetry.foe_type[0] = 11;  // water
        telemetry.foe_hp = 80;
        telemetry.foe_max_hp = 100;
        telemetry.foe_energy = 20;
        telemetry.foe_shields = 1;
        telemetry.foe_fast_type = 11;
        telemetry.foe_fast_power = 12;
        telemetry.foe_fast_energy = 10;
        telemetry.foe_charge_type[0] = 11;
        telemetry.foe_charge_power[0] = 90;
        telemetry.foe_charge_energy[0] = 50;
        telemetry.charge_choice = -1;
        telemetry.shield_choice = -1;
        pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 301);
        pgr_gbl::tick(1, nullptr);  // latch the match
        assert(pgr_gbl::match_active());
        sleep_ms(110);
        pgr_gbl::tick(1, nullptr);  // first energy sample (20)
        // Foe gained two fast moves (20 -> 40), one fast move (10 energy) from the 50 cost.
        sleep_ms(110);
        telemetry.foe_energy = 40;
        telemetry.energy = 60;
        pgr_gbl::tick(1, nullptr);
        const pgr_gbl::Telemetry seen = pgr_gbl::last_telemetry();
        assert(seen.foe_fast_count == 2);
        assert(seen.catch_state == 2 && seen.catch_fast_to_charge == 1);
        assert(seen.overfarm_headroom == 60 - 35);
        const std::string json = pgr_gbl::matchup_json();
        assert(json.find("\"inBattle\":1") != std::string::npos);
        assert(json.find("\"name\":\"Charizard\"") != std::string::npos);
        assert(json.find("\"name\":\"Blastoise\"") != std::string::npos);
        assert(json.find("\"types\":[10,3]") != std::string::npos);
        assert(json.find("\"moveCount\":2") != std::string::npos);
        assert(json.find("\"catchState\":2") != std::string::npos);
        // Foe energy reaches the charged cost: catch state becomes ready.
        sleep_ms(110);
        telemetry.foe_energy = 50;
        pgr_gbl::tick(1, nullptr);
        assert(pgr_gbl::last_telemetry().catch_state == 3);
        assert(pgr_gbl::last_telemetry().catch_fast_to_charge == 0);
        // A charged move spends foe energy and resets the count.
        sleep_ms(110);
        telemetry.foe_energy = 0;
        pgr_gbl::tick(1, nullptr);
        assert(pgr_gbl::last_telemetry().foe_fast_count == 0);
        pgr_gbl::set_mode(pgr_gbl::Mode::OFF, 0);
        telemetry_valid = false;
        pgr_gbl::reset_for_test();
    }

    // --- FOE matchup fallback is display-only; observed moves latch and filter -----------
    {
        pgr_gbl::reset_for_test();
        pgr_gbl::set_action_callback(&on_action, nullptr);
        fake_host_stopping = false;
        telemetry_valid = true;
        telemetry = PgrGblTelemetry{};
        telemetry.version = 1;
        telemetry.size = sizeof(PgrGblTelemetry);
        telemetry.valid = 1;
        telemetry.combat_active = 1;
        telemetry.hp = 120;
        telemetry.max_hp = 150;
        telemetry.energy = 0;
        telemetry.shields = 1;
        telemetry.active_dex = 131;
        telemetry.active_type[0] = 11;
        telemetry.active_type[1] = 15;
        telemetry.active_fast_type = 14;
        telemetry.active_fast_energy = 8;
        telemetry.foe_dex = 131;  // Lapras water/ice
        telemetry.foe_type[0] = 11;
        telemetry.foe_type[1] = 15;
        telemetry.foe_hp = 100;
        telemetry.foe_max_hp = 140;
        telemetry.foe_energy = 0;
        telemetry.foe_shields = 1;
        telemetry.foe_fast_type = 0;
        telemetry.foe_charge_type[0] = 0;
        telemetry.foe_charge_type[1] = 0;
        telemetry.charge_choice = -1;
        telemetry.shield_choice = -1;
        pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 401);
        pgr_gbl::tick(1, nullptr);  // latch match
        assert(pgr_gbl::match_active());
        const std::string fallback = pgr_gbl::matchup_json();
        assert(fallback.find("\"inBattle\":1") != std::string::npos);
        const size_t foe_pos = fallback.find("\"foe\":");
        assert(foe_pos != std::string::npos);
        const std::string foe_json = fallback.substr(foe_pos);
        assert(foe_json.find("\"fast\":{\"type\":11") != std::string::npos);
        assert(foe_json.find("\"charged\":[{\"type\":11") != std::string::npos);
        assert(foe_json.find("{\"type\":15") != std::string::npos);
        // Fallback guesses never mutate the raw telemetry used by switch/shield logic.
        const pgr_gbl::Telemetry raw = pgr_gbl::last_telemetry();
        assert(raw.foe_charge_type[0] == 0 && raw.foe_charge_type[1] == 0);
        assert(raw.foe_fast_type == 0);
        assert(pgr_gbl::g_last_telemetry.foe_charge_type[0] == 0);
        // Latch real observed moves (deduped by type) from live telemetry.
        sleep_ms(110);
        telemetry.foe_fast_type = 11;
        telemetry.foe_fast_power = 12;
        telemetry.foe_fast_energy = 10;
        telemetry.foe_charge_type[0] = 11;
        telemetry.foe_charge_power[0] = 90;
        telemetry.foe_charge_energy[0] = 50;
        telemetry.foe_charge_type[1] = 15;
        telemetry.foe_charge_power[1] = 100;
        telemetry.foe_charge_energy[1] = 60;
        pgr_gbl::tick(1, nullptr);
        sleep_ms(110);
        telemetry.foe_fast_type = 0;
        telemetry.foe_fast_power = 0;
        telemetry.foe_fast_energy = 0;
        telemetry.foe_charge_type[0] = 0;
        telemetry.foe_charge_type[1] = 0;
        telemetry.foe_charge_power[0] = 0;
        telemetry.foe_charge_power[1] = 0;
        pgr_gbl::tick(1, nullptr);
        const std::string observed = pgr_gbl::matchup_json();
        const size_t obs_pos = observed.find("\"foe\":");
        assert(obs_pos != std::string::npos);
        const std::string obs_foe = observed.substr(obs_pos);
        assert(obs_foe.find("\"fast\":{\"type\":11,\"power\":12,\"energy\":10,") != std::string::npos);
        assert(obs_foe.find("{\"type\":11,\"power\":90,\"energy\":50,") != std::string::npos);
        assert(obs_foe.find("{\"type\":15,\"power\":100,\"energy\":60,") != std::string::npos);
        const pgr_gbl::Telemetry raw2 = pgr_gbl::last_telemetry();
        assert(raw2.foe_charge_type[0] == 0 && raw2.foe_charge_type[1] == 0);
        // Single live charged type still fills the missing bar with the other foe type.
        sleep_ms(110);
        telemetry.foe_charge_type[0] = 11;
        telemetry.foe_charge_type[1] = 0;
        pgr_gbl::tick(1, nullptr);
        const std::string single = pgr_gbl::matchup_json();
        const size_t single_pos = single.find("\"foe\":");
        assert(single_pos != std::string::npos);
        const std::string single_foe = single.substr(single_pos);
        assert(single_foe.find("\"charged\":[{\"type\":11") != std::string::npos);
        assert(single_foe.find("{\"type\":15") != std::string::npos);
        // Stop clears telemetry, matchup log and the observed move cache.
        pgr_gbl::set_mode(pgr_gbl::Mode::OFF, 0);
        assert(!pgr_gbl::last_telemetry().valid);
        assert(pgr_gbl::g_matchup_last_log.empty());
        for (int i = 0; i < pgr_gbl::kFoeObservedMax; ++i)
            assert(!pgr_gbl::g_foe_observed[i].used);
        telemetry_valid = false;
        pgr_gbl::reset_for_test();
    }

    // --- AUTO rotation and explicit chosen-league acceptance/preservation/fallback -------
    {
        pgr_gbl::reset_for_test();
        auto make_league = [](const char *label, int64_t id, int cap) {
            pgr_gbl_league::LeagueInfo l;
            l.label = label;
            l.league_id = id;
            l.cp_cap = cap;
            l.cp_cap_known = true;
            pgr_gbl_league::finalize(l);
            return l;
        };
        pgr_gbl_league::LeagueInfo leagues[5];
        leagues[0] = make_league("Great League", 1, 1500);
        leagues[1] = make_league("Ultra League", 2, 2500);
        leagues[2] = make_league("Master League", 3, 0);
        leagues[3] = make_league("Holiday Cup", 4, 1500);
        leagues[4] = make_league("Mega Edition Ultra", 5, 2500);
        pgr_gbl_league::LeagueTabPick pick =
            pgr_gbl_league::pick_league_panel(leagues, 5, pgr_gbl_league::LeagueTab::AUTO, false, 0);
        assert(pick.index == 2 && !pick.preserve_current && !pick.fallback);
        // Explicit MASTER accepts and preserves the currently selected Master panel.
        pick = pgr_gbl_league::pick_league_panel(leagues, 5, pgr_gbl_league::LeagueTab::MASTER, true, 3);
        assert(pick.index == 2 && pick.preserve_current && !pick.fallback);
        // Explicit CUP preserves the chosen current cup even when another cup has higher priority.
        pick = pgr_gbl_league::pick_league_panel(leagues, 5, pgr_gbl_league::LeagueTab::CUP, true, 4);
        assert(pick.index == 3 && pick.preserve_current && !pick.fallback);
        // Chosen league genuinely unavailable: fall back to rotation without changing the tab.
        pick = pgr_gbl_league::pick_league_panel(leagues, 2, pgr_gbl_league::LeagueTab::MASTER, false, 0);
        assert(pick.index == 1 && !pick.preserve_current && pick.fallback);
        pgr_gbl_league::LeagueInfo mega_master = make_league("Master League: Mega", 9, 0);
        assert(pgr_gbl_league::matches_tab(mega_master, pgr_gbl_league::LeagueTab::CUP));
        assert(pgr_gbl_league::matches_tab(mega_master, pgr_gbl_league::LeagueTab::MASTER));
        // Tab latches: AUTO and explicit choices parse; stopping/clearing entry latches
        // preserves the stored preference instead of clobbering it.
        pgr_gbl::set_league_config("auto", 0, "", true);
        assert(pgr_gbl::g_league_tab == pgr_gbl_league::LeagueTab::AUTO);
        pgr_gbl::set_league_config("master", 0, "", true);
        assert(pgr_gbl::g_league_tab == pgr_gbl_league::LeagueTab::MASTER);
        pgr_gbl::clear_ui_stage_locked();
        assert(pgr_gbl::g_league_tab == pgr_gbl_league::LeagueTab::MASTER);
        pgr_gbl::reset_league_entry_latches_locked();
        assert(pgr_gbl::g_league_tab == pgr_gbl_league::LeagueTab::MASTER);
        pgr_gbl::set_mode(pgr_gbl::Mode::OFF, 0);
        assert(pgr_gbl::g_league_tab == pgr_gbl_league::LeagueTab::MASTER);
        pgr_gbl::set_league_config("cup", 0, "", true);
        assert(pgr_gbl::g_league_tab == pgr_gbl_league::LeagueTab::CUP);
        pgr_gbl::set_league_config("nonsense", 0, "", true);
        assert(pgr_gbl::g_league_tab == pgr_gbl_league::LeagueTab::AUTO);
        // Pinned/pre-made party detection: auto-pick off, pinned slot or pinned name keeps
        // the selected league/party; plain auto team stays auto.
        {
            pgr_gbl_league::TeamPrefs prefs;
            assert(!pgr_gbl_league::team_is_pinned(prefs));
            prefs.auto_pick = false;
            assert(pgr_gbl_league::team_is_pinned(prefs));
            assert(std::strcmp(pgr_gbl_league::team_pin_reason(prefs), "auto-pick off") == 0);
            prefs.auto_pick = true;
            prefs.preferred_slot = 2;
            assert(pgr_gbl_league::team_is_pinned(prefs));
            assert(std::strcmp(pgr_gbl_league::team_pin_reason(prefs), "party slot pinned") == 0);
            prefs.preferred_slot = 0;
            prefs.preferred_name = "Dragonite";
            assert(pgr_gbl_league::team_is_pinned(prefs));
            assert(std::strcmp(pgr_gbl_league::team_pin_reason(prefs), "party name pinned") == 0);
        }
        pgr_gbl::reset_for_test();
    }

    // --- GBL already-selected league guard + Smart PvP prediction JSON ----------------
    {
        pgr_gbl::reset_for_test();
        using pgr_gbl_league::LeagueInfo;
        using pgr_gbl_league::LeagueTab;
        auto make_league = [](const char *label, int64_t id, int cap) {
            LeagueInfo l;
            l.label = label;
            l.league_id = id;
            l.cp_cap = cap;
            l.cp_cap_known = true;
            pgr_gbl_league::finalize(l);
            return l;
        };
        // Leading selection marker (*) and normalized labels match zero-id cup panels.
        assert(pgr_gbl_league::normalize_league_label("*Great League: Mega Edition") ==
               "great league: mega edition");
        assert(pgr_gbl_league::league_label_matches("*Great League: Mega Edition",
                                                     "Great League: Mega Edition(1500,mega)"));
        LeagueInfo panels[4] = {
            make_league("Great League", 1, 1500),
            make_league("Ultra League", 2, 2500),
            make_league("*Great League: Mega Edition", 0, 1500),
            make_league("Master League", 3, 0),
        };
        // Selected cup panel is the active LeagueDiscovery target and is accepted.
        panels[2].selected = true;
        int active = pgr_gbl_league::active_league_panel_index(
            panels, 4, LeagueTab::CUP, false, 0, false, LeagueInfo{});
        assert(active == 2);
        // Cached zero-id active league also matches its label.
        panels[2].selected = false;
        const LeagueInfo cached = make_league("Great League: Mega Edition(1500,mega)", 0, 1500);
        active = pgr_gbl_league::active_league_panel_index(
            panels, 4, LeagueTab::GREAT, false, 0, true, cached);
        assert(active == 2);
        // Locked/future panels are never accepted as the selected active league.
        panels[1].selected = true;
        panels[1].locked = true;
        active = pgr_gbl_league::active_league_panel_index(
            panels, 4, LeagueTab::ULTRA, false, 0, false, LeagueInfo{});
        assert(active == -1);
        pgr_gbl::reset_for_test();

        // Prediction JSON: ids, buff tags, fast-move/turn projections and 1/2-move indicator.
        pgr_gbl::set_action_callback(&on_action, nullptr);
        fake_host_stopping = false;
        telemetry_valid = true;
        telemetry = PgrGblTelemetry{};
        telemetry.version = 1;
        telemetry.size = sizeof(PgrGblTelemetry);
        telemetry.valid = 1;
        telemetry.combat_active = 1;
        telemetry.hp = 120;
        telemetry.max_hp = 150;
        telemetry.energy = 20;
        telemetry.shields = 1;
        telemetry.active_dex = 131;
        telemetry.active_type[0] = 11;
        telemetry.active_type[1] = 15;
        telemetry.active_fast_type = 14;
        telemetry.active_fast_power = 8;
        telemetry.active_fast_energy = 8;
        telemetry.active_fast_id = 221;
        telemetry.active_charge_type[0] = 11;
        telemetry.active_charge_power[0] = 90;
        telemetry.active_charge_energy[0] = 50;
        telemetry.active_charge_id[0] = 57;
        telemetry.active_charge_type[1] = 15;
        telemetry.active_charge_power[1] = 100;
        telemetry.active_charge_energy[1] = 60;
        telemetry.active_charge_id[1] = 58;
        telemetry.foe_dex = 131;
        telemetry.foe_type[0] = 11;
        telemetry.foe_type[1] = 15;
        telemetry.foe_hp = 100;
        telemetry.foe_max_hp = 140;
        telemetry.foe_energy = 10;
        telemetry.foe_shields = 1;
        telemetry.foe_fast_type = 14;
        telemetry.foe_fast_power = 8;
        telemetry.foe_fast_energy = 8;
        telemetry.foe_fast_id = 221;
        telemetry.foe_charge_type[0] = 11;
        telemetry.foe_charge_power[0] = 90;
        telemetry.foe_charge_energy[0] = 50;
        telemetry.foe_charge_id[0] = 57;
        telemetry.foe_charge_type[1] = 15;
        telemetry.foe_charge_power[1] = 100;
        telemetry.foe_charge_energy[1] = 60;
        telemetry.foe_charge_id[1] = 58;
        telemetry.charge_choice = -1;
        telemetry.shield_choice = -1;
        pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 402);
        pgr_gbl::tick(1, nullptr);
        const std::string pred = pgr_gbl::matchup_json();
        assert(pred.find("\"foeFastCount\":") != std::string::npos);
        assert(pred.find("\"overfarmHeadroom\":") != std::string::npos);
        assert(pred.find("\"catchState\":") != std::string::npos);
        assert(pred.find("\"catchFastToCharge\":") != std::string::npos);
        assert(pred.find("\"shieldPolicy\":\"kPvp\"") != std::string::npos);
        assert(pred.find("\"prediction\":{") != std::string::npos);
        const size_t fpos = pred.find("\"foe\":");
        assert(fpos != std::string::npos);
        const std::string foe_json = pred.substr(fpos);
        assert(foe_json.find("\"id\":57") != std::string::npos);
        assert(foe_json.find("\"fastMoves\":5") != std::string::npos);
        assert(foe_json.find("\"turnsToCharge\":5") != std::string::npos);
        assert(foe_json.find("\"buffMask\":0") != std::string::npos);
        assert(foe_json.find("\"buffTags\":\"\"") != std::string::npos);
        assert(foe_json.find("\"moveCount\":2") != std::string::npos);
        assert(foe_json.find("\"moveCountCertain\":1") != std::string::npos);
        const size_t apos = pred.find("\"active\":");
        assert(apos != std::string::npos && apos < fpos);
        const std::string act_json = pred.substr(apos, fpos - apos);
        // Active: 50 energy - 20 = 30 -> 4 fast moves (8 energy each) * 1 turn.
        assert(act_json.find("\"fastMoves\":4") != std::string::npos);
        assert(act_json.find("\"moveCount\":2") != std::string::npos);
        pgr_gbl::set_mode(pgr_gbl::Mode::OFF, 0);
        telemetry_valid = false;
        pgr_gbl::reset_for_test();
    }

    // --- Edition league matching, hub_back/Cancel guard and stray exit dialog -------
    {
        pgr_gbl::reset_for_test();
        using pgr_gbl_league::LeagueInfo;
        using pgr_gbl_league::LeagueTab;
        auto make_league = [](const char *label, int64_t id, int cap) {
            LeagueInfo l;
            l.label = label;
            l.league_id = id;
            l.cp_cap = cap;
            l.cp_cap_known = true;
            pgr_gbl_league::finalize(l);
            return l;
        };
        const LeagueInfo master_mega =
            make_league("Master League: Mega Edition", 10, 0);
        const LeagueInfo great_mega =
            make_league("Great League: Mega Edition(1500,mega)", 11, 1500);
        const LeagueInfo holiday_great =
            make_league("Holiday Cup: Great League Edition(1500)", 12, 1500);
        const LeagueInfo ultra_mega =
            make_league("Ultra League: Mega Edition(2500,mega)", 13, 2500);
        assert(pgr_gbl_league::matches_tab(great_mega, LeagueTab::GREAT));
        assert(pgr_gbl_league::matches_tab(great_mega, LeagueTab::CUP));
        assert(pgr_gbl_league::matches_tab(holiday_great, LeagueTab::GREAT));
        assert(pgr_gbl_league::matches_tab(ultra_mega, LeagueTab::ULTRA));
        assert(pgr_gbl_league::matches_tab(master_mega, LeagueTab::MASTER));
        assert(!pgr_gbl_league::matches_tab(great_mega, LeagueTab::MASTER));

        // tab=great picks the Mega/Holiday Great editions instead of falling back to
        // Master League index 0.
        LeagueInfo panels[4] = {master_mega, great_mega, holiday_great, ultra_mega};
        pgr_gbl_league::LeagueTabPick pick =
            pgr_gbl_league::pick_league_panel(panels, 4, LeagueTab::GREAT, false, 0);
        assert(pick.index == 1 && !pick.fallback && !pick.preserve_current);
        LeagueInfo two[2] = {master_mega, holiday_great};
        pick = pgr_gbl_league::pick_league_panel(two, 2, LeagueTab::GREAT, false, 0);
        assert(pick.index == 1 && !pick.fallback);
        // Settings-selected league id is preserved when it matches the chosen edition tab.
        pick = pgr_gbl_league::pick_league_panel(two, 2, LeagueTab::GREAT, true, 12);
        assert(pick.index == 1 && pick.preserve_current && !pick.fallback);
        // Plain standard league is preferred over an edition variant when both are open.
        const LeagueInfo ultra_plain = make_league("Ultra League", 14, 2500);
        LeagueInfo ultra_panels[2] = {ultra_mega, ultra_plain};
        pick = pgr_gbl_league::pick_league_panel(ultra_panels, 2, LeagueTab::ULTRA, false, 0);
        assert(pick.index == 1 && !pick.fallback);
        // Full Settings labels parse to their base standard tier; plain cups stay CUP.
        assert(pgr_gbl_league::parse_league_tab("Great League: Mega Edition(1500,mega)") ==
               LeagueTab::GREAT);
        assert(pgr_gbl_league::parse_league_tab("Holiday Cup: Great League Edition(1500)") ==
               LeagueTab::GREAT);
        assert(pgr_gbl_league::parse_league_tab("Ultra League: Mega Edition") == LeagueTab::ULTRA);
        assert(pgr_gbl_league::parse_league_tab("Master League: Mega Edition") ==
               LeagueTab::MASTER);
        assert(pgr_gbl_league::parse_league_tab("Holiday Cup") == LeagueTab::CUP);

        // hub_back/Cancel is hard-blocked when a league is selected, on team pick or in battle.
        pgr_gbl::HubBackGuardState guard;
        assert(pgr_gbl::hub_back_allowed(guard));
        guard = pgr_gbl::HubBackGuardState{};
        guard.league_selected = true;
        assert(!pgr_gbl::hub_back_allowed(guard));
        assert(std::strcmp(pgr_gbl::hub_back_block_reason(guard), "league_selected") == 0);
        guard = pgr_gbl::HubBackGuardState{};
        guard.on_party_screen = true;
        assert(!pgr_gbl::hub_back_allowed(guard));
        assert(std::strcmp(pgr_gbl::hub_back_block_reason(guard), "party_screen") == 0);
        guard = pgr_gbl::HubBackGuardState{};
        guard.in_battle = true;
        assert(!pgr_gbl::hub_back_allowed(guard));
        assert(std::strcmp(pgr_gbl::hub_back_block_reason(guard), "battle") == 0);
        assert(!pgr_gbl::hub_back_method_allowed("CombatLeagueWidget", "Cancel"));
        assert(!pgr_gbl::hub_back_method_allowed("CombatLeagueWidget", "OnCancel"));
        assert(!pgr_gbl::hub_back_method_allowed("CombatLeagueWidget", "Dismiss"));
        assert(!pgr_gbl::hub_back_method_allowed("CombatLeagueWidget", "OnEscape"));
        assert(pgr_gbl::hub_back_method_allowed("CombatLeagueWidget", "OnBackButtonPressed"));
        assert(pgr_gbl::hub_back_method_allowed("CombatLeagueWidget", "Close"));

        // No infinite hub_retry loop: retries are throttled and only one bounded hub_retry
        // is emitted per no-panel cycle.
        pgr_gbl::clear_ui_stage_locked();
        {
            std::lock_guard<std::mutex> lock(pgr_gbl::g_ui_mu);
            pgr_gbl::g_league_scroll_attempts = 0;
            pgr_gbl::g_league_no_panels_streak = 0;
            pgr_gbl::g_league_no_panels_ms = 0;
            auto plan = pgr_gbl::plan_league_no_panels_locked(1000, 5, 5);
            assert(plan.scroll && !plan.hub_retry);
            plan = pgr_gbl::plan_league_no_panels_locked(1001, 5, 5);
            assert(!plan.scroll && !plan.hub_retry);
            const uint64_t second = 1000 + pgr_gbl::kLeagueNoPanelsMinGapMs + 1;
            plan = pgr_gbl::plan_league_no_panels_locked(second, 5, 5);
            assert(plan.scroll && !plan.hub_retry);
            const uint64_t third = 1000 + 2 * (pgr_gbl::kLeagueNoPanelsMinGapMs + 1);
            plan = pgr_gbl::plan_league_no_panels_locked(third, 5, 5);
            assert(plan.hub_retry && std::strcmp(plan.stage, "league_hub_retry") == 0);
            plan = pgr_gbl::plan_league_no_panels_locked(third, 5, 5);
            assert(!plan.scroll && !plan.hub_retry);
        }
        pgr_gbl::clear_ui_stage_locked();

        // Stray "Exit the Trainer Battle?" dialog: dismissed with NO outside AUTO_LOSS,
        // and never with YES. AUTO_LOSS/forfeit keeps its own intentional quit path.
        pgr_gbl::ExitDialogDecision exit =
            pgr_gbl::classify_exit_dialog("Exit the Trainer Battle?", false);
        assert(exit.exit_dialog && exit.dismiss_no && !exit.allow_yes);
        exit = pgr_gbl::classify_exit_dialog("Exit the Trainer Battle?", true);
        assert(exit.exit_dialog && !exit.dismiss_no && !exit.allow_yes);
        exit = pgr_gbl::classify_exit_dialog("Are you sure you want to leave this battle?", false);
        assert(exit.exit_dialog && exit.dismiss_no && !exit.allow_yes);
        exit = pgr_gbl::classify_exit_dialog("Use your Rocket Radar?", false);
        assert(!exit.exit_dialog && !exit.dismiss_no && !exit.allow_yes);
        pgr_gbl::reset_for_test();
    }

    // --- Cooldown-gated smart switch: cooldown 0 allows swap, cooldown > 0 blocks -------
    {
        using namespace pgr_gbl_switch;
        SwitchContext ctx;
        ctx.active_type[0] = 12;  // grass
        ctx.active_type[1] = 0;
        ctx.active_attack = 180;
        ctx.active_defense = 150;
        ctx.active_hp = 120;
        ctx.active_max_hp = 150;
        ctx.active_energy = 10;
        ctx.active_fast.type = 12; ctx.active_fast.power = 10; ctx.active_fast.energy = 8;
        ctx.active_fast.seconds = 1.0; ctx.active_fast.known = true;
        ctx.active_charged[0].type = 12; ctx.active_charged[0].power = 90;
        ctx.active_charged[0].energy = 60; ctx.active_charged[0].seconds = 2.5;
        ctx.active_charged[0].charged = true; ctx.active_charged[0].known = true;
        ctx.foe_type[0] = 11;  // Lapras water/ice
        ctx.foe_type[1] = 15;
        ctx.foe_attack = 200;
        ctx.foe_defense = 160;
        ctx.foe_hp = 140;
        ctx.foe_max_hp = 140;
        ctx.now_ms = 200000;
        BenchMon bench[1];
        BenchMon &mon = bench[0];
        mon.index = 1;
        mon.hp = 140;
        mon.max_hp = 150;
        mon.type[0] = 13;  // electric
        mon.type[1] = 0;
        mon.attack = 200;
        mon.defense = 170;
        mon.fast.type = 13; mon.fast.power = 12; mon.fast.energy = 10;
        mon.fast.seconds = 1.0; mon.fast.known = true;
        mon.known = true;
        Policy policy;
        Decision d = decide(ctx, bench, 1, policy);
        assert(d.swap_index == 0 && d.party_index == 1 && d.cooldown_ms == 0);
        assert(d.swap_score > 0.0 && d.swap_score > d.active_score);
        assert(d.foe_types[0] == 11 && d.foe_types[1] == 15);
        ctx.last_switch_ms = ctx.now_ms - 1000;
        d = decide(ctx, bench, 1, policy);
        assert(d.swap_index < 0 && d.cooldown_ms > 0 && d.swap_score > 0.0);
        assert(std::strcmp(d.why, "cooldown_active") == 0);
        assert(std::strcmp(d.block_detail, "swap_cooldown") == 0);
        ctx.last_switch_ms = 0;
        ctx.game_switch_timer_ms = 30000;
        d = decide(ctx, bench, 1, policy);
        assert(d.swap_index < 0 && d.cooldown_ms >= 30000 && d.swap_score > 0.0);
        assert(std::strcmp(d.why, "cooldown_active") == 0);
        assert(std::strcmp(d.block_detail, "game_switch_timer") == 0);
        ctx.game_switch_timer_ms = 0;
        // Unknown own typing still reports a nonzero bench swap_score, never swaps healthy.
        ctx.active_type[0] = 0;
        ctx.active_type[1] = 0;
        d = decide(ctx, bench, 1, policy);
        assert(d.swap_index < 0 && d.swap_score > 0.0);
        assert(std::strcmp(d.why, "active type unknown") == 0);

        // Tick gate: on cooldown the fast tap proceeds; cooldown elapsed queues the swap.
        pgr_gbl::reset_for_test();
        pgr_gbl::set_action_callback(&on_action, nullptr);
        fake_host_stopping = false;
        telemetry_valid = true;
        telemetry = PgrGblTelemetry{};
        telemetry.version = 1;
        telemetry.size = sizeof(PgrGblTelemetry);
        telemetry.valid = 1;
        telemetry.combat_active = 1;
        telemetry.hp = 120;
        telemetry.max_hp = 150;
        telemetry.energy = 0;
        telemetry.shields = 1;
        telemetry.active_dex = 3;
        telemetry.active_type[0] = 12;
        telemetry.active_fast_type = 12;
        telemetry.active_fast_power = 10;
        telemetry.active_fast_energy = 8;
        telemetry.active_fast_ms = 1000;
        telemetry.active_charge_type[0] = 12;
        telemetry.active_charge_power[0] = 90;
        telemetry.active_charge_energy[0] = 60;
        telemetry.active_charge_ms[0] = 2500;
        telemetry.foe_dex = 131;
        telemetry.foe_type[0] = 11;
        telemetry.foe_type[1] = 15;
        telemetry.foe_hp = 140;
        telemetry.foe_max_hp = 140;
        telemetry.charge_choice = -1;
        telemetry.shield_choice = -1;
        telemetry.bench_count = 0;  // latch the match without switch evaluation
        pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 501);
        callback_count = 0;
        last_action = pgr_gbl::Action::NONE;
        pgr_gbl::tick(1, nullptr);
        assert(pgr_gbl::match_active());
        assert(callback_count == 1 && last_action == pgr_gbl::Action::TAP_FAST);
        telemetry.bench_count = 1;
        telemetry.bench_index[0] = 1;
        telemetry.bench_id[0] = 777;
        telemetry.bench_hp[0] = 140;
        telemetry.bench_max_hp[0] = 150;
        telemetry.bench_type[0][0] = 13;
        telemetry.bench_type[0][1] = 0;
        telemetry.bench_attack[0] = 200;
        telemetry.bench_defense[0] = 170;
        telemetry.bench_fast_type[0] = 13;
        telemetry.bench_fast_power[0] = 12;
        telemetry.bench_fast_energy[0] = 10;
        telemetry.bench_fast_ms[0] = 1000;
        telemetry.bench_charge_energy[0] = 60;
        telemetry.bench_charge_ms[0] = 2500;
        {
            std::lock_guard<std::mutex> lock(pgr_gbl::g_mu);
            pgr_gbl::g_match.last_switch = pgr_gbl::clock_ms() - 1000;
        }
        sleep_ms(260);
        callback_count = 0;
        last_action = pgr_gbl::Action::NONE;
        pgr_gbl::tick(1, nullptr);
        assert(callback_count == 1 && last_action == pgr_gbl::Action::TAP_FAST);
        assert(!pgr_gbl::g_match.swap_pending);
        {
            std::lock_guard<std::mutex> lock(pgr_gbl::g_mu);
            pgr_gbl::g_match.last_switch = 0;
            pgr_gbl::g_match.swap_pending = false;
            pgr_gbl::g_match.swap_next = 0;
        }
        sleep_ms(260);
        callback_count = 0;
        last_action = pgr_gbl::Action::NONE;
        pgr_gbl::tick(1, nullptr);
        assert(callback_count == 0 && last_action == pgr_gbl::Action::NONE);
        assert(pgr_gbl::g_match.swap_pending || pgr_gbl::g_match.swap_fail_until != 0);
        // AUTO_LOSS/tanking never queues a swap.
        pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_LOSS, 502);
        {
            std::lock_guard<std::mutex> lock(pgr_gbl::g_mu);
            pgr_gbl::g_match.swap_pending = false;
        }
        sleep_ms(260);
        callback_count = 0;
        last_action = pgr_gbl::Action::NONE;
        pgr_gbl::tick(1, nullptr);
        assert(!pgr_gbl::g_match.swap_pending);
        assert(last_action != pgr_gbl::Action::SWAP);
        telemetry_valid = false;
        pgr_gbl::reset_for_test();
    }

    // --- Stop (map catch) -> fresh Settings start clears stale session/match/latches ----
    {
        pgr_gbl::reset_for_test();
        pgr_gbl::set_action_callback(&on_action, nullptr);
        pgr_gbl::set_league_config("master", 0, "", true);
        assert(pgr_gbl::g_league_tab == pgr_gbl_league::LeagueTab::MASTER);
        fake_host_stopping = false;
        telemetry_valid = true;
        telemetry = PgrGblTelemetry{};
        telemetry.version = 1;
        telemetry.size = sizeof(PgrGblTelemetry);
        telemetry.valid = 1;
        telemetry.combat_active = 1;
        telemetry.hp = 100;
        telemetry.max_hp = 100;
        telemetry.energy = 0;
        telemetry.shields = 1;
        telemetry.active_dex = 131;
        telemetry.active_type[0] = 11;
        telemetry.active_type[1] = 15;
        telemetry.foe_dex = 6;
        telemetry.foe_type[0] = 10;
        telemetry.foe_type[1] = 3;
        telemetry.foe_fast_type = 11;
        telemetry.foe_fast_power = 12;
        telemetry.foe_fast_energy = 10;
        telemetry.foe_charge_type[0] = 11;
        telemetry.foe_charge_power[0] = 90;
        telemetry.foe_charge_energy[0] = 50;
        telemetry.charge_choice = -1;
        telemetry.shield_choice = -1;
        pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 601);
        pgr_gbl::tick(1, nullptr);
        assert(pgr_gbl::match_active());
        assert(pgr_gbl::last_telemetry().valid);
        (void)pgr_gbl::matchup_json();
        assert(!pgr_gbl::g_matchup_last_log.empty());
        bool observed_before = false;
        for (int i = 0; i < pgr_gbl::kFoeObservedMax; ++i)
            observed_before = observed_before || pgr_gbl::g_foe_observed[i].used;
        assert(observed_before);
        assert(pgr_gbl::g_match.predictor.initialized);
        assert(pgr_gbl::g_match.predictor.observed_fast_type == 11);
        assert(pgr_gbl::g_match.predictor.observed_charge_type[0] == 11);
        assert(pgr_gbl::g_match.predictor.ewma.update(6, 1.0, 0.25) > 0.5);
        assert(pgr_gbl::g_match.predictor.bait.observe(6, 40, 35));
        {
            std::lock_guard<std::mutex> lock(pgr_gbl::g_ui_mu);
            pgr_gbl::g_ui_stage = "party_wait";
            pgr_gbl::g_ui_league_clicks = 2;
            pgr_gbl::g_ui_league_clicked = 123;
            pgr_gbl::g_ui_party_clicks = 2;
            pgr_gbl::g_ui_party_clicked = 456;
            pgr_gbl::g_ui_hub_attempts = 2;
            pgr_gbl::g_party_widget = reinterpret_cast<const void *>(static_cast<uintptr_t>(0x77));
            pgr_gbl::g_party_league_id = 99;
            pgr_gbl::g_party_paused = true;
            pgr_gbl::g_league_no_panels_streak = 2;
        }
        pgr_gbl::set_mode(pgr_gbl::Mode::OFF, 601);
        assert(pgr_gbl::mode() == pgr_gbl::Mode::OFF && pgr_gbl::session_token() == 0);
        assert(!pgr_gbl::match_active());
        assert(!pgr_gbl::g_match.active && !pgr_gbl::g_match.ended && pgr_gbl::g_match.started == 0);
        const pgr_gbl::Telemetry cleared = pgr_gbl::last_telemetry();
        assert(!cleared.valid && !cleared.combat_active && cleared.hp == 0 && cleared.active_dex == 0);
        assert(!pgr_gbl::g_last_telemetry.valid && pgr_gbl::g_last_telemetry.foe_charge_type[0] == 0);
        assert(pgr_gbl::g_matchup_last_log.empty());
        assert(pgr_gbl::g_ui_stage == "idle");
        for (int i = 0; i < pgr_gbl::kFoeObservedMax; ++i)
            assert(!pgr_gbl::g_foe_observed[i].used);
        // Prediction, observed-move, bait and EWMA caches reset on stop.
        assert(!pgr_gbl::g_match.predictor.initialized);
        assert(pgr_gbl::g_match.predictor.observed_fast_type == 0);
        assert(pgr_gbl::g_match.predictor.foe_charged_pool.observed_count() == 0);
        assert(pgr_gbl::g_match.predictor.foe_energy_bounds.max_e == 0.0);
        assert(pgr_gbl::g_match.predictor.bait_ratio(6) == 1.0);
        assert(pgr_gbl::g_match.predictor.species_prior(6) == 0.5);
        {
            std::lock_guard<std::mutex> lock(pgr_gbl::g_ui_mu);
            assert(pgr_gbl::g_ui_league_clicks == 0 && pgr_gbl::g_ui_league_clicked == 0);
            assert(pgr_gbl::g_ui_party_clicks == 0 && pgr_gbl::g_ui_party_clicked == 0);
            assert(pgr_gbl::g_ui_hub_attempts == 0);
            assert(pgr_gbl::g_party_widget == nullptr && pgr_gbl::g_party_league_id == 0);
            assert(!pgr_gbl::g_party_paused);
            assert(pgr_gbl::g_league_no_panels_streak == 0);
            assert(pgr_gbl::g_league_tab == pgr_gbl_league::LeagueTab::MASTER);
        }
        const std::string stopped = pgr_gbl::matchup_json();
        assert(stopped.find("\"valid\":0") != std::string::npos);
        assert(stopped.find("\"inBattle\":0") != std::string::npos);
        // Fresh Settings start with a new token must start completely clean.
        telemetry_valid = false;
        pgr_gbl::set_league_config("auto", 0, "", true);
        pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 602);
        assert(pgr_gbl::mode() == pgr_gbl::Mode::AUTO_WIN && pgr_gbl::session_token() == 602);
        assert(pgr_gbl::token_current(602) && !pgr_gbl::token_current(601));
        assert(!pgr_gbl::match_active() && !pgr_gbl::g_match.active);
        assert(!pgr_gbl::g_last_telemetry.valid && pgr_gbl::g_last_telemetry.active_dex == 0);
        assert(pgr_gbl::g_matchup_last_log.empty() && pgr_gbl::g_ui_stage == "idle");
        assert(pgr_gbl::g_league_tab == pgr_gbl_league::LeagueTab::AUTO);
        assert(!pgr_gbl::g_match.predictor.initialized);
        assert(pgr_gbl::g_match.predictor.species_prior(6) == 0.5);
        assert(pgr_gbl::g_match.predictor.bait_ratio(6) == 1.0);
        assert(!pgr_gbl::deliver_action(pgr_gbl::Action::TAP_FAST, 601));
        pgr_gbl::reset_for_test();
    }

    // --- gbl_predict.h: 18x18 chart, Bayesian pool, energy, Shield-EV, gating -------
    {
        using namespace pgr_gbl_predict;
        enum { T_NORMAL = 1, T_FIGHTING, T_FLYING, T_POISON, T_GROUND, T_ROCK, T_BUG,
               T_GHOST, T_STEEL, T_FIRE, T_WATER, T_GRASS, T_ELECTRIC, T_PSYCHIC,
               T_ICE, T_DRAGON, T_DARK, T_FAIRY };
        auto near = [](double a, double b) { return std::fabs(a - b) < 1e-6; };
        // Full 18x18 matrix: super effective, resisted, immunity/double resist and STAB.
        assert(near(type_multiplier(T_WATER, T_FIRE), 1.6));
        assert(near(type_multiplier(T_WATER, T_WATER), 0.625));
        assert(near(type_multiplier(T_WATER, T_DRAGON), 0.625));
        assert(near(type_multiplier(T_ICE, T_DRAGON), 1.6));
        assert(near(type_multiplier(T_ICE, T_WATER), 0.625));
        assert(is_immune_type(T_NORMAL, T_GHOST));
        assert(near(type_multiplier(T_NORMAL, T_GHOST), kImmuneMultiplier));
        assert(is_immune_type(T_GROUND, T_FLYING));
        assert(near(type_multiplier(T_ELECTRIC, T_GROUND), kImmuneMultiplier));
        assert(is_immune_type(T_DRAGON, T_FAIRY));
        assert(is_immune_type(T_PSYCHIC, T_DARK));
        const int dragon_flying[2] = {T_DRAGON, T_FLYING};
        assert(near(effectiveness(T_ICE, dragon_flying), 1.6 * 1.6));
        const int ghost_dark[2] = {T_GHOST, T_DARK};
        assert(near(effectiveness(T_NORMAL, ghost_dark), kImmuneMultiplier));
        const int repeated[2] = {T_FIRE, T_FIRE};
        assert(near(effectiveness(T_WATER, repeated), 1.6));
        const int water_repeated[2] = {T_WATER, T_WATER};
        assert(near(effectiveness(T_WATER, water_repeated), 0.625));
        const int water_flying[2] = {T_WATER, T_FLYING};
        assert(near(stab(T_WATER, water_flying), 1.2));
        assert(near(stab(T_ICE, water_flying), 1.0));

        // Bayesian move pool: prior stays immutable, observations update posterior and
        // impossible high-cost candidates are zeroed out.
        const int ptypes[3] = {T_WATER, T_WATER, T_ICE};
        const int ppower[3] = {90, 110, 100};
        const int pcost[3] = {40, 75, 60};
        MovePool pool;
        assert(pool.init(ptypes, ppower, pcost, 3, true, 2));
        assert(near(pool.moves[0].prior, 1.0 / 3.0));
        assert(pool.origin(0) == MoveOrigin::PRIOR);
        pool.observe_throw(T_WATER, 90, 40, 65.0);  // Hydro Pump (75) impossible at <=65
        assert(pool.moves[0].observed && pool.origin(0) == MoveOrigin::OBSERVED);
        assert(pool.moves[1].impossible && pool.moves[1].posterior == 0.0);
        assert(near(pool.moves[1].prior, 1.0 / 3.0));
        assert(pool.moves[0].posterior > pool.moves[2].posterior);
        assert(near(pool.moves[0].prior, 1.0 / 3.0));
        pool.observe_throw(T_ICE, 100, 60, 65.0);
        assert(pool.moves[2].observed && pool.probability(T_ICE) > 0.0);
        assert(pool.observed_count() == 2);
        assert(pool.impossible_count() == 1);
        MovePool fast_pool;
        const int ftypes[2] = {T_NORMAL, T_WATER};
        const int fpower[2] = {10, 12};
        const int fcost[2] = {0, 0};
        assert(fast_pool.init(ftypes, fpower, fcost, 2, false, 1));
        fast_pool.observe_fast(T_WATER, 12);
        assert(fast_pool.observed_count() == 1 && fast_pool.impossible_count() == 1);
        assert(fast_pool.probability(T_NORMAL) == 0.0 && fast_pool.probability(T_WATER) == 1.0);
        assert(near(fast_pool.moves[0].prior, 0.5));

        // Energy interval updates and desync widening on impossible throws.
        EnergyBounds bounds;
        bounds.min_e = 10.0;
        bounds.max_e = 20.0;
        bounds.point_e = 20.0;
        bounds.observe_throw(15.0);
        assert(bounds.desyncs == 0 && near(bounds.min_e, 0.0) && near(bounds.max_e, 5.0));
        assert(near(bounds.point_e, 5.0));
        bounds.reset();
        bounds.add_fast_ticks(2, 10.0);
        assert(near(bounds.min_e, 20.0) && near(bounds.max_e, 20.0) && near(bounds.point_e, 20.0));
        bounds.observe_throw(50.0);  // above max bound: widen and record desync
        assert(bounds.desyncs == 1 && bounds.widened);
        assert(bounds.max_e > bounds.min_e && bounds.max_e > 0.0);
        EnergyBounds low;
        low.add_fast_ticks(4, 10.0);  // 40..40
        low.observe_throw(10.0);      // below tracked minimum: widen down
        assert(low.desyncs == 1 && low.widened && low.min_e == 0.0);
        assert(near(low.max_e, 30.0));

        // Per-species bait/nuke ratio and Shield-EV: STAB, KO, bait ratio, shield horizon.
        BaitTracker bait;
        assert(bait.observe(131, 40, 35));
        assert(!bait.observe(131, 110, 60));
        assert(near(bait.ratio(131), 1.0));
        assert(bait.observe(131, 35, 35));
        assert(near(bait.ratio(131), 2.0));

        ShieldEvInput si;
        si.incoming_type = T_ICE;
        si.incoming_power = 90;
        si.incoming_energy = 60;
        si.attacker_types[0] = T_WATER;
        si.attacker_types[1] = T_ICE;
        si.defender_types[0] = T_GRASS;
        si.defender_types[1] = 0;
        si.attack = 200.0;
        si.defense = 150.0;
        si.hp = 100.0;
        si.max_hp = 100.0;
        si.shields = 1;
        si.foe_shields = 1;
        si.bait_ratio = 1.0;
        ShieldEvResult lethal = shield_ev(si);
        assert(lethal.lethal && lethal.use && lethal.ko_penalty == 1.0);
        assert(lethal.damage > 100.0);
        si.tanking = true;
        ShieldEvResult tanked = shield_ev(si);
        assert(!tanked.use && tanked.tank && tanked.use_ev == 0.0);
        si.tanking = false;
        si.foe_shields = 0;  // 0-shield endgame
        ShieldEvResult endgame = shield_ev(si);
        si.foe_shields = 2;
        si.shields = 2;
        si.early_pivot = true;
        ShieldEvResult early = shield_ev(si);
        assert(endgame.endgame && !early.endgame);
        assert(endgame.horizon_weight > early.horizon_weight);
        assert(endgame.use_ev > early.use_ev);
        si.shields = 1;
        si.foe_shields = 1;
        si.early_pivot = false;
        si.incoming_power = 40;
        si.incoming_energy = 35;
        si.bait_ratio = 0.0;
        ShieldEvResult bait_low = shield_ev(si);
        si.bait_ratio = 4.0;
        ShieldEvResult bait_high = shield_ev(si);
        assert(bait_low.bait_factor > bait_high.bait_factor);
        assert(bait_low.use_ev > bait_high.use_ev);
        si.shields = 0;
        ShieldEvResult no_shield = shield_ev(si);
        assert(!no_shield.use && no_shield.use_ev == 0.0);

        // EWMA species prior and net matchup delta (Lapras Water/Ice vs Grass/Electric).
        SpeciesEwma ewma;
        assert(near(ewma.prior(131), 0.5));
        assert(near(ewma.update(131, 1.0, 0.25), 0.625));
        assert(near(ewma.update(131, 0.0, 0.25), 0.46875));
        ewma.reset();
        assert(near(ewma.prior(131), 0.5));
        MatchupInput active_in;
        active_in.self_type[0] = T_GRASS;
        active_in.self_attack = 180.0;
        active_in.self_defense = 150.0;
        active_in.self_hp = 120.0;
        active_in.self_max_hp = 150.0;
        active_in.foe_type[0] = T_WATER;
        active_in.foe_type[1] = T_ICE;
        active_in.fast_type = T_GRASS;
        active_in.fast_power = 10;
        active_in.fast_energy = 8;
        active_in.fast_ms = 1000;
        active_in.charge_type[0] = T_GRASS;
        active_in.charge_power[0] = 90;
        active_in.charge_energy[0] = 60;
        active_in.charge_ms[0] = 2500;
        MatchupInput bench_in = active_in;
        bench_in.self_type[0] = T_ELECTRIC;
        bench_in.self_attack = 200.0;
        bench_in.fast_type = T_ELECTRIC;
        bench_in.fast_power = 12;
        bench_in.fast_energy = 10;
        bench_in.charge_type[0] = T_ELECTRIC;
        bench_in.charge_power[0] = 90;
        bench_in.charge_energy[0] = 55;
        bench_in.species_prior = 0.625;
        MatchupDelta md = net_matchup_delta(active_in, bench_in);
        assert(md.bench_score > md.active_score && md.delta > 0.0);
        assert(md.bench_score > 0.0 && md.active_score > 0.0);
        assert(md.species_prior_bonus > 0.0);
        active_in.foe_energy = 50.0;
        active_in.post_charge_zero_turn = true;
        bench_in.post_charge_zero_turn = true;
        md = net_matchup_delta(active_in, bench_in);
        assert(md.post_charge_window && md.nuke_threat == 1.0);

        // Fast-move phase / 0-turn post-charge window.
        const uint64_t tnow = 200000;
        PhaseInfo ph = fast_move_phase(tnow, tnow - 500, 1000);
        assert(ph.fast_move_phase && ph.post_charge_zero_turn);
        assert(near(ph.fast_phase_fraction, 0.5));
        ph = fast_move_phase(tnow, tnow - 2000, 1000);
        assert(!ph.fast_move_phase && !ph.post_charge_zero_turn);
        assert(post_charge_swap_window(tnow, tnow - 2500, 2000, 1000));
        assert(!post_charge_swap_window(tnow, tnow - 500, 2000, 1000));
        assert(!post_charge_swap_window(tnow, tnow - 4000, 2000, 1000));

        // Banked/force flags, observed telemetry latch and predictor caches.
        MatchPredictor pred;
        pred.observe_foe(131, 0, T_WATER, 12, 10,
                         (const int[2]){T_WATER, T_ICE}, (const int[2]){90, 100},
                         (const int[2]){50, 60}, true);
        assert(pred.initialized && pred.observed_fast_type == T_WATER);
        assert(pred.observed_charge_type[0] == T_WATER && pred.observed_charge_type[1] == T_ICE);
        assert(pred.foe_charged_pool.observed_count() == 2);
        assert(pred.bait_ratio(131) != 1.0);
        pred.observe_foe(131, 50, T_WATER, 12, 10,
                         (const int[2]){T_WATER, T_ICE}, (const int[2]){90, 100},
                         (const int[2]){50, 60}, true);
        assert(pred.foe_energy_bounds.max_e >= 50.0);
        pred.note_result(131, 1.0);
        assert(pred.species_prior(131) > 0.5);
        pred.reset();
        assert(!pred.initialized && pred.foe_energy_bounds.max_e == 0.0);
        assert(pred.species_prior(131) == 0.5 && pred.bait_ratio(131) == 1.0);

        // Static PvP priors + move_buffs: dex typing -> base -> generic, 0/0 inherits the
        // session typing, probabilities are floored/normalized at 1e-4 and buff bits map.
        MatchPredictor prior_pred;
        prior_pred.observe_foe(25, 0, 0, 0, 0, nullptr, nullptr, nullptr, true, 13, 0);
        assert(std::strcmp(prior_pred.prior_key(25), "dex:25[13/0]") == 0);
        assert(std::strcmp(prior_pred.prior_key(25, 0, 0), "dex:25[13/0]") == 0);
        assert(std::strcmp(prior_pred.prior_key(99999), "*") == 0);
        assert(prior_pred.move_prior(25, "THUNDERBOLT") > 0.19 &&
               prior_pred.move_prior(25, "THUNDERBOLT") < 0.20);
        assert(prior_pred.move_prior_count(25) == 5);
        assert(prior_pred.move_prior(25, "NOT_A_REAL_MOVE") == 0.0);
        PriorMoveProb prior_moves[kPriorMaxMoves];
        PriorLookup lookup;
        lookup.note_typing(13, 0);
        const int prior_n = lookup.distribution(25, 0, 0, prior_moves, kPriorMaxMoves);
        assert(prior_n == 5);
        double prior_sum = 0.0;
        for (int i = 0; i < prior_n; ++i) {
            assert(prior_moves[i].probability >= kPriorFloor - 1e-12);
            prior_sum += prior_moves[i].probability;
        }
        assert(std::fabs(prior_sum - 1.0) < 1e-9);
        assert(move_buff("ACID_SPRAY") != nullptr && move_buff("ACID_SPRAY")->target == 1 &&
               move_buff("ACID_SPRAY")->def_delta == -2);
        assert(move_buff_bits("ACID_SPRAY") == pgr_sbg::kMoveBuffDefDown);
        assert(move_buff_bits("POWER_UP_PUNCH") == pgr_sbg::kMoveBuffAtkUp);
        assert(move_buff_bits("TACKLE") == 0);
        assert(move_meta("AQUA_TAIL") != nullptr && move_meta("AQUA_TAIL")->energy_cost == 35.0);
        assert(prior_tie_break_bonus("AQUA_TAIL") != 0.0 &&
               prior_tie_break_bonus("AQUA_TAIL", true) == 0.0);

        // Cooldown gating: 45s voluntary cooldown blocks, post-charge and forced windows allow.
        using namespace pgr_gbl_switch;
        SwitchContext ctx;
        ctx.active_type[0] = T_GRASS;
        ctx.active_attack = 180; ctx.active_defense = 150;
        ctx.active_hp = 120; ctx.active_max_hp = 150; ctx.active_energy = 10;
        ctx.active_fast.type = T_GRASS; ctx.active_fast.power = 10;
        ctx.active_fast.energy = 8; ctx.active_fast.seconds = 1.0; ctx.active_fast.known = true;
        ctx.active_charged[0].type = T_GRASS; ctx.active_charged[0].power = 90;
        ctx.active_charged[0].energy = 60; ctx.active_charged[0].seconds = 2.5;
        ctx.active_charged[0].charged = true; ctx.active_charged[0].known = true;
        ctx.foe_type[0] = T_WATER; ctx.foe_type[1] = T_ICE;
        ctx.foe_attack = 200; ctx.foe_defense = 160; ctx.foe_hp = 140; ctx.foe_max_hp = 140;
        ctx.now_ms = 200000;
        BenchMon pbench[1];
        pbench[0].index = 1; pbench[0].hp = 140; pbench[0].max_hp = 150;
        pbench[0].type[0] = T_ELECTRIC; pbench[0].attack = 200; pbench[0].defense = 170;
        pbench[0].fast.type = T_ELECTRIC; pbench[0].fast.power = 12;
        pbench[0].fast.energy = 10; pbench[0].fast.seconds = 1.0; pbench[0].fast.known = true;
        pbench[0].known = true;
        Policy ppolicy;
        ctx.last_switch_ms = ctx.now_ms - 1000;  // 44s left of the 45s cooldown
        Decision blocked = decide(ctx, pbench, 1, ppolicy);
        assert(blocked.swap_index < 0 && blocked.cooldown_ms > 0);
        assert(std::strcmp(blocked.why, "cooldown_active") == 0);
        assert(std::strcmp(blocked.block_detail, "swap_cooldown") == 0);
        assert(blocked.net_delta > 0.0 && blocked.swap_score > 0.0);
        ctx.post_charge_zero_turn = true;
        Decision post = decide(ctx, pbench, 1, ppolicy);
        assert(post.swap_index == 0 && post.post_charge_window);
        assert(std::strcmp(post.why, "post-charge swap") == 0);
        ctx.post_charge_zero_turn = false;
        ctx.force_swap = true;
        Decision forced = decide(ctx, pbench, 1, ppolicy);
        assert(forced.swap_index == 0 && forced.force_swap);
        assert(std::strcmp(forced.why, "force swap") == 0);
        ctx.force_swap = false;
        ctx.last_switch_ms = 0;
        ctx.game_switch_timer_ms = 30000;
        Decision timer = decide(ctx, pbench, 1, ppolicy);
        assert(timer.swap_index < 0 && timer.cooldown_ms >= 30000);
        assert(std::strcmp(timer.why, "cooldown_active") == 0);
        assert(std::strcmp(timer.block_detail, "game_switch_timer") == 0);
        pgr_gbl::reset_for_test();
    }

    // --- Shield-EV: symmetry, bait shrinkage, should_shield_ev hard overrides, ready bonus --
    {
        using namespace pgr_gbl_predict;
        enum { T_WATER = 11, T_GRASS = 12, T_ELECTRIC = 13, T_ICE = 15 };
        auto near = [](double a, double b) { return std::fabs(a - b) < 1e-6; };
        // Shield-count symmetry: down shields raises the threshold for unobserved PRIOR moves.
        ShieldEvInput s;
        s.incoming_type = T_ICE;
        s.incoming_power = 80;
        s.incoming_energy = 45;
        s.attacker_types[0] = T_WATER; s.attacker_types[1] = T_ICE;
        s.defender_types[0] = T_GRASS; s.defender_types[1] = 0;
        s.attack = 170.0; s.defense = 150.0;
        s.hp = 150.0; s.max_hp = 150.0;
        s.shields = 1; s.foe_shields = 1; s.bait_ratio = 1.0; s.foe_move_prior = true;
        ShieldEvResult even = shield_ev(s);
        s.shields = 1; s.foe_shields = 3;
        ShieldEvResult down_prior = shield_ev(s);
        assert(down_prior.shield_delta == -2 && down_prior.symmetry_penalty > 0.0);
        assert(down_prior.keep_ev > even.keep_ev && down_prior.net_ev < even.net_ev);
        s.foe_move_prior = false;
        ShieldEvResult down_observed = shield_ev(s);
        assert(down_observed.symmetry_penalty < down_prior.symmetry_penalty);
        // Hard overrides remain authoritative in should_shield_ev.
        s.shields = 2; s.foe_shields = 0; s.incoming_power = 200; s.foe_move_prior = false;
        assert(shield_ev(s).use);
        assert(should_shield_ev(s));
        s.tanking = true;
        assert(!should_shield_ev(s));
        s.tanking = false; s.shields = 0;
        assert(!should_shield_ev(s));
        // Bait ratio is shrunk toward neutral before 2 throws and clamped to 0.15..0.85.
        BaitTracker bt;
        assert(bt.observe(6, 35, 35));
        assert(near(bt.ratio(6), 1.0));
        const double one_throw = bt.shrunk_ratio(6);
        assert(one_throw > 1.0 && one_throw < 3.0);
        for (int i = 0; i < 20; ++i) bt.observe(6, 35, 35);
        const double bait_heavy = bt.shrunk_ratio(6);
        assert(bait_heavy <= 0.85 / 0.15 + 1e-6 && bait_heavy > one_throw);
        BaitTracker bn;
        for (int i = 0; i < 20; ++i) bn.observe(9, 110, 60);
        const double nuke_heavy = bn.shrunk_ratio(9);
        assert(nuke_heavy >= 0.15 / 0.85 - 1e-6 && nuke_heavy < 1.0);
        // MatchPredictor exposes the shrunk ratio per species.
        MatchPredictor shrink_pred;
        assert(shrink_pred.bait_ratio(6) == 1.0);
        shrink_pred.bait.observe(6, 35, 35);
        assert(shrink_pred.bait_ratio(6) > 1.0 && shrink_pred.bait_ratio(6) < 3.0);
        // Monotonic post-charge deadline helper.
        const uint64_t t0 = 300000;
        const uint64_t until = post_charge_window_until(t0, 2000, 1000);
        assert(until == t0 + 3000);
        assert(post_charge_window_active(t0 + 2500, until));
        assert(!post_charge_window_active(t0 + 3000, until));
        assert(post_charge_window_until(0, 2000, 1000) == 0);
        // Net matchup delta includes HP ratio and charged-ready bonus.
        MatchupInput a;
        a.self_type[0] = T_GRASS; a.foe_type[0] = T_WATER;
        a.self_hp = 80.0; a.self_max_hp = 100.0;
        a.fast_type = T_GRASS; a.fast_power = 10; a.fast_energy = 8; a.fast_ms = 1000;
        a.charge_type[0] = T_GRASS; a.charge_power[0] = 90; a.charge_energy[0] = 60;
        a.charge_ms[0] = 2500;
        MatchupInput b = a;
        b.self_type[0] = T_ELECTRIC; b.self_hp = 100.0;
        b.fast_type = T_ELECTRIC; b.fast_power = 12; b.fast_energy = 10;
        b.charge_type[0] = T_ELECTRIC; b.charge_energy[0] = 55;
        MatchupDelta not_ready = net_matchup_delta(a, b);
        a.self_energy = 60;
        MatchupDelta ready = net_matchup_delta(a, b);
        assert(ready.charged_ready_bonus > 0.0 && ready.active_score > not_ready.active_score);
        assert(ready.hp_ratio > 0.79 && ready.hp_ratio < 0.81);
    }

    // --- Live Shield-EV path: use/tank/symmetry/hard overrides/no telemetry mutation -------
    {
        enum { T_WATER = 11, T_GRASS = 12, T_ICE = 15 };
        const int no_move[2] = {0, 0};
        const uint64_t now = 1000000;
        auto call = [&](pgr_gbl::MatchState &m, const pgr_gbl::Telemetry &t, bool want_win,
                        bool paused, bool &not_shield) {
            uint64_t cooldown = 0;
            std::string why, shield_why;
            pgr_gbl::Action a = pgr_gbl::choose_action(t, want_win, true, m, now, false, true,
                                                       cooldown, why, shield_why, paused);
            not_shield = a != pgr_gbl::Action::SHIELD_YES && a != pgr_gbl::Action::SHIELD_NO;
            return why;
        };
        // High-EV lethal ice nuke -> shield.
        pgr_gbl::Telemetry lethal_t{};
        lethal_t.valid = true; lethal_t.combat_active = true;
        lethal_t.incoming_charged_id = 55; lethal_t.shield_choice = -1;
        lethal_t.shields = 1; lethal_t.foe_shields = 1;
        lethal_t.hp = 40; lethal_t.max_hp = 100;
        lethal_t.active_type[0] = T_GRASS; lethal_t.active_defense = 150.0;
        lethal_t.foe_type[0] = T_WATER; lethal_t.foe_type[1] = T_ICE; lethal_t.foe_dex = 131;
        lethal_t.foe_charge_type[0] = T_ICE; lethal_t.foe_charge_power[0] = 90;
        lethal_t.foe_charge_energy[0] = 60;
        pgr_gbl::MatchState lethal_m;
        const int ice_types[2] = {T_ICE, 0};
        const int ice_power[2] = {90, 0};
        const int ice_energy[2] = {60, 0};
        lethal_m.predictor.observe_foe(131, 0, 0, 0, 0, ice_types, ice_power, ice_energy, true);
        bool not_shield = true;
        assert(call(lethal_m, lethal_t, true, false, not_shield) == "shield_ev_use" && !not_shield);
        assert(lethal_t.foe_charge_type[0] == T_ICE && lethal_t.foe_charge_type[1] == 0);
        // Low-EV bait-heavy water move -> tank (answer SHIELD_NO).
        pgr_gbl::Telemetry bait_t = lethal_t;
        bait_t.hp = 100; bait_t.max_hp = 100;
        bait_t.foe_charge_type[0] = T_WATER; bait_t.foe_charge_power[0] = 35;
        bait_t.foe_charge_energy[0] = 35;
        pgr_gbl::MatchState bait_m;
        const int water_types[2] = {T_WATER, 0};
        const int bait_power[2] = {35, 0};
        const int bait_energy[2] = {35, 0};
        bait_m.predictor.observe_foe(131, 0, 0, 0, 0, water_types, bait_power, bait_energy, true);
        assert(call(bait_m, bait_t, true, false, not_shield) == "shield_ev_tank" && !not_shield);
        // Shield-count symmetry on an unobserved PRIOR move: even shields shield, down shields tank.
        pgr_gbl::Telemetry sym_t{};
        sym_t.valid = true; sym_t.combat_active = true;
        sym_t.incoming_charged_id = 55; sym_t.shield_choice = -1;
        sym_t.shields = 1; sym_t.foe_shields = 1;
        sym_t.hp = 150; sym_t.max_hp = 150;
        sym_t.active_type[0] = T_GRASS; sym_t.active_defense = 150.0;
        sym_t.foe_type[0] = T_ICE; sym_t.foe_dex = 131;
        pgr_gbl::MatchState sym_m;
        sym_m.predictor.observe_foe(131, 0, 0, 0, 0, no_move, no_move, no_move, true);
        assert(call(sym_m, sym_t, true, false, not_shield) == "shield_ev_use" && !not_shield);
        sym_t.foe_shields = 3;
        assert(call(sym_m, sym_t, true, false, not_shield) == "shield_ev_tank" && !not_shield);
        // Hard overrides stay authoritative: AUTO_LOSS/tanking quits, pause never shields,
        // and zero shields never shields even with the lethal EV input.
        pgr_gbl::MatchState tank_m = lethal_m;
        tank_m.started = now - 1000;
        const std::string tank_why = call(tank_m, lethal_t, false, false, not_shield);
        assert(not_shield && tank_why != "shield_ev_use");
        pgr_gbl::MatchState pause_m = lethal_m;
        (void)call(pause_m, lethal_t, true, true, not_shield);
        assert(not_shield);
        pgr_gbl::Telemetry zero_t = lethal_t;
        zero_t.shields = 0;
        (void)call(lethal_m, zero_t, true, false, not_shield);
        assert(not_shield);
        // Live tick path: lethal AUTO_WIN shields, bait tanks, AUTO_LOSS never shields.
        auto live_shield_tick = [&](pgr_gbl::Mode mode, uint64_t token, int hp, int charge_type,
                                    int power, int energy, int incoming) {
            pgr_gbl::reset_for_test();
            pgr_gbl::set_action_callback(&on_action, nullptr);
            fake_host_stopping = false;
            telemetry_valid = true;
            telemetry = PgrGblTelemetry{};
            telemetry.version = 1; telemetry.size = sizeof(PgrGblTelemetry);
            telemetry.valid = 1; telemetry.combat_active = 1;
            telemetry.hp = hp; telemetry.max_hp = 100; telemetry.energy = 0;
            telemetry.shields = 1; telemetry.foe_shields = 1;
            telemetry.active_dex = 3; telemetry.active_type[0] = T_GRASS;
            telemetry.active_defense = 150.0;
            telemetry.foe_dex = 131; telemetry.foe_type[0] = T_WATER;
            telemetry.foe_type[1] = T_ICE;
            telemetry.foe_charge_type[0] = charge_type;
            telemetry.foe_charge_power[0] = power;
            telemetry.foe_charge_energy[0] = energy;
            telemetry.incoming_charged_id = incoming; telemetry.shield_choice = -1;
            telemetry.charge_choice = -1; telemetry.bench_count = 0;
            pgr_gbl::set_mode(mode, token);
            callback_count = 0; last_action = pgr_gbl::Action::NONE;
            pgr_gbl::tick(1, nullptr);
            telemetry_valid = false;
        };
        live_shield_tick(pgr_gbl::Mode::AUTO_WIN, 701, 40, T_ICE, 90, 60, 55);
        assert(callback_count == 1 && last_action == pgr_gbl::Action::SHIELD_YES);
        live_shield_tick(pgr_gbl::Mode::AUTO_WIN, 702, 100, T_WATER, 35, 35, 56);
        assert(callback_count == 1 && last_action == pgr_gbl::Action::SHIELD_NO);
        live_shield_tick(pgr_gbl::Mode::AUTO_LOSS, 703, 40, T_ICE, 90, 60, 57);
        assert(last_action != pgr_gbl::Action::SHIELD_YES &&
               last_action != pgr_gbl::Action::SHIELD_NO);
        pgr_gbl::reset_for_test();
    }

    // --- Switch policy: net delta, availability/quarantine, deadline, no ctx mutation ------
    {
        using namespace pgr_gbl_switch;
        enum { T_WATER = 11, T_GRASS = 12, T_ELECTRIC = 13, T_ICE = 15 };
        SwitchContext ctx;
        ctx.active_type[0] = T_GRASS;
        ctx.active_attack = 180.0; ctx.active_defense = 150.0;
        ctx.active_hp = 120; ctx.active_max_hp = 150; ctx.active_energy = 10;
        ctx.active_fast.type = T_GRASS; ctx.active_fast.power = 10;
        ctx.active_fast.energy = 8; ctx.active_fast.seconds = 1.0; ctx.active_fast.known = true;
        ctx.active_charged[0].type = T_GRASS; ctx.active_charged[0].power = 90;
        ctx.active_charged[0].energy = 60; ctx.active_charged[0].seconds = 2.5;
        ctx.active_charged[0].charged = true; ctx.active_charged[0].known = true;
        ctx.foe_type[0] = T_WATER; ctx.foe_type[1] = T_ICE;
        ctx.foe_attack = 200.0; ctx.foe_defense = 160.0;
        ctx.foe_hp = 140; ctx.foe_max_hp = 140;
        ctx.now_ms = 500000;
        BenchMon bench[1];
        bench[0].index = 1; bench[0].hp = 140; bench[0].max_hp = 150;
        bench[0].type[0] = T_ELECTRIC; bench[0].attack = 200.0; bench[0].defense = 170.0;
        bench[0].fast.type = T_ELECTRIC; bench[0].fast.power = 12; bench[0].fast.energy = 10;
        bench[0].fast.seconds = 1.0; bench[0].fast.known = true;
        bench[0].charged[0].type = T_ELECTRIC; bench[0].charged[0].power = 90;
        bench[0].charged[0].energy = 55; bench[0].charged[0].seconds = 2.4;
        bench[0].charged[0].charged = true; bench[0].charged[0].known = true;
        bench[0].known = true;
        Policy policy;
        Decision d = decide(ctx, bench, 1, policy);
        assert(d.swap_index == 0 && d.best_index == 0 && d.best_party_index == 1);
        assert(d.net_delta > 0.0 && d.swap_score > d.active_score);
        assert(d.voluntary_swap && !d.force_swap && !d.banked_switch);
        // Prior/predicted values never mutate the foe move context.
        assert(ctx.foe_type[0] == T_WATER && ctx.foe_type[1] == T_ICE);
        assert(!ctx.foe_charged[0].known && !ctx.foe_charged[1].known);
        // switchTimerMs > 0 strictly blocks voluntary swaps.
        ctx.game_switch_timer_ms = 30000;
        d = decide(ctx, bench, 1, policy);
        assert(d.swap_index < 0 && d.cooldown_ms >= 30000 &&
               std::strcmp(d.why, "cooldown_active") == 0 &&
               std::strcmp(d.block_detail, "game_switch_timer") == 0);
        ctx.game_switch_timer_ms = 0;
        // Voluntary swap unavailable blocks.
        ctx.voluntary_swap_available = false;
        assert(!has_voluntary_swap_available(ctx));
        d = decide(ctx, bench, 1, policy);
        assert(d.swap_index < 0 && std::strcmp(d.why, "voluntary_swap_unavailable") == 0);
        ctx.voluntary_swap_available = true;
        // 45s cooldown blocks; active post-charge deadline allows; expired deadline blocks.
        ctx.last_switch_ms = ctx.now_ms - 1000;
        d = decide(ctx, bench, 1, policy);
        assert(d.swap_index < 0 && d.cooldown_ms > 0 && std::strcmp(d.why, "cooldown_active") == 0);
        ctx.post_charge_window_until_ms = ctx.now_ms + 100;
        d = decide(ctx, bench, 1, policy);
        assert(d.swap_index == 0 && d.post_charge_window && std::strcmp(d.why, "post-charge swap") == 0);
        ctx.now_ms += 500;
        d = decide(ctx, bench, 1, policy);
        assert(d.swap_index < 0 && d.cooldown_ms > 0);
        ctx.now_ms = 500000;
        // Forced-KO window bypasses cooldown and unavailable voluntary swap gate.
        ctx.last_switch_ms = ctx.now_ms - 1000;
        ctx.voluntary_swap_available = false;
        ctx.active_hp = 0;
        d = decide(ctx, bench, 1, policy);
        assert(d.swap_index == 0 && d.force_swap && !d.voluntary_swap &&
               std::strcmp(d.why, "fainted") == 0);
        ctx.active_hp = 120;
        ctx.voluntary_swap_available = true;
        ctx.last_switch_ms = 0;
        // vnext-gui-missing / CombatStateV2 quarantine blocks speculative swaps unless OBSERVED.
        ctx.vnext_gui_missing = true;
        d = decide(ctx, bench, 1, policy);
        assert(d.swap_index < 0 && std::strcmp(d.why, "vnext-gui-missing") == 0);
        ctx.vnext_gui_missing = false;
        ctx.combat_state_v2_available = false;
        d = decide(ctx, bench, 1, policy);
        assert(d.swap_index < 0 && std::strcmp(d.why, "vnext-gui-missing") == 0);
        ctx.observed_move_active = true;
        d = decide(ctx, bench, 1, policy);
        assert(d.swap_index == 0);
        ctx.combat_state_v2_available = true;
        ctx.observed_move_active = false;
        // Outgoing-only stat-stage cleanup: incoming slot's banked stage state survives.
        pgr_gbl::MatchState m;
        m.active_slot = 0;
        m.atk_stage[0] = 2; m.def_stage[0] = -1;
        m.atk_stage[1] = 1; m.def_stage[1] = 2;
        pgr_gbl::reset_outgoing_stat_stages_locked(m, 0, 1);
        assert(m.atk_stage[0] == 0 && m.def_stage[0] == 0);
        assert(m.atk_stage[1] == 1 && m.def_stage[1] == 2);
        m.atk_stage[2] = 3; m.def_stage[2] = -2;
        pgr_gbl::reset_outgoing_stat_stages_locked(m, 2, 2);
        assert(m.atk_stage[2] == 3 && m.def_stage[2] == -2);
        pgr_gbl::reset_outgoing_stat_stages_locked(m, -1, 1);
        pgr_gbl::reset_outgoing_stat_stages_locked(m, 99, 1);
    }

    // --- Live switch path: deadine window, forced-KO, banked, timer and quarantine ---------
    {
        enum { T_WATER = 11, T_GRASS = 12, T_ELECTRIC = 13, T_ICE = 15 };
        auto setup_switch_telemetry = [&](bool foe_moves_known) {
            pgr_gbl::reset_for_test();
            pgr_gbl::set_action_callback(&on_action, nullptr);
            fake_host_stopping = false;
            telemetry_valid = true;
            telemetry = PgrGblTelemetry{};
            telemetry.version = 1;
            telemetry.size = sizeof(PgrGblTelemetry);
            telemetry.valid = 1;
            telemetry.combat_active = 1;
            telemetry.hp = 120; telemetry.max_hp = 150; telemetry.energy = 10;
            telemetry.shields = 1; telemetry.foe_shields = 1;
            telemetry.active_dex = 3; telemetry.active_type[0] = T_GRASS;
            telemetry.active_attack = 180.0; telemetry.active_defense = 150.0;
            telemetry.active_fast_type = T_GRASS; telemetry.active_fast_power = 10;
            telemetry.active_fast_energy = 8; telemetry.active_fast_ms = 1000;
            telemetry.active_charge_type[0] = T_GRASS; telemetry.active_charge_power[0] = 90;
            telemetry.active_charge_energy[0] = 60; telemetry.active_charge_ms[0] = 2500;
            telemetry.foe_dex = 131;
            telemetry.foe_type[0] = T_WATER; telemetry.foe_type[1] = T_ICE;
            telemetry.foe_hp = 140; telemetry.foe_max_hp = 140; telemetry.foe_energy = 0;
            if (foe_moves_known) {
                telemetry.foe_fast_type = T_WATER; telemetry.foe_fast_power = 12;
                telemetry.foe_fast_energy = 10;
                telemetry.foe_charge_type[0] = T_WATER; telemetry.foe_charge_power[0] = 90;
                telemetry.foe_charge_energy[0] = 50;
            }
            telemetry.charge_choice = -1; telemetry.shield_choice = -1;
            telemetry.bench_count = 1;
            telemetry.bench_index[0] = 1; telemetry.bench_id[0] = 777;
            telemetry.bench_hp[0] = 140; telemetry.bench_max_hp[0] = 150;
            telemetry.bench_type[0][0] = T_ELECTRIC; telemetry.bench_type[0][1] = 0;
            telemetry.bench_attack[0] = 200.0; telemetry.bench_defense[0] = 170.0;
            telemetry.bench_fast_type[0] = T_ELECTRIC; telemetry.bench_fast_power[0] = 12;
            telemetry.bench_fast_energy[0] = 10; telemetry.bench_fast_ms[0] = 1000;
            telemetry.bench_charge_type[0] = T_ELECTRIC; telemetry.bench_charge_power[0] = 90;
            telemetry.bench_charge_energy[0] = 55; telemetry.bench_charge_ms[0] = 2400;
        };
        // switchTimerMs == 0 and voluntary swap available: predictor net delta queues swap.
        setup_switch_telemetry(true);
        pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 801);
        callback_count = 0; last_action = pgr_gbl::Action::NONE;
        pgr_gbl::tick(1, nullptr);
        assert(pgr_gbl::match_active());
        assert(pgr_gbl::g_match.swap_pending && pgr_gbl::g_match.swap_target == 777);
        // switchTimerMs > 0 blocks the voluntary swap and banks it instead.
        setup_switch_telemetry(true);
        telemetry.switch_timer_ms = 30000;
        pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 802);
        callback_count = 0; last_action = pgr_gbl::Action::NONE;
        pgr_gbl::tick(1, nullptr);
        assert(!pgr_gbl::g_match.swap_pending && last_action != pgr_gbl::Action::SWAP);
        assert(pgr_gbl::g_match.banked_swap && pgr_gbl::g_match.banked_target == 777);
        // Voluntary swap unavailable (swap-fail backoff) blocks.
        setup_switch_telemetry(true);
        telemetry.bench_count = 0;
        pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 803);
        pgr_gbl::tick(1, nullptr);
        assert(pgr_gbl::match_active());
        sleep_ms(110);
        telemetry.bench_count = 1;
        {
            std::lock_guard<std::mutex> lock(pgr_gbl::g_mu);
            pgr_gbl::g_match.swap_fail_until = pgr_gbl::clock_ms() + 4000;
        }
        callback_count = 0; last_action = pgr_gbl::Action::NONE;
        pgr_gbl::tick(1, nullptr);
        assert(!pgr_gbl::g_match.swap_pending && last_action != pgr_gbl::Action::SWAP);
        // Active post-charge deadline allows a swap during the 45s cooldown.
        setup_switch_telemetry(true);
        telemetry.bench_count = 0;
        pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 804);
        pgr_gbl::tick(1, nullptr);
        sleep_ms(110);
        telemetry.bench_count = 1;
        const uint64_t tdeadline = pgr_gbl::clock_ms();
        {
            std::lock_guard<std::mutex> lock(pgr_gbl::g_mu);
            pgr_gbl::g_match.last_switch = tdeadline - 1000;
            pgr_gbl::g_match.last_charge = 0;
            pgr_gbl::g_match.post_charge_window_until = tdeadline + 400;
            pgr_gbl::g_match.swap_pending = false;
            pgr_gbl::g_match.swap_next = 0;
            pgr_gbl::g_match.swap_fail_until = 0;
            pgr_gbl::g_match.banked_swap = false;
        }
        pgr_gbl::tick(1, nullptr);
        assert(pgr_gbl::g_match.swap_pending && pgr_gbl::g_match.swap_target == 777);
        // Once the deadline expires the cooldown gate blocks again.
        sleep_ms(110);
        const uint64_t texpired = pgr_gbl::clock_ms();
        {
            std::lock_guard<std::mutex> lock(pgr_gbl::g_mu);
            pgr_gbl::g_match.last_switch = texpired - 1000;
            pgr_gbl::g_match.last_charge = 0;
            pgr_gbl::g_match.post_charge_window_until = texpired - 10;
            pgr_gbl::g_match.swap_pending = false;
            pgr_gbl::g_match.swap_next = 0;
            pgr_gbl::g_match.swap_fail_until = 0;
            pgr_gbl::g_match.banked_swap = false;
        }
        callback_count = 0; last_action = pgr_gbl::Action::NONE;
        pgr_gbl::tick(1, nullptr);
        assert(!pgr_gbl::g_match.swap_pending && last_action != pgr_gbl::Action::SWAP);
        // Forced-KO window bypasses the active 45s cooldown.
        sleep_ms(110);
        telemetry.hp = 0;
        const uint64_t tforced = pgr_gbl::clock_ms();
        {
            std::lock_guard<std::mutex> lock(pgr_gbl::g_mu);
            pgr_gbl::g_match.last_switch = tforced - 1000;
            pgr_gbl::g_match.last_charge = 0;
            pgr_gbl::g_match.post_charge_window_until = 0;
            pgr_gbl::g_match.swap_pending = false;
            pgr_gbl::g_match.swap_next = 0;
            pgr_gbl::g_match.swap_fail_until = 0;
            pgr_gbl::g_match.banked_swap = false;
        }
        pgr_gbl::tick(1, nullptr);
        assert(pgr_gbl::g_match.swap_pending && pgr_gbl::g_match.swap_target == 777);
        // vnext-gui-missing / CombatStateV2 quarantine blocks speculative swaps until an
        // OBSERVED foe move is latched from live telemetry.
        setup_switch_telemetry(false);
        telemetry.bench_count = 0;
        pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 805);
        pgr_gbl::tick(1, nullptr);
        sleep_ms(110);
        telemetry.bench_count = 1;
        pgr_gbl::g_vnext_gui_missing.store(true, std::memory_order_release);
        pgr_gbl::g_combat_state_v2_available.store(false, std::memory_order_release);
        {
            std::lock_guard<std::mutex> lock(pgr_gbl::g_mu);
            pgr_gbl::g_match.last_switch = 0;
            pgr_gbl::g_match.swap_pending = false;
            pgr_gbl::g_match.swap_next = 0;
            pgr_gbl::g_match.swap_fail_until = 0;
            pgr_gbl::g_match.banked_swap = false;
        }
        callback_count = 0; last_action = pgr_gbl::Action::NONE;
        pgr_gbl::tick(1, nullptr);
        assert(!pgr_gbl::g_match.swap_pending && last_action != pgr_gbl::Action::SWAP);
        sleep_ms(110);
        telemetry.foe_fast_type = T_WATER; telemetry.foe_fast_power = 12;
        telemetry.foe_fast_energy = 10;
        telemetry.foe_charge_type[0] = T_WATER; telemetry.foe_charge_power[0] = 90;
        telemetry.foe_charge_energy[0] = 50;
        callback_count = 0; last_action = pgr_gbl::Action::NONE;
        pgr_gbl::tick(1, nullptr);
        assert(pgr_gbl::g_match.swap_pending && pgr_gbl::g_match.swap_target == 777);
        pgr_gbl::g_vnext_gui_missing.store(false, std::memory_order_release);
        pgr_gbl::g_combat_state_v2_available.store(true, std::memory_order_release);
        telemetry_valid = false;
        pgr_gbl::reset_for_test();
    }

    // --- Post-charge swap commit verification, banked retry and cooldown desync -----------
    {
        enum { T_WATER = 11, T_GRASS = 12, T_ELECTRIC = 13, T_ICE = 15 };
        pgr_gbl::MatchState m{};
        m.active = true;
        m.active_slot = 0;
        m.atk_stage[0] = 2; m.def_stage[0] = -1;
        m.atk_stage[1] = 1; m.def_stage[1] = 2;
        m.last_active_dex = 3;
        m.last_switch = 50000;  // stale local cooldown
        m.last_charge = 90000;
        m.post_charge_window_until = 105000;
        m.banked_swap = true; m.banked_slot = 1; m.banked_target = 777; m.banked_since = 98000;
        m.swap_verify = true; m.swap_verify_voluntary = true; m.swap_verify_target = 777;
        m.swap_verify_slot = 1; m.swap_verify_since = 99000; m.swap_verify_next = 99350;
        m.swap_verify_attempts = 1; m.swap_verify_prev_dex = 3;
        pgr_gbl::Telemetry t{};
        t.valid = true; t.active_dex = 3; t.hp = 120; t.max_hp = 150;
        t.switch_timer_ms = 9200;
        bool committed = false;
        pgr_gbl::reconcile_swap_state_locked(m, t, 100000, committed);
        assert(!committed && m.swap_verify && m.banked_swap && m.banked_slot == 1);
        // Authoritative game timer replaced the stale local 45s lock.
        assert(m.last_switch == 100000 - (pgr_gbl::kSwitchCooldownMs - 9200));
        assert(m.game_timer_seen);
        // Active Pokemon changed -> commit: clear banked/window, arm cooldown, reset outgoing only.
        t.active_dex = 6;
        t.switch_timer_ms = 0;
        pgr_gbl::reconcile_swap_state_locked(m, t, 100200, committed);
        assert(committed && !m.swap_verify && !m.banked_swap && m.active_slot == 1);
        assert(m.last_switch == 100200);
        assert(m.atk_stage[0] == 0 && m.def_stage[0] == 0);
        assert(m.atk_stage[1] == 1 && m.def_stage[1] == 2);
        assert(m.post_charge_window_until == 0);
        // Bounded verification: attempts exhausted without active change stops retrying,
        // backs off, and keeps banked for the next legal window (TTL still bounds it).
        pgr_gbl::MatchState b{};
        b.active = true; b.active_slot = 0; b.last_active_dex = 3;
        b.banked_swap = true; b.banked_slot = 1; b.banked_target = 777; b.banked_since = 90000;
        b.swap_verify = true; b.swap_verify_voluntary = true; b.swap_verify_target = 777;
        b.swap_verify_slot = 1; b.swap_verify_since = 90000; b.swap_verify_attempts = 3;
        b.swap_verify_prev_dex = 3;
        pgr_gbl::Telemetry still{};
        still.valid = true; still.active_dex = 3; still.switch_timer_ms = 0;
        pgr_gbl::reconcile_swap_state_locked(b, still, 100000, committed);
        assert(!committed && !b.swap_verify && b.swap_fail_until > 100000);
        assert(b.banked_swap && b.banked_target == 777);
        // KO/forced active change with no verified swap clears stale local timers.
        pgr_gbl::MatchState ko{};
        ko.active = true; ko.last_active_dex = 3;
        ko.last_switch = 99000; ko.post_charge_window_until = 120000;
        ko.last_charge = 99500; ko.charge_ms = 99500; ko.charge_check = true;
        ko.game_timer_seen = true;
        still.active_dex = 6; still.switch_timer_ms = 0;
        pgr_gbl::reconcile_swap_state_locked(ko, still, 100000, committed);
        assert(!committed && ko.last_switch == 0 && !ko.game_timer_seen);
        assert(ko.post_charge_window_until == 0 && ko.last_charge == 0 &&
               ko.charge_ms == 0 && !ko.charge_check);
        // Game timer reaching 0 clears the synced local lock.
        ko.last_switch = 64200; ko.game_timer_seen = true;
        pgr_gbl::reconcile_swap_state_locked(ko, still, 100000, committed);
        assert(ko.last_switch == 0 && !ko.game_timer_seen);

        // decide(): authoritative switchTimerMs overrides a stale local 45s lock; KO cooldown=0.
        using namespace pgr_gbl_switch;
        SwitchContext ctx;
        ctx.active_type[0] = T_GRASS;
        ctx.active_attack = 180; ctx.active_defense = 150;
        ctx.active_hp = 120; ctx.active_max_hp = 150; ctx.active_energy = 10;
        ctx.active_fast.type = T_GRASS; ctx.active_fast.power = 10;
        ctx.active_fast.energy = 8; ctx.active_fast.seconds = 1.0; ctx.active_fast.known = true;
        ctx.foe_type[0] = T_WATER; ctx.foe_type[1] = T_ICE;
        ctx.foe_attack = 200; ctx.foe_defense = 160; ctx.foe_hp = 140; ctx.foe_max_hp = 140;
        ctx.now_ms = 500000;
        BenchMon bench[1];
        bench[0].index = 1; bench[0].hp = 140; bench[0].max_hp = 150;
        bench[0].type[0] = T_ELECTRIC; bench[0].attack = 200; bench[0].defense = 170;
        bench[0].fast.type = T_ELECTRIC; bench[0].fast.power = 12;
        bench[0].fast.energy = 10; bench[0].fast.seconds = 1.0; bench[0].fast.known = true;
        bench[0].known = true;
        Policy policy;
        ctx.last_switch_ms = ctx.now_ms - 1000;  // stale local 44s lock
        ctx.game_switch_timer_ms = 9219;
        Decision timed = decide(ctx, bench, 1, policy);
        assert(timed.swap_index < 0 && timed.cooldown_ms == 9219);
        assert(std::strcmp(timed.why, "cooldown_active") == 0);
        assert(std::strcmp(timed.block_detail, "game_switch_timer") == 0);
        ctx.last_switch_ms = ctx.now_ms - 1000;
        ctx.game_switch_timer_ms = 0;
        ctx.active_hp = 0;
        Decision ko_dec = decide(ctx, bench, 1, policy);
        assert(ko_dec.force_swap && ko_dec.cooldown_ms == 0 && ko_dec.swap_index == 0);
        ctx.active_hp = 120;
        ctx.last_switch_ms = 0;
        ctx.gesture_disabled = true;
        // The fast-attack gesture lock must NOT block voluntary swaps when the turn,
        // cooldown, bench and matchup gates all pass.
        assert(has_voluntary_swap_available(ctx));
        Decision gated = decide(ctx, bench, 1, policy);
        assert(gated.swap_index >= 0 && gated.voluntary_swap &&
               std::strcmp(gated.why, "better matchup") == 0);
        // switchTimerMs=0: the local 2 s charge animation lock must not block the swap.
        ctx.last_charge_ms = ctx.now_ms - 300;
        assert(decide(ctx, bench, 1, policy).swap_index >= 0);
        // With a live game switch timer the animation lock still dominates and labels why.
        ctx.game_switch_timer_ms = 1000;  // 1700 ms animation lock > 1000 ms timer
        Decision anim_blocked = decide(ctx, bench, 1, policy);
        assert(anim_blocked.swap_index < 0 && anim_blocked.cooldown_ms > 0 &&
               std::strcmp(anim_blocked.why, "cooldown_active") == 0 &&
               std::strcmp(anim_blocked.block_detail, "switch_timer_lock") == 0);
        ctx.game_switch_timer_ms = 0;
        ctx.last_charge_ms = 0;
        // Explicit turn / UI / cinematic block reasons.
        ctx.gesture_disabled = false;
        ctx.swap_available_turn = 5;
        ctx.current_turn = 4;
        Decision turn_locked = decide(ctx, bench, 1, policy);
        assert(turn_locked.swap_index < 0 && std::strcmp(turn_locked.why, "swap_turn_locked") == 0);
        ctx.current_turn = 5;
        assert(decide(ctx, bench, 1, policy).swap_index >= 0);
        ctx.swap_available_turn = 0;
        ctx.current_turn = 0;
        ctx.ui_input_blocked = true;
        Decision ui_blocked = decide(ctx, bench, 1, policy);
        assert(ui_blocked.swap_index < 0 && std::strcmp(ui_blocked.why, "ui_input_blocked") == 0);
        ctx.ui_input_blocked = false;
        ctx.cinematic_watermark = true;
        Decision cinematic = decide(ctx, bench, 1, policy);
        assert(cinematic.swap_index < 0 &&
               std::strcmp(cinematic.why, "cinematic_watermark") == 0);
        ctx.cinematic_watermark = false;
        Decision no_bench = decide(ctx, bench, 0, policy);
        assert(no_bench.swap_index < 0 && std::strcmp(no_bench.why, "no_bench") == 0);
        // Delta below threshold emits its own block reason.
        Policy strict = policy;
        strict.min_delta = 100.0;
        Decision small_delta = decide(ctx, bench, 1, strict);
        assert(small_delta.swap_index < 0 &&
               std::strcmp(small_delta.why, "delta_below_threshold") == 0);
        // Catch swap: incoming Flying nuke resisted by the Electric bench but not by the
        // active Grass type, while the bench is still the better matchup.
        ctx.foe_charged[0].type = 3;  // Flying
        ctx.foe_charged[0].power = 120;
        ctx.foe_charged[0].energy = 55;
        ctx.foe_charged[0].seconds = 2.0;
        ctx.foe_charged[0].known = true;
        ctx.foe_charged[0].charged = true;
        ctx.foe_energy = 60;
        Decision catch_sw = decide(ctx, bench, 1, policy);
        assert(catch_sw.swap_index == 0 && catch_sw.swap_kind == SwapKind::Catch &&
               std::strcmp(catch_sw.why, "catch swap") == 0);
        // Sacrificial swap: low HP active with no incoming nuke classification.
        ctx.foe_charged[0].known = false;
        ctx.foe_charged[0].charged = false;
        ctx.foe_energy = 0;
        ctx.active_hp = 20;
        Decision sac_sw = decide(ctx, bench, 1, policy);
        assert(sac_sw.swap_index == 0 && sac_sw.swap_kind == SwapKind::Sacrificial);
        ctx.active_hp = 120;

        // Live tick: post-charge swap queued during an authoritative switch timer;
        // banked stays 1 while dispatch is pending and after the bounded pending timeout.
        pgr_gbl::reset_for_test();
        pgr_gbl::set_action_callback(&on_action, nullptr);
        fake_host_stopping = false;
        telemetry_valid = true;
        telemetry = PgrGblTelemetry{};
        telemetry.version = 1; telemetry.size = sizeof(PgrGblTelemetry);
        telemetry.valid = 1; telemetry.combat_active = 1;
        telemetry.hp = 120; telemetry.max_hp = 150; telemetry.energy = 10;
        telemetry.shields = 1; telemetry.foe_shields = 1;
        telemetry.active_dex = 3; telemetry.active_type[0] = T_GRASS;
        telemetry.active_attack = 180.0; telemetry.active_defense = 150.0;
        telemetry.active_fast_type = T_GRASS; telemetry.active_fast_power = 10;
        telemetry.active_fast_energy = 8; telemetry.active_fast_ms = 1000;
        telemetry.foe_dex = 131; telemetry.foe_type[0] = T_WATER; telemetry.foe_type[1] = T_ICE;
        telemetry.foe_hp = 140; telemetry.foe_max_hp = 140;
        telemetry.foe_fast_type = T_WATER; telemetry.foe_fast_power = 12;
        telemetry.foe_fast_energy = 10;
        telemetry.foe_charge_type[0] = T_WATER; telemetry.foe_charge_power[0] = 90;
        telemetry.foe_charge_energy[0] = 50;
        telemetry.charge_choice = -1; telemetry.shield_choice = -1;
        telemetry.bench_count = 0;
        telemetry.switch_timer_ms = 9219;
        pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 901);
        callback_count = 0; last_action = pgr_gbl::Action::NONE;
        pgr_gbl::tick(1, nullptr);  // start match
        assert(pgr_gbl::match_active());
        sleep_ms(110);
        telemetry.bench_count = 1;
        telemetry.bench_index[0] = 1; telemetry.bench_id[0] = 777;
        telemetry.bench_hp[0] = 140; telemetry.bench_max_hp[0] = 150;
        telemetry.bench_type[0][0] = T_ELECTRIC;
        telemetry.bench_attack[0] = 200.0; telemetry.bench_defense[0] = 170.0;
        telemetry.bench_fast_type[0] = T_ELECTRIC; telemetry.bench_fast_power[0] = 12;
        telemetry.bench_fast_energy[0] = 10; telemetry.bench_fast_ms[0] = 1000;
        telemetry.bench_charge_type[0] = T_ELECTRIC; telemetry.bench_charge_power[0] = 90;
        telemetry.bench_charge_energy[0] = 55; telemetry.bench_charge_ms[0] = 2400;
        const uint64_t qnow = pgr_gbl::clock_ms();
        {
            std::lock_guard<std::mutex> lock(pgr_gbl::g_mu);
            pgr_gbl::g_match.last_charge = qnow - pgr_gbl::kChargeSwitchLockMs - 500;
            pgr_gbl::g_match.post_charge_window_until = qnow + 1600;
        }
        pgr_gbl::tick(1, nullptr);
        assert(pgr_gbl::g_match.swap_pending && pgr_gbl::g_match.swap_target == 777);
        assert(pgr_gbl::g_match.banked_swap && pgr_gbl::g_match.banked_target == 777);
        // Pending timeout does not drop banked (bounded backoff only).
        sleep_ms(110);
        {
            std::lock_guard<std::mutex> lock(pgr_gbl::g_mu);
            pgr_gbl::g_match.swap_since =
                pgr_gbl::clock_ms() - (pgr_gbl::kSwapOpenGiveUpMs + 50);
        }
        pgr_gbl::tick(1, nullptr);
        assert(!pgr_gbl::g_match.swap_pending);
        assert(pgr_gbl::g_match.banked_swap && pgr_gbl::g_match.banked_target == 777);
        telemetry_valid = false;
        pgr_gbl::reset_for_test();
    }

    // --- Shield-EV emission/gating and read-only telemetry under gesture-disabled ----------
    {
        enum { T_WATER = 11, T_GRASS = 12, T_ICE = 15 };
        auto setup_combat = [&]() {
            pgr_gbl::reset_for_test();
            pgr_gbl::set_action_callback(&on_action, nullptr);
            fake_host_stopping = false;
            telemetry_valid = true;
            telemetry = PgrGblTelemetry{};
            telemetry.version = 1; telemetry.size = sizeof(PgrGblTelemetry);
            telemetry.valid = 1; telemetry.combat_active = 1;
            telemetry.hp = 120; telemetry.max_hp = 150; telemetry.energy = 10;
            telemetry.shields = 1; telemetry.foe_shields = 1;
            telemetry.active_dex = 3; telemetry.active_type[0] = T_GRASS;
            telemetry.active_attack = 180.0; telemetry.active_defense = 150.0;
            telemetry.active_fast_type = T_GRASS; telemetry.active_fast_power = 10;
            telemetry.active_fast_energy = 8; telemetry.active_fast_ms = 1000;
            telemetry.foe_dex = 131; telemetry.foe_type[0] = T_WATER; telemetry.foe_type[1] = T_ICE;
            telemetry.foe_hp = 140; telemetry.foe_max_hp = 140;
            telemetry.foe_fast_type = T_WATER; telemetry.foe_fast_power = 12;
            telemetry.foe_fast_energy = 10;
            telemetry.foe_charge_type[0] = T_ICE; telemetry.foe_charge_power[0] = 90;
            telemetry.foe_charge_energy[0] = 60;
            telemetry.incoming_charged_id = 55; telemetry.shield_choice = 1;
            telemetry.charge_choice = -1;
            telemetry.switch_timer_ms = 9219;
            telemetry.bench_count = 1;
            telemetry.bench_index[0] = 1; telemetry.bench_id[0] = 777;
            telemetry.bench_hp[0] = 140; telemetry.bench_max_hp[0] = 150;
            telemetry.bench_type[0][0] = 13;
            telemetry.bench_attack[0] = 200.0; telemetry.bench_defense[0] = 170.0;
            telemetry.bench_fast_type[0] = 13; telemetry.bench_fast_power[0] = 12;
            telemetry.bench_fast_energy[0] = 10; telemetry.bench_fast_ms[0] = 1000;
            telemetry.bench_charge_type[0] = 13; telemetry.bench_charge_power[0] = 90;
            telemetry.bench_charge_energy[0] = 55; telemetry.bench_charge_ms[0] = 2400;
        };
        // kPvp shield_choice=1 cannot bypass EV tank: bait move low EV answers SHIELD_NO
        // and still emits op=ShieldEV with all required fields.
        setup_combat();
        telemetry.hp = 100; telemetry.max_hp = 100;
        telemetry.foe_charge_type[0] = T_WATER;
        telemetry.foe_charge_power[0] = 35;
        telemetry.foe_charge_energy[0] = 35;
        pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 911);
        captured_log.clear();
        callback_count = 0; last_action = pgr_gbl::Action::NONE;
        pgr_gbl::tick(1, nullptr);
        assert(last_action == pgr_gbl::Action::SHIELD_NO);
        assert(captured_log.find("op=ShieldEV") != std::string::npos);
        assert(captured_log.find("decision=tank") != std::string::npos);
        assert(captured_log.find("shield_ev=") != std::string::npos);
        assert(captured_log.find("ko_prob=") != std::string::npos);
        assert(captured_log.find("bait_ratio=") != std::string::npos);
        assert(captured_log.find("shields=1") != std::string::npos);
        assert(captured_log.find("move_source=incoming") != std::string::npos);
        // Gated shield evaluation still emits op=ShieldEV (skip reason) and never taps.
        setup_combat();
        telemetry.shields = 0;
        pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 912);
        captured_log.clear();
        callback_count = 0; last_action = pgr_gbl::Action::NONE;
        pgr_gbl::tick(1, nullptr);
        assert(last_action != pgr_gbl::Action::SHIELD_YES &&
               last_action != pgr_gbl::Action::SHIELD_NO);
        assert(captured_log.find("op=ShieldEV") != std::string::npos);
        assert(captured_log.find("decision=skip:shields=0") != std::string::npos);
        setup_combat();
        pgr_gbl::set_shield_policy(false);
        pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 913);
        captured_log.clear();
        callback_count = 0; last_action = pgr_gbl::Action::NONE;
        pgr_gbl::tick(1, nullptr);
        assert(last_action != pgr_gbl::Action::SHIELD_YES &&
               last_action != pgr_gbl::Action::SHIELD_NO);
        assert(captured_log.find("op=ShieldEV") != std::string::npos);
        assert(captured_log.find("decision=skip:toggle off") != std::string::npos);
        pgr_gbl::set_shield_policy(true);

        // Read-only telemetry and switch-gate diagnostics stay populated while the
        // vNext gesture guard is disabled (gestureDisabled=1, unsafe tap blocked).
        setup_combat();
        pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 914);
        pgr_gbl::g_gesture_disabled.store(true, std::memory_order_release);
        captured_log.clear();
        callback_count = 0; last_action = pgr_gbl::Action::NONE;
        pgr_gbl::tick(1, nullptr);
        {
            const pgr_gbl::Telemetry last = pgr_gbl::last_telemetry();
            assert(last.valid && last.active_dex == 3 && last.foe_dex == 131);
            assert(last.hp == 120 && last.max_hp == 150 && last.bench_count == 1);
            assert(last.foe_type[0] == T_WATER && last.switch_timer_ms == 9219);
            assert(last.bench_id[0] == 777 && last.bench_hp[0] == 140);
        }
        const std::string card = pgr_gbl::matchup_json();
        assert(card.find("\"inBattle\":1") != std::string::npos);
        assert(card.find("\"dex\":3") != std::string::npos);
        assert(captured_log.find("op=Switch") != std::string::npos);
        assert(captured_log.find("active_dex=3") != std::string::npos);
        assert(captured_log.find("foe_dex=131") != std::string::npos);
        assert(captured_log.find("hp=120/150") != std::string::npos);
        assert(captured_log.find("bench=1") != std::string::npos);
        assert(captured_log.find("gestureDisabled=1") != std::string::npos);
        assert(captured_log.find("CombatStateV2=n/a") != std::string::npos);

        // Transition frame with no fresh sample: cached species/type/HP/bench/cooldown
        // remain read-only populated and the switch-gate diagnostics still emit.
        sleep_ms(110);
        pgr_gbl::ui_mark_scene_transition(pgr_gbl::clock_ms(), 500);
        telemetry_valid = false;
        {
            std::lock_guard<std::mutex> lock(pgr_gbl::g_mu);
            pgr_gbl::g_switch_log_key.clear();
            pgr_gbl::g_switch_log_ms = 0;
        }
        captured_log.clear();
        pgr_gbl::tick(1, nullptr);
        {
            const pgr_gbl::Telemetry last = pgr_gbl::last_telemetry();
            assert(last.valid && last.combat_active);
            assert(last.active_dex == 3 && last.foe_dex == 131);
            assert(last.hp == 120 && last.bench_count == 1);
            assert(last.switch_timer_ms == 9219);
        }
        const std::string transition_card = pgr_gbl::matchup_json();
        assert(transition_card.find("\"inBattle\":1") != std::string::npos);
        assert(captured_log.find("op=Switch") != std::string::npos);
        assert(captured_log.find("active_dex=3") != std::string::npos);
        assert(captured_log.find("bench=1") != std::string::npos);
        telemetry_valid = false;
        pgr_gbl::g_gesture_disabled.store(false, std::memory_order_release);
        pgr_gbl::reset_for_test();
    }

    // --- League hub no_back_method bounded backoff/recovery/re-query -----------------------
    {
        pgr_gbl::clear_ui_stage_locked();
        {
            std::lock_guard<std::mutex> lock(pgr_gbl::g_ui_mu);
            auto p1 = pgr_gbl::plan_league_hub_wait_locked(false);
            assert(p1.attempts == 1 && !p1.recover && !p1.paused);
            assert(p1.backoff_ms == pgr_gbl::kLeagueHubBackholdMs);
            auto p2 = pgr_gbl::plan_league_hub_wait_locked(false);
            assert(p2.attempts == 2 && !p2.recover && p2.backoff_ms == 1800);
            // Third consecutive failure triggers recovery: resets discovery latches for a
            // fresh re-query and backs off longer instead of spinning.
            pgr_gbl::g_league_no_panels_streak = 2;
            pgr_gbl::g_league_scroll_attempts = 4;
            pgr_gbl::g_ui_league_clicks = 3;
            auto p3 = pgr_gbl::plan_league_hub_wait_locked(false);
            assert(p3.attempts == 3 && p3.recover && !p3.paused);
            assert(std::strcmp(p3.stage, "league_recovery") == 0);
            assert(p3.backoff_ms == 3600 && p3.recoveries == 1);
            assert(pgr_gbl::g_league_hub_wait_attempts == 0);
            assert(pgr_gbl::g_league_hub_recoveries == 1);
            assert(pgr_gbl::g_league_no_panels_streak == 0);
            assert(pgr_gbl::g_league_scroll_attempts == 0);
            assert(pgr_gbl::g_ui_league_clicks == 0);
            // Two recovery cycles are allowed; the next one pauses with a long backoff.
            pgr_gbl::LeagueHubWaitPlan paused{};
            for (int i = 0; i < 40 && !paused.paused; ++i) {
                paused = pgr_gbl::plan_league_hub_wait_locked(false);
            }
            assert(paused.paused && std::strcmp(paused.stage, "league_hub_paused") == 0);
            assert(paused.backoff_ms == pgr_gbl::kLeagueHubPausedBackoffMs);
            assert(pgr_gbl::g_league_hub_recoveries == 0);
            assert(pgr_gbl::g_league_pause_reason == "hub back unavailable");
            // Backoff cap and reset on a successful back dispatch.
            pgr_gbl::g_league_hub_wait_attempts = 9;
            pgr_gbl::g_league_hub_recoveries = 0;
            auto capped = pgr_gbl::plan_league_hub_wait_locked(false);
            assert(capped.backoff_ms == pgr_gbl::kLeagueHubBackoffMaxMs);
            pgr_gbl::plan_league_hub_wait_locked(true);
            assert(pgr_gbl::g_league_hub_wait_attempts == 0);
            assert(pgr_gbl::g_league_hub_recoveries == 0);
        }
        pgr_gbl::clear_ui_stage_locked();
    }

    // --- MatchEnd wiring, once-per-match summary and post-match Decision/STAY silence ---
    {
        pgr_gbl::reset_for_test();
        pgr_gbl::set_action_callback(&on_action, nullptr);
        fake_host_stopping = false;
        telemetry_valid = true;
        telemetry = PgrGblTelemetry{};
        telemetry.version = 1; telemetry.size = sizeof(PgrGblTelemetry);
        telemetry.valid = 1; telemetry.combat_active = 1;
        telemetry.hp = 100; telemetry.max_hp = 100; telemetry.energy = 10;
        telemetry.shields = 2; telemetry.foe_shields = 2;
        telemetry.charge_choice = -1; telemetry.shield_choice = -1;
        pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 921);
        captured_log.clear();
        callback_count = 0;
        pgr_gbl::tick(1, nullptr);  // latch match
        {
            std::lock_guard<std::mutex> lock(pgr_gbl::g_mu);
            pgr_gbl::g_match.turns = 7;
            pgr_gbl::g_match.cmp_wins = 3;
            pgr_gbl::g_match.swaps_ok = 2;
        }
        sleep_ms(110);
        fake_host_stopping = true;
        captured_log.clear();
        pgr_gbl::tick(1, nullptr);  // battle end -> MatchEnd + CLAIM_REWARD
        assert(captured_log.find("op=MatchEnd") != std::string::npos);
        assert(captured_log.find("sessionToken=") != std::string::npos);
        assert(captured_log.find("turns=7") != std::string::npos);
        assert(captured_log.find("cmp_wins=3") != std::string::npos);
        assert(captured_log.find("swaps_ok=2") != std::string::npos);
        assert(captured_log.find("outcome=1") != std::string::npos);
        // Lingering results-screen combat signals must not emit another MatchEnd, loop
        // Decision/STAY or re-latch a fake match.
        for (int i = 0; i < 3; ++i) {
            sleep_ms(110);
            captured_log.clear();
            callback_count = 0;
            pgr_gbl::tick(1, nullptr);
            assert(captured_log.find("op=MatchEnd") == std::string::npos);
            assert(captured_log.find("decision=STAY") == std::string::npos);
            assert(callback_count == 0);
        }
        sleep_ms(950);
        telemetry_valid = false;
        fake_host_stopping = false;
        captured_log.clear();
        pgr_gbl::tick(1, nullptr);  // combat gone -> close match and release busy
        assert(!pgr_gbl::match_active() && !pgr_gbl::busy());
        sleep_ms(110);
        captured_log.clear();
        pgr_gbl::tick(1, nullptr);
        assert(captured_log.find("decision=STAY") == std::string::npos);
        assert(captured_log.find("op=Decision") == std::string::npos);
        pgr_gbl::reset_for_test();
    }

    // --- ShieldEV shields reconcile with shields_spent and MatchEnd ---------------------
    {
        enum { T_WATER = 11, T_GRASS = 12, T_ICE = 15 };
        pgr_gbl::reset_for_test();
        pgr_gbl::set_action_callback(&on_action, nullptr);
        fake_host_stopping = false;
        telemetry_valid = true;
        telemetry = PgrGblTelemetry{};
        telemetry.version = 1; telemetry.size = sizeof(PgrGblTelemetry);
        telemetry.valid = 1; telemetry.combat_active = 1;
        telemetry.hp = 40; telemetry.max_hp = 100; telemetry.energy = 0;
        telemetry.shields = 2; telemetry.foe_shields = 2;
        telemetry.active_dex = 3; telemetry.active_type[0] = T_GRASS;
        telemetry.active_attack = 180.0; telemetry.active_defense = 150.0;
        telemetry.active_fast_type = T_GRASS; telemetry.active_fast_power = 10;
        telemetry.active_fast_energy = 8; telemetry.active_fast_ms = 1000;
        telemetry.foe_dex = 131; telemetry.foe_type[0] = T_WATER; telemetry.foe_type[1] = T_ICE;
        telemetry.foe_hp = 140; telemetry.foe_max_hp = 140;
        telemetry.charge_choice = -1; telemetry.shield_choice = -1;
        telemetry.incoming_charged_id = 0;
        pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 927);
        pgr_gbl::tick(1, nullptr);  // latch, shields_start=2
        std::string all_log;
        sleep_ms(110);
        telemetry.incoming_charged_id = 55;
        telemetry.shield_choice = 1;
        telemetry.foe_charge_type[0] = T_ICE;
        telemetry.foe_charge_power[0] = 90;
        telemetry.foe_charge_energy[0] = 60;
        captured_log.clear();
        callback_count = 0; last_action = pgr_gbl::Action::NONE;
        pgr_gbl::tick(1, nullptr);
        assert(last_action == pgr_gbl::Action::SHIELD_YES);
        assert(captured_log.find("op=ShieldEV") != std::string::npos);
        assert(captured_log.find("shields=2") != std::string::npos);
        assert(captured_log.find("shields_spent=0") != std::string::npos);
        all_log += captured_log;
        // Simulate the shield dispatch consuming one shield and a stale zero from one source.
        sleep_ms(110);
        {
            std::lock_guard<std::mutex> lock(pgr_gbl::g_mu);
            pgr_gbl::g_match.shields_spent = 1;
            pgr_gbl::g_match.last_shield = pgr_gbl::clock_ms() - pgr_gbl::kShieldCooldownMs - 10;
            pgr_gbl::g_match.last_incoming = 0;
        }
        telemetry.shields = 0;
        telemetry.incoming_charged_id = 56;
        captured_log.clear();
        callback_count = 0; last_action = pgr_gbl::Action::NONE;
        pgr_gbl::tick(1, nullptr);
        assert(last_action == pgr_gbl::Action::SHIELD_YES);
        assert(captured_log.find("shields=1") != std::string::npos);
        assert(captured_log.find("shields_spent=1") != std::string::npos);
        all_log += captured_log;
        sleep_ms(110);
        {
            std::lock_guard<std::mutex> lock(pgr_gbl::g_mu);
            pgr_gbl::g_match.shields_spent = 2;
        }
        captured_log.clear();
        fake_host_stopping = true;
        pgr_gbl::tick(1, nullptr);  // MatchEnd summary
        assert(captured_log.find("op=MatchEnd") != std::string::npos);
        assert(captured_log.find("sessionToken=") != std::string::npos);
        assert(captured_log.find("shields_spent=2") != std::string::npos);
        assert(all_log.find("op=ShieldEV") != std::string::npos);
        assert(all_log.find("shields=2") != std::string::npos);
        assert(all_log.find("shields=1") != std::string::npos);
        assert(all_log.find("shields=0") == std::string::npos);
        fake_host_stopping = false;
        telemetry_valid = false;
        pgr_gbl::reset_for_test();
    }

    // --- Voluntary swap allowed with gestureDisabled=1 and switchTimerMs=0 ----------------
    {
        enum { T_WATER = 11, T_GRASS = 12, T_ELECTRIC = 13, T_ICE = 15 };
        pgr_gbl::reset_for_test();
        pgr_gbl::set_action_callback(&on_action, nullptr);
        fake_host_stopping = false;
        telemetry_valid = true;
        telemetry = PgrGblTelemetry{};
        telemetry.version = 1; telemetry.size = sizeof(PgrGblTelemetry);
        telemetry.valid = 1; telemetry.combat_active = 1;
        telemetry.hp = 120; telemetry.max_hp = 150; telemetry.energy = 10;
        telemetry.shields = 1; telemetry.foe_shields = 1;
        telemetry.active_dex = 3; telemetry.active_type[0] = T_GRASS;
        telemetry.active_attack = 180.0; telemetry.active_defense = 150.0;
        telemetry.active_fast_type = T_GRASS; telemetry.active_fast_power = 10;
        telemetry.active_fast_energy = 8; telemetry.active_fast_ms = 1000;
        telemetry.active_charge_type[0] = T_GRASS; telemetry.active_charge_power[0] = 90;
        telemetry.active_charge_energy[0] = 60; telemetry.active_charge_ms[0] = 2500;
        telemetry.foe_dex = 131; telemetry.foe_type[0] = T_WATER; telemetry.foe_type[1] = T_ICE;
        telemetry.foe_hp = 140; telemetry.foe_max_hp = 140; telemetry.foe_energy = 0;
        telemetry.foe_fast_type = T_WATER; telemetry.foe_fast_power = 12;
        telemetry.foe_fast_energy = 10;
        telemetry.foe_charge_type[0] = T_WATER; telemetry.foe_charge_power[0] = 90;
        telemetry.foe_charge_energy[0] = 50;
        telemetry.charge_choice = -1; telemetry.shield_choice = -1;
        telemetry.switch_timer_ms = 0;
        telemetry.bench_count = 1;
        telemetry.bench_index[0] = 1; telemetry.bench_id[0] = 777;
        telemetry.bench_hp[0] = 140; telemetry.bench_max_hp[0] = 150;
        telemetry.bench_type[0][0] = T_ELECTRIC;
        telemetry.bench_attack[0] = 200.0; telemetry.bench_defense[0] = 170.0;
        telemetry.bench_fast_type[0] = T_ELECTRIC; telemetry.bench_fast_power[0] = 12;
        telemetry.bench_fast_energy[0] = 10; telemetry.bench_fast_ms[0] = 1000;
        telemetry.bench_charge_type[0] = T_ELECTRIC; telemetry.bench_charge_power[0] = 90;
        telemetry.bench_charge_energy[0] = 55; telemetry.bench_charge_ms[0] = 2400;
        pgr_gbl::set_mode(pgr_gbl::Mode::AUTO_WIN, 923);
        pgr_gbl::g_gesture_disabled.store(true, std::memory_order_release);
        const uint64_t now0 = pgr_gbl::clock_ms();
        {
            std::lock_guard<std::mutex> lock(pgr_gbl::g_mu);
            pgr_gbl::g_match.last_charge = now0 - 300;  // local 2 s animation lock
            pgr_gbl::g_match.post_charge_window_until = 0;
        }
        captured_log.clear();
        callback_count = 0; last_action = pgr_gbl::Action::NONE;
        pgr_gbl::tick(1, nullptr);
        assert(pgr_gbl::g_match.swap_pending && pgr_gbl::g_match.swap_target == 777);
        assert(captured_log.find("op=Switch") != std::string::npos);
        assert(captured_log.find("gestureDisabled=1") != std::string::npos);
        assert(captured_log.find("switchTimerMs=0") != std::string::npos);
        assert(captured_log.find("voluntary=1") != std::string::npos);
        assert(captured_log.find("swapKind=1") != std::string::npos);
        assert(captured_log.find("blockDetail=none") != std::string::npos);
        pgr_gbl::g_gesture_disabled.store(false, std::memory_order_release);
        telemetry_valid = false;
        pgr_gbl::reset_for_test();
    }

    std::puts("PASS gbl_autopvp stale token, actions, shield, tank and watchdog gates");
    return 0;
}
