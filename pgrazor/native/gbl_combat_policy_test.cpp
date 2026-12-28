// Focused tests for the Auto PvP charged-attack / Protect Shield trigger policy.
#include "gbl_combat_policy.h"

#include <cstdio>
#include <cstring>

using namespace pgr_gbl_combat;

namespace {
int failures = 0;
void check(bool ok, const char *what) {
    if (!ok) {
        std::printf("FAIL %s\n", what);
        ++failures;
    }
}
}  // namespace

int main() {
    // Charged attack: energy meets the known move cost.
    ChargeInput c;
    c.want_win = true;
    c.combat_valid = true;
    c.energy = 40;
    c.charge_choice = -1;  // kPvp hold: still tap as soon as energy meets the cost
    c.charge_cost[0] = 35;
    c.charge_cost[1] = 60;
    ChargeDecision d = decide_charge(c);
    check(d.trigger && d.wanted == 0 && std::strcmp(d.reason, "energy") == 0, "charge triggers at move cost");

    // Full energy must fire even after a charged press paused fast taps.
    c.energy = 100;
    c.fast_tap_pause = true;
    d = decide_charge(c);
    check(d.trigger && d.wanted == 0, "full energy fires while fast taps are paused");
    c.fast_tap_pause = false;
    c.energy = 40;

    // Stale input_blocked latch clears only after grace with no shield prompt/trace block.
    check(should_clear_stale_input_block(true, false, false, 1200, 1200),
          "stale input gate clears after grace");
    check(!should_clear_stale_input_block(true, true, false, 5000, 1200),
          "shield prompt keeps input gate");
    check(!should_clear_stale_input_block(true, false, true, 5000, 1200),
          "fresh trace block keeps input gate");
    check(!should_clear_stale_input_block(false, false, false, 5000, 1200),
          "clear input gate stays clear");

    // Second move is cheaper than the first.
    c.charge_cost[0] = 65;
    c.charge_cost[1] = 35;
    c.energy = 36;
    d = decide_charge(c);
    check(d.trigger && d.wanted == 1, "cheaper second charged move selected");

    // Below cost: skipped with reason energy.
    c.energy = 34;
    d = decide_charge(c);
    check(!d.trigger && std::strcmp(d.reason, "energy") == 0, "below cost skipped with energy reason");

    // Unknown move table (-2): 33+ energy triggers the button scan.
    c.charge_cost[0] = 0;
    c.charge_cost[1] = 0;
    c.energy = 33;
    c.charge_choice = -2;
    d = decide_charge(c);
    check(d.trigger, "unknown cost fallback triggers at 33 energy");
    c.energy = 32;
    d = decide_charge(c);
    check(!d.trigger && std::strcmp(d.reason, "energy") == 0, "unknown cost below 33 skips");

    // Known ready button triggers too, and the chosen button is honored.
    c.energy = 10;
    c.charge_choice = 1;
    d = decide_charge(c);
    check(d.trigger && d.wanted == 1, "ready charge choice triggers");

    // Cooldown and locked input skip with exact reasons.
    c.cooldown = true;
    d = decide_charge(c);
    check(!d.trigger && std::strcmp(d.reason, "cooldown") == 0, "cooldown skips charge");
    c.cooldown = false;
    c.charge_check_wait = true;
    d = decide_charge(c);
    check(!d.trigger && std::strcmp(d.reason, "cooldown") == 0,
          "charge_check 1500 ms re-check wait skips charge with cooldown reason");
    c.charge_check_wait = false;
    c.input_blocked = true;
    d = decide_charge(c);
    check(!d.trigger && std::strcmp(d.reason, "button not found") == 0, "locked input reports button not found");
    c.input_blocked = false;
    c.button_ready = false;
    d = decide_charge(c);
    check(!d.trigger && std::strcmp(d.reason, "button not found") == 0, "missing button reports button not found");
    c.button_ready = true;
    c.want_win = false;
    d = decide_charge(c);
    check(!d.trigger && std::strcmp(d.reason, "not_win_match") == 0, "tank mode never charges");
    c.want_win = true;
    c.combat_valid = false;
    d = decide_charge(c);
    check(!d.trigger && std::strcmp(d.reason, "no_telemetry") == 0, "missing telemetry waits");
    c.combat_valid = true;

    // Protect Shields: prompt active, toggle on, kPvp says use.
    ShieldInput s;
    s.want_win = true;
    s.shield_toggle = true;
    s.combat_valid = true;
    s.incoming_charged_id = 12;
    s.shield_choice = 1;
    s.shields = 1;
    ShieldDecision sd = decide_shield(s);
    check(sd.trigger && sd.use, "shield triggers with incoming prompt");
    s.shield_choice = 0;
    sd = decide_shield(s);
    check(sd.trigger && !sd.use, "keep-shield dismiss still triggers");
    s.shield_toggle = false;
    s.shield_choice = 1;
    sd = decide_shield(s);
    check(!sd.trigger && std::strcmp(sd.reason, "toggle off") == 0, "toggle off skips shield");
    s.shield_toggle = true;
    s.shields = 0;
    sd = decide_shield(s);
    check(!sd.trigger && std::strcmp(sd.reason, "shields=0") == 0, "shields=0 skips shield");
    s.shields = 1;
    s.cooldown = true;
    sd = decide_shield(s);
    check(!sd.trigger && std::strcmp(sd.reason, "cooldown") == 0, "shield cooldown skips");
    s.cooldown = false;
    s.incoming_charged_id = 0;
    sd = decide_shield(s);
    check(!sd.trigger && std::strcmp(sd.reason, "no_prompt") == 0, "no prompt waits");
    s.incoming_charged_id = 12;
    s.shield_choice = -1;
    sd = decide_shield(s);
    check(!sd.trigger && std::strcmp(sd.reason, "shield unknown") == 0, "unknown kPvp choice waits");
    // A live prompt with shields left never stalls when the move is unknown.
    s.prompt_active = true;
    sd = decide_shield(s);
    check(sd.trigger && sd.use && std::strcmp(sd.reason, "shield prompt") == 0,
          "active prompt falls back to shield");
    s.prompt_active = false;
    s.shield_choice = 1;
    s.want_win = false;
    sd = decide_shield(s);
    check(!sd.trigger && std::strcmp(sd.reason, "not_win_match") == 0, "tank mode never shields");

    // Dispatcher failure mapping.
    check(std::strcmp(charge_failure_reason("vnext-charge-not-ready"), "button not found") == 0,
          "not-ready maps to button not found");
    check(std::strcmp(charge_failure_reason("vnext-charge-buttons-missing"), "button not found") == 0,
          "missing buttons map to button not found");
    check(std::strcmp(shield_failure_reason("shield-count-zero"), "shields=0") == 0,
          "zero shields maps to shields=0");
    check(std::strcmp(shield_failure_reason("shield-modal-missing"), "no_prompt") == 0,
          "missing shield modal maps to no_prompt");
    check(std::strcmp(shield_failure_reason("shield-button-missing"), "button not found") == 0,
          "missing shield button maps to button not found");

    if (failures) {
        std::printf("gbl_combat_policy_test: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("gbl_combat_policy_test: OK\n");
    return 0;
}
