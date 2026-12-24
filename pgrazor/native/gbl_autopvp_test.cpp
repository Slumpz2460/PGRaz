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

    // OFF cancels and drops everything.
    pgr_gbl::set_mode(pgr_gbl::Mode::OFF, 103);
    assert(pgr_gbl::mode() == pgr_gbl::Mode::OFF);
    assert(!pgr_gbl::deliver_action(pgr_gbl::Action::CLAIM_REWARD, 103));
    assert(pgr_gbl::last_telemetry().valid);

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

    std::puts("PASS gbl_autopvp stale token, actions, shield, tank and watchdog gates");
    return 0;
}
