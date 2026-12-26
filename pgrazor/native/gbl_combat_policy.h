#pragma once
// Pure Auto PvP charged-attack / Protect Shield trigger policy.
// The live VNext loop fills these structs and acts on the answers; tests drive the
// same functions without a game process. Every skip has a short, exact reason for
// the PGRazorGBL action log.
#include <cstdint>
#include <string>

namespace pgr_gbl_combat {

// Cheapest charged move cost in Pokemon GO (Power-Up Punch / Dragon Claw / etc.).
// Used only when the move table cannot report a cost, to trigger a button scan.
constexpr int kMinChargeCost = 33;

struct ChargeInput {
    bool want_win = true;
    bool combat_valid = false;
    bool manual_leave = false;
    bool input_blocked = false;
    bool charge_check_wait = false;
    bool fast_tap_pause = false;
    bool cooldown = false;          // less than the charge attempt cooldown since the last press
    bool button_ready = true;       // false only when the live button is known missing/locked
    int energy = -1;                // -1 unknown
    int charge_choice = -2;         // -2 unknown, -1 hold, 0 / 1 button index
    int charge_cost[2] = {0, 0};    // 0 unknown
};

struct ChargeDecision {
    bool trigger = false;
    int wanted = 0;                 // 0 -> charge 1, 1 -> charge 2
    const char *reason = "energy";  // reason for a trigger or a skip
};

// A stuck input_blocked latch (no shield prompt, no fresh trace block) must not keep
// suppressing a charged move at full energy. Called by the live tick after the grace window.
inline bool should_clear_stale_input_block(bool input_blocked, bool shield_prompt,
                                           bool trace_blocked, uint64_t blocked_ms,
                                           uint64_t grace_ms) {
    return input_blocked && !shield_prompt && !trace_blocked && blocked_ms >= grace_ms;
}

inline ChargeDecision decide_charge(const ChargeInput &in) {
    ChargeDecision out;
    if (!in.want_win) {
        out.reason = "not_win_match";
        return out;
    }
    if (in.manual_leave) {
        out.reason = "manual_leave";
        return out;
    }
    if (in.input_blocked) {
        out.reason = "button not found";
        return out;
    }
    if (!in.combat_valid) {
        out.reason = "no_telemetry";
        return out;
    }
    if (in.charge_check_wait || in.cooldown) {
        out.reason = "cooldown";
        return out;
    }
    bool ready = in.charge_choice == 0 || in.charge_choice == 1;
    int wanted = in.charge_choice == 1 ? 1 : 0;
    if (in.energy >= 0) {
        for (int i = 0; i < 2; ++i) {
            if (in.charge_cost[i] > 0 && in.energy >= in.charge_cost[i]) {
                if (!ready) {
                    ready = true;
                    wanted = i;
                }
                break;
            }
        }
        // Costs unknown: a charged button ready is enough for the dispatcher to scan
        // and press it. The button check itself reports "button not found" on failure.
        if (!ready && in.charge_cost[0] <= 0 && in.charge_cost[1] <= 0 &&
            in.energy >= kMinChargeCost) {
            ready = true;
            wanted = 0;
        }
    }
    if (!ready) {
        out.reason = "energy";
        return out;
    }
    if (!in.button_ready) {
        out.reason = "button not found";
        return out;
    }
    if (in.energy >= 0 && in.charge_cost[wanted] > 0 && in.energy < in.charge_cost[wanted]) {
        const int other = 1 - wanted;
        if (in.charge_cost[other] > 0 && in.energy >= in.charge_cost[other]) wanted = other;
    }
    out.trigger = true;
    out.wanted = wanted;
    out.reason = "energy";
    return out;
}

struct ShieldInput {
    bool want_win = true;
    bool shield_toggle = true;      // "Use Protect Shields in win matches" toggle
    bool combat_valid = false;
    bool manual_leave = false;
    bool prompt_active = false;     // live shield prompt/modal is visible
    int incoming_charged_id = 0;
    int shield_choice = -1;         // -1 unknown, 0 keep, 1 use (battle_tactics kPvp)
    int shields = -1;               // -1 unknown, 0 no shields left
    int last_incoming = 0;
    bool cooldown = false;          // same incoming prompt already answered within the debounce
};

struct ShieldDecision {
    bool trigger = false;
    bool use = false;
    const char *reason = "no_prompt";
};

inline ShieldDecision decide_shield(const ShieldInput &in) {
    ShieldDecision out;
    if (!in.want_win) {
        out.reason = "not_win_match";
        return out;
    }
    if (in.manual_leave) {
        out.reason = "manual_leave";
        return out;
    }
    if (!in.shield_toggle) {
        out.reason = "toggle off";
        return out;
    }
    if (!in.combat_valid) {
        out.reason = "no_telemetry";
        return out;
    }
    if (in.incoming_charged_id <= 0 && !in.prompt_active) {
        out.reason = "no_prompt";
        return out;
    }
    if (in.shields == 0) {
        out.reason = "shields=0";
        return out;
    }
    if (in.cooldown) {
        out.reason = "cooldown";
        return out;
    }
    if (in.shield_choice < 0) {
        if (in.prompt_active) {
            // The live prompt is up with shields left, but the move is unknown to kPvp:
            // protect the active instead of stalling on the prompt.
            out.trigger = true;
            out.use = true;
            out.reason = "shield prompt";
            return out;
        }
        out.reason = "shield unknown";
        return out;
    }
    out.trigger = true;
    out.use = in.shield_choice > 0;
    out.reason = out.use ? "incoming charged attack" : "kPvp keep shield";
    return out;
}

// Maps a native dispatcher detail to the concise log reason.
inline const char *charge_failure_reason(const std::string &detail) {
    if (detail == "vnext-charge-not-ready" || detail == "vnext-charge-buttons-missing" ||
        detail == "vnext-charge-target-missing" || detail == "vnext-charge-handles-missing" ||
        detail == "metadata-unavailable" || detail.rfind("vnext-handles", 0) == 0)
        return "button not found";
    if (detail == "vnext-gesture-disabled") return "button not found";
    if (detail == "smart-charge-hold") return "cooldown";
    return "button not found";
}

inline const char *shield_failure_reason(const std::string &detail) {
    if (detail == "shield-count-zero") return "shields=0";
    if (detail == "shield-modal-missing" || detail == "shield-modal-closed") return "no_prompt";
    if (detail == "shield-button-missing" || detail == "shield-button-disabled" ||
        detail == "shield-method-missing")
        return "button not found";
    return "button not found";
}

}  // namespace pgr_gbl_combat
