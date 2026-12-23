#pragma once
#include <stdint.h>

struct PgrSharedMetadataOutput;

// Auto PvP / Batch GBL decision engine. This is strictly a read-only observer of the
// game's VNext BattleState and combat_host telemetry: it never writes game state,
// never spoofs a battle outcome and never invokes an RPC. It only selects the input
// action (tap, charged attack, shield or forfeit) that the Java overlay bridge sends.
namespace pgr_gbl {

enum class Mode : int {
    OFF = 0,
    AUTO_WIN = 1,
    AUTO_LOSS = 2,
    SCHEDULED = 3,
};

enum class Action : int {
    NONE = 0,
    TAP_FAST = 1,
    CHARGE_1 = 2,
    CHARGE_2 = 3,
    SHIELD_YES = 4,
    SHIELD_NO = 5,
    QUIT_MATCH = 6,
    CLAIM_REWARD = 7,
};

using ActionCallback = void (*)(Action action, uint64_t session_token, void *user_data);

// Registers the Java/JNI dispatch callback. The pointer and user_data are copied;
// no lock is held while the callback runs.
void set_action_callback(ActionCallback cb, void *user_data);
void set_mode(Mode mode, uint64_t session_token) noexcept;
Mode mode();
uint64_t session_token();
bool token_current(uint64_t session_token);
bool match_active();
bool busy();

// Batch GBL updates the planned role before each scheduled match. AUTO_WIN and
// AUTO_LOSS ignore this value and use their own mode.
void set_scheduled_win(bool win);
void set_shield_policy(bool enabled);

// Invokes the registered callback only when `session_token` is the current live
// token and the engine is not OFF. Returns false and drops stale callbacks.
bool deliver_action(Action action, uint64_t session_token) noexcept;

// Unity owner-thread tick. Reads combat_host plus VNext BattleState telemetry and
// emits debounced actions. The watchdog aborts a match after 180 seconds.
void tick(uint64_t tid, const PgrSharedMetadataOutput *metadata) noexcept;

// Read-only accessors used by tests and the status JSON.
struct Telemetry {
    bool valid = false;
    bool combat_active = false;
    int hp = 0, max_hp = 0, energy = 0, shields = -1;
    int foe_hp = 0, foe_max_hp = 0, foe_energy = 0, foe_shields = -1;
    int incoming_charged_id = 0;
    int charge_choice = -2;
    int shield_choice = -1;
};

Telemetry last_telemetry();
bool take_match_end(int *result);
void reset_for_test();

}  // namespace pgr_gbl

extern "C" bool pgr_autopvp_busy();
