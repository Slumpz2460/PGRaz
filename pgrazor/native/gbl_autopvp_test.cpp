// Focused tests for Auto PvP action decisions, stale token rejection and match end.
#include "gbl_autopvp.h"
#include "combat_host.h"
#include "smart_battle.h"

#include <cassert>
#include <cstdint>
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
        // Live shield prompt with unavailable kPvp choice still answers the prompt.
        auto chosen = pgr_gbl::choose_action(t, true, true, m, now, false, true,
                                             cooldown, why, shield_why);
        assert(chosen == pgr_gbl::Action::SHIELD_YES && why == "shield prompt");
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
        assert(obs_foe.find("\"fast\":{\"type\":11,\"power\":12,\"energy\":10}") != std::string::npos);
        assert(obs_foe.find("{\"type\":11,\"power\":90,\"energy\":50}") != std::string::npos);
        assert(obs_foe.find("{\"type\":15,\"power\":100,\"energy\":60}") != std::string::npos);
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
        assert(!pgr_gbl_league::matches_tab(mega_master, pgr_gbl_league::LeagueTab::MASTER));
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
        assert(std::strcmp(d.why, "swap_cooldown") == 0);
        ctx.last_switch_ms = 0;
        ctx.game_switch_timer_ms = 30000;
        d = decide(ctx, bench, 1, policy);
        assert(d.swap_index < 0 && d.cooldown_ms >= 30000 && d.swap_score > 0.0);
        assert(std::strcmp(d.why, "game_switch_timer") == 0);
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
        assert(!pgr_gbl::deliver_action(pgr_gbl::Action::TAP_FAST, 601));
        pgr_gbl::reset_for_test();
    }

    std::puts("PASS gbl_autopvp stale token, actions, shield, tank and watchdog gates");
    return 0;
}
