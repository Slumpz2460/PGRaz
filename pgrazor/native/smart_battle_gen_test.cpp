// Focused host tests for Smart Battle Gen: POD snapshot, single-writer seqlock,
// staleness watchdog, side-separated fast-action gate, forced-switch/KO latch,
// post-match reward gating, rematch/offset readers, hook bounds checks and the
// cold-path predictor (projection, CMP tie-break, pvp_rank enrichment, move table).
#include "smart_battle_gen/smart_battle.hpp"
#include "gbl_autopvp.h"

#include <cstdint>

static pgr_gbl::Telemetry g_test_telemetry{};

namespace pgr_gbl {
Telemetry last_telemetry() { return g_test_telemetry; }
}  // namespace pgr_gbl

#include "smart_battle_gen/smart_battle.cpp"
#include "smart_battle_gen/pvp_predictor_cold.cpp"
#include "pvp_rank.cpp"

#include <cmath>
#include <cstdio>
#include <cstring>

using namespace pgr_sbg;

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)

static CombatSide player_side() {
    CombatSide s{};
    s.side = SIDE_PLAYER;
    s.present = 1;
    s.actor_id = 4242;
    s.current_health = 100;
    s.max_health = 100;
    s.current_energy = 10;
    s.remaining_shields = 1;
    s.current_turn = 5;
    s.swap_available_turn = 5;
    s.attack_stat = 180.0;
    s.defense_stat = 150.0;
    s.fast.type = 1;
    s.fast.power = 5;
    s.fast.energy_delta = 8;
    s.fast.duration_ms = 1000;
    s.fast.known = 1;
    s.charged[0].type = 2;
    s.charged[0].power = 50;
    s.charged[0].energy_delta = 35;
    s.charged[0].duration_ms = 2000;
    s.charged[0].charged = 1;
    s.charged[0].known = 1;
    s.charged[1].type = 3;
    s.charged[1].power = 90;
    s.charged[1].energy_delta = 60;
    s.charged[1].duration_ms = 2500;
    s.charged[1].charged = 1;
    s.charged[1].known = 1;
    return s;
}

static CombatSide opponent_side() {
    CombatSide s{};
    s.side = SIDE_OPPONENT;
    s.present = 1;
    s.actor_id = 7777;
    s.current_health = 90;
    s.max_health = 90;
    s.current_energy = 55;
    s.remaining_shields = 2;
    s.current_turn = 5;
    s.swap_available_turn = 5;
    s.attack_stat = 160.0;
    s.defense_stat = 140.0;
    return s;
}

static void test_snapshot_and_seqlock() {
    reset_for_test();
    CombatSnapshot empty = empty_snapshot();
    CHECK(empty.valid == 0 && empty.in_battle == 0 && empty.shield_modal_open == 0);
    CHECK(empty.actor_side == SIDE_UNKNOWN);
    CHECK(empty.sides[SIDE_PLAYER].side == SIDE_PLAYER);
    CHECK(empty.sides[SIDE_OPPONENT].side == SIDE_OPPONENT);
    CHECK(std::is_trivially_copyable_v<CombatSnapshot>);
    CHECK(std::is_standard_layout_v<CombatSnapshot>);
    CHECK(current_frame_seq() == 0);

    CombatSnapshot snap = empty_snapshot();
    snap.valid = 1;
    snap.in_battle = 1;
    snap.tick_ms = 5000;
    snap.current_turn = 3;
    snap.sides[SIDE_PLAYER] = player_side();
    snap.sides[SIDE_OPPONENT] = opponent_side();
    publish_snapshot(snap);

    CombatSnapshot read{};
    CHECK(try_read_snapshot(read));
    CHECK(read.frame_seq == 1);
    CHECK(read.tick_ms == 5000);
    CHECK(read.in_battle == 1);
    CHECK(read.sides[SIDE_PLAYER].current_energy == 10);
    CHECK(read.sides[SIDE_OPPONENT].current_energy == 55);
    CHECK(current_frame_seq() == 1);

    snap.tick_ms = 5200;
    snap.sides[SIDE_PLAYER].current_energy = 18;
    publish_snapshot(snap);
    CombatSnapshot read2{};
    CHECK(try_read_snapshot(read2, 0));  // max_attempts floors to 1
    CHECK(read2.frame_seq == 2);
    CHECK(read2.tick_ms == 5200);
    CHECK(read2.sides[SIDE_PLAYER].current_energy == 18);
    CHECK(current_frame_seq() == 2);
}

static void test_staleness_watchdog() {
    CombatSnapshot snap = empty_snapshot();
    CHECK(is_snapshot_stale(snap, 1000, 1500));  // invalid
    snap.valid = 1;
    CHECK(is_snapshot_stale(snap, 1000, 1500));  // zero tick
    snap.tick_ms = 1000;
    CHECK(!is_snapshot_stale(snap, 1000, 1500));
    CHECK(!is_snapshot_stale(snap, 2500, 1500));  // exact boundary is fresh
    CHECK(is_snapshot_stale(snap, 2501, 1500));
    CHECK(is_snapshot_stale(snap, 999, 1500));    // future / clock reset
    CHECK(is_snapshot_stale(snap, 0, 1500));
    snap.valid = 0;
    CHECK(is_snapshot_stale(snap, 1000, 1500));

    reset_for_test();
    CombatSnapshot live = empty_snapshot();
    live.valid = 1;
    live.in_battle = 1;
    live.tick_ms = 8000;
    live.sides[SIDE_PLAYER] = player_side();
    live.sides[SIDE_PLAYER].can_issue_fast_action = 1;
    publish_snapshot(live);
    CHECK(!is_current_snapshot_stale(9500, 1500));
    CHECK(is_current_snapshot_stale(9501, 1500));
    CHECK(can_auto_tap(live, 8000, 1500));
    CHECK(can_auto_tap(live, 9500, 1500));
    CHECK(!can_auto_tap(live, 9501, 1500));
    live.shield_modal_open = 1;
    CHECK(!can_auto_tap(live, 8000, 1500));
    live.shield_modal_open = 0;
    live.sides[SIDE_PLAYER].can_issue_fast_action = 0;
    CHECK(!can_auto_tap(live, 8000, 1500));
}

static void test_side_tagging_and_isolation() {
    reset_for_test();
    CombatSnapshot snap = empty_snapshot();
    snap.valid = 1;
    snap.in_battle = 1;
    snap.tick_ms = 1000;
    snap.current_turn = 6;
    snap.actor_side = SIDE_PLAYER;
    snap.actor_side_resolved = 1;
    snap.sides[SIDE_PLAYER] = player_side();
    snap.sides[SIDE_PLAYER].can_issue_fast_action = 1;
    snap.sides[SIDE_OPPONENT] = opponent_side();
    snap.sides[SIDE_OPPONENT].can_issue_fast_action = 1;
    publish_snapshot(snap);

    CHECK(valid_side(SIDE_PLAYER) && valid_side(SIDE_OPPONENT) && !valid_side(SIDE_UNKNOWN));
    CHECK(side_of_actor(snap, 4242) == SIDE_PLAYER);
    CHECK(side_of_actor(snap, 7777) == SIDE_OPPONENT);
    CHECK(side_of_actor(snap, 9999) == SIDE_UNKNOWN);
    CHECK(side_of_actor(snap, 0) == SIDE_PLAYER);

    // Opponent energy/boosts must never bleed into the player's fast-action gate.
    snap.sides[SIDE_OPPONENT].current_energy = 1000;
    snap.sides[SIDE_OPPONENT].attack_boost = 99;
    snap.sides[SIDE_OPPONENT].defense_boost = 99;
    snap.sides[SIDE_OPPONENT].can_issue_fast_action = 1;
    CHECK(player_can_issue_fast_action(snap));
    CHECK(can_issue_fast_action(snap, SIDE_PLAYER));
    CHECK(can_issue_fast_action(snap, SIDE_OPPONENT));
    CHECK(!can_issue_fast_action(snap, SIDE_UNKNOWN));

    snap.sides[SIDE_PLAYER].can_issue_fast_action = 0;
    CHECK(!player_can_issue_fast_action(snap));
    CHECK(can_issue_fast_action(snap, SIDE_OPPONENT));  // independent side

    snap.sides[SIDE_PLAYER].can_issue_fast_action = 1;
    snap.shield_modal_open = 1;
    CHECK(!player_can_issue_fast_action(snap));
    snap.shield_modal_open = 0;
    snap.sides[SIDE_PLAYER].active_fainted = 1;
    CHECK(!player_can_issue_fast_action(snap));
    snap.sides[SIDE_PLAYER].active_fainted = 0;
    snap.sides[SIDE_PLAYER].current_health = 0;
    CHECK(!player_can_issue_fast_action(snap));
    snap.sides[SIDE_PLAYER].current_health = 100;

    // publish_actor_side keeps each side separate and tags the local actor.
    reset_for_test();
    publish_combat_lifecycle(true, false, reinterpret_cast<void *>(uintptr_t(0x1234)), 2000);
    CombatSide a = player_side();
    a.can_issue_fast_action = 1;
    CombatSide b = opponent_side();
    b.current_energy = 100;
    publish_actor_side(SIDE_PLAYER, a);
    publish_actor_side(SIDE_OPPONENT, b);
    CombatSnapshot read{};
    CHECK(try_read_snapshot(read));
    CHECK(read.actor_side == SIDE_PLAYER && read.actor_side_resolved == 1);
    CHECK(read.sides[SIDE_PLAYER].actor_id == 4242);
    CHECK(read.sides[SIDE_OPPONENT].actor_id == 7777);
    CHECK(read.sides[SIDE_PLAYER].current_energy == 10);
    CHECK(read.sides[SIDE_OPPONENT].current_energy == 100);
    CHECK(read.combat_instance == 0x1234);
    CHECK(player_can_issue_fast_action(read));
    CHECK(!can_issue_fast_action(read, SIDE_UNKNOWN));
    publish_actor_side(SIDE_UNKNOWN, a);  // ignored
    CHECK(try_read_snapshot(read));
    CHECK(read.sides[SIDE_UNKNOWN].present == 0);
}

static void test_lifecycle_and_exit_reset() {
    CombatSnapshot snap = empty_snapshot();
    snap.hooks_armed = 1;
    apply_lifecycle_event(snap, kLifecycleCombatStart, reinterpret_cast<void *>(uintptr_t(0xABC)), 1000);
    CHECK(snap.in_battle == 1 && snap.shield_modal_open == 0 && snap.valid == 1);
    CHECK(snap.combat_instance == 0xABC);
    CHECK(snap.hooks_armed == 1);

    snap.sides[SIDE_PLAYER] = player_side();
    snap.sides[SIDE_PLAYER].can_issue_fast_action = 1;
    snap.sides[SIDE_OPPONENT] = opponent_side();
    snap.actor_side = SIDE_PLAYER;
    snap.actor_side_resolved = 1;
    apply_lifecycle_event(snap, kLifecycleShieldOpen, nullptr, 1100);
    CHECK(snap.shield_modal_open == 1);
    CHECK(!player_can_issue_fast_action(snap));
    apply_lifecycle_event(snap, kLifecycleShieldDismiss, nullptr, 1200);
    CHECK(snap.shield_modal_open == 0);
    CHECK(player_can_issue_fast_action(snap));

    apply_lifecycle_event(snap, kLifecycleCombatEnd, nullptr, 1300);
    CHECK(snap.in_battle == 0 && snap.shield_modal_open == 0);

    apply_lifecycle_event(snap, kLifecycleCombatStart, reinterpret_cast<void *>(uintptr_t(0xDEF)), 1400);
    snap.sides[SIDE_PLAYER] = player_side();
    snap.sides[SIDE_OPPONENT] = opponent_side();
    snap.actor_side = SIDE_PLAYER;
    apply_lifecycle_event(snap, kLifecycleCombatExit, nullptr, 1500);
    CHECK(snap.in_battle == 0);
    CHECK(snap.shield_modal_open == 0);
    CHECK(snap.actor_side == SIDE_UNKNOWN);
    CHECK(snap.actor_side_resolved == 0);
    CHECK(snap.sides[SIDE_PLAYER].present == 0);
    CHECK(snap.sides[SIDE_PLAYER].current_energy == 0);
    CHECK(snap.sides[SIDE_PLAYER].attack_boost == 0);
    CHECK(snap.sides[SIDE_OPPONENT].present == 0);
    CHECK(snap.sides[SIDE_OPPONENT].current_energy == 0);
    CHECK(snap.sides[SIDE_PLAYER].side == SIDE_PLAYER);
    CHECK(snap.sides[SIDE_OPPONENT].side == SIDE_OPPONENT);

    // Published path: publish_shield_modal / publish_combat_lifecycle behave the same.
    reset_for_test();
    publish_combat_lifecycle(true, false, reinterpret_cast<void *>(uintptr_t(0x99)), 2000);
    publish_shield_modal(true, 2100);
    CombatSnapshot read{};
    CHECK(try_read_snapshot(read));
    CHECK(read.in_battle == 1 && read.shield_modal_open == 1);
    publish_combat_lifecycle(false, false, nullptr, 2200);
    CHECK(try_read_snapshot(read));
    CHECK(read.in_battle == 0 && read.shield_modal_open == 0);
}

static void test_swap_latch() {
    reset_for_test();
    CombatSnapshot snap = empty_snapshot();
    snap.valid = 1;
    snap.in_battle = 1;
    snap.tick_ms = 3000;
    snap.current_turn = 5;
    snap.sides[SIDE_PLAYER] = player_side();
    snap.sides[SIDE_PLAYER].swap_available_turn = 5;
    snap.sides[SIDE_OPPONENT] = opponent_side();

    SwapLatch latch{};
    update_swap_latch(latch, snap, SIDE_PLAYER);
    CHECK(latch.legal == 1);
    CHECK(latch.forced == 1);
    CHECK(latch.ko == 0);
    CHECK(forced_switch_pending(latch));
    CHECK(latch_allows_auto_swap(latch, snap, 3000));

    // Not yet available (swap_available_turn > current_turn).
    snap.sides[SIDE_PLAYER].swap_available_turn = 6;
    update_swap_latch(latch, snap, SIDE_PLAYER);
    CHECK(latch.legal == 0);
    CHECK(!latch_allows_auto_swap(latch, snap, 3000));

    // KO / active-faint guard: forced switch latched, but no voluntary auto-swap.
    snap.sides[SIDE_PLAYER].swap_available_turn = 5;
    snap.sides[SIDE_PLAYER].active_fainted = 1;
    snap.sides[SIDE_PLAYER].current_health = 0;
    update_swap_latch(latch, snap, SIDE_PLAYER);
    CHECK(latch.ko == 1);
    CHECK(latch.forced == 1);
    CHECK(latch.legal == 0);
    CHECK(forced_switch_pending(latch));
    CHECK(!latch_allows_auto_swap(latch, snap, 3000));

    // Stale snapshot suppresses swap even when the latch is legal.
    snap.sides[SIDE_PLAYER].active_fainted = 0;
    snap.sides[SIDE_PLAYER].current_health = 100;
    update_swap_latch(latch, snap, SIDE_PLAYER);
    CHECK(latch_allows_auto_swap(latch, snap, 3000));
    CHECK(!latch_allows_auto_swap(latch, snap, 3000 + kSnapshotMaxAgeMs + 1));

    // Shield modal open suppresses swap.
    snap.shield_modal_open = 1;
    CHECK(!latch_allows_auto_swap(latch, snap, 3000));
    snap.shield_modal_open = 0;

    // Opponent side latch never authorizes a player auto-swap.
    update_swap_latch(latch, snap, SIDE_OPPONENT);
    CHECK(!latch_allows_auto_swap(latch, snap, 3000));
    CHECK(latch_allows_auto_swap(latch, snap, 3000) == false);
    update_swap_latch(latch, snap, SIDE_UNKNOWN);
    CHECK(!latch_allows_auto_swap(latch, snap, 3000));
    clear_swap_latch(latch);
    CHECK(latch.side == SIDE_UNKNOWN && !forced_switch_pending(latch));
}

static void test_post_match_and_offsets() {
    reset_for_test();
    CHECK(!get_post_match_continue());
    for (int s = 0; s <= 5; ++s) {
        CHECK(!can_auto_continue_post_match(s));
        CHECK(post_match_decision(s) == kPostMatchHalt);
    }
    CHECK(set_post_match_continue(true));
    CHECK(get_post_match_continue());
    CHECK(post_match_decision(kRewardsGranted) == kPostMatchContinue);
    CHECK(post_match_decision(kNoRewards) == kPostMatchContinue);
    CHECK(post_match_decision(kRewardsEligible) == kPostMatchContinue);
    CHECK(post_match_decision(kMaxRewardsReceived) == kPostMatchBackoff);
    CHECK(post_match_decision(kPlayerBagFull) == kPostMatchBackoff);
    CHECK(post_match_decision(kRewardUnset) == kPostMatchHalt);
    CHECK(post_match_decision(99) == kPostMatchHalt);
    CHECK(can_auto_continue_post_match(1));
    CHECK(!can_auto_continue_post_match(2));
    CHECK(!can_auto_continue_post_match(3));
    CHECK(can_auto_continue_post_match(4));
    CHECK(can_auto_continue_post_match(5));
    CHECK(!can_auto_continue_post_match(0));

    CombatSnapshot snap = empty_snapshot();
    snap.reward_status = kRewardsEligible;
    CHECK(can_auto_continue_post_match(snap));
    snap.reward_status = kMaxRewardsReceived;
    CHECK(!can_auto_continue_post_match(snap));

    set_reward_status(kPlayerBagFull);
    CHECK(current_reward_status() == kPlayerBagFull);
    set_reward_status(123);
    CHECK(current_reward_status() == kRewardUnset);

    set_post_match_continue(false);
    CHECK(!can_auto_continue_post_match(kRewardsGranted));
    CHECK(post_match_decision(kPlayerBagFull) == kPostMatchHalt);
    set_post_match_continue(true);

    // Offset readers: CombatRematchProto RewardStatus +0x14, CombatRematch +0x30.
    alignas(8) unsigned char buf[0x100]{};
    int32_t status = kPlayerBagFull;
    std::memcpy(buf + kRematchProtoRewardStatus, &status, sizeof(status));
    uint64_t rematch_ptr = 0x1122334455667788ULL;
    std::memcpy(buf + kRematchProtoCombatRematch, &rematch_ptr, sizeof(rematch_ptr));
    int32_t actor_swap = 7;
    std::memcpy(buf + off::BattleActorState::kSwapAvailableTurn, &actor_swap, sizeof(actor_swap));
    int32_t proto_swap = 9;
    std::memcpy(buf + kProtoSwapAvailableTurn, &proto_swap, sizeof(proto_swap));
    RematchProtoView view{};
    CHECK(read_rematch_proto(buf, view));
    CHECK(view.present == 1);
    CHECK(view.reward_status == kPlayerBagFull);
    CHECK(view.reward_status_valid == 1);
    CHECK(view.has_combat_rematch == 1);
    CHECK(!read_rematch_proto(nullptr, view));
    CHECK(view.present == 0);
    int32_t turn = 0;
    CHECK(read_actor_swap_available_turn(buf, turn) && turn == 7);
    CHECK(read_actor_proto_swap_available_turn(buf, turn) && turn == 9);
    CHECK(!read_actor_swap_available_turn(nullptr, turn));
    CHECK(!read_actor_proto_swap_available_turn(nullptr, turn));
    CHECK(read_actor_swap_available_turn(buf, turn));  // +0x78 != proto +0x38
    CHECK(turn == 7 && turn != proto_swap);

    // Verified constants and the excluded ccb entries stay zero.
    CHECK(kProtoSwapAvailableTurn == 0x38);
    CHECK(kRematchProtoRewardStatus == 0x14);
    CHECK(kRematchProtoCombatRematch == 0x30);
    CHECK(kCcbIsLocalPlayerOffset == 0);
    CHECK(kCcbIsLocalPlayerRva == 0);
    CHECK(rva::BattleActorState::kGetActorId == 0x964EEB8ULL);
    CHECK(rva::CombatVNext::kExit == 0x96EBB60ULL);
    CHECK(rva::ShieldModal::kOpen == 0xABC70F4ULL);
    CHECK(rva::ShieldModal::kDismiss == 0xABC72ACULL);
    CHECK(off::BattleActorState::kRoster == 0x58);
    CHECK(off::BattlePokemonState::kCurrentEnergy == 0x60);
    CHECK(off::BattlePokemonVNext::kDefenseDecreaseBuffSfx == 0x50);
    CHECK(off::BattleTurnAction::kType == 0x78);
}

static void test_hook_bounds() {
    reset_for_test();
    CHECK(hook_rva_count() == 32);
    const uint64_t *rvas = hook_rvas();
    CHECK(rvas != nullptr);
    CHECK(rvas[0] == rva::CombatVNext::kStart);
    CHECK(rvas[4] == rva::CombatVNext::kExit);
    CHECK(rvas[5] == rva::ShieldModal::kOpen);
    CHECK(rvas[6] == rva::ShieldModal::kDismiss);
    // Manifest anchor parity: every verified 0.441.2 anchor is wired in the hook table.
    CHECK(kManifestAnchorCount == 24);
    for (size_t i = 0; i < kManifestAnchorCount; ++i) {
        bool found = false;
        for (size_t j = 0; j < hook_rva_count(); ++j) {
            if (rvas[j] == kManifestAnchorRvas[i]) found = true;
        }
        CHECK(found);
    }
    CHECK(rvas[8] == 0x96E8EF4ULL);
    CHECK(rvas[2] == 0x96EB83CULL);
    CHECK(rvas[29] == 0xB34A838ULL);
    CHECK(rvas[30] == rva::BattleTurnAction::kSetAttack);
    CHECK(rvas[31] == rva::BattleTurnAction::kSetShield);
    // No duplicate RVAs in the hook table.
    for (size_t i = 0; i < hook_rva_count(); ++i) {
        for (size_t j = i + 1; j < hook_rva_count(); ++j) CHECK(rvas[i] != rvas[j]);
    }

    const uintptr_t base = 0x700000000000ULL;
    CHECK(rva_in_module(rva::ShieldModal::kOpen, base, 0xAC00000ULL));
    CHECK(!rva_in_module(0xAC00000ULL, base, 0xAC00000ULL));
    CHECK(!rva_in_module(0xAC00000ULL - 4, base, 0xAC00000ULL));
    CHECK(!rva_in_module(0x10ULL, UINTPTR_MAX - 0x10, 0x100));
    CHECK(!rva_in_module(0x10ULL, 0, 0x100));
    CHECK(!rva_in_module(0x10ULL, base, 0));

    HookReport report{};
    validate_hook_table(base, 0x1000ULL, report);
    CHECK(report.module_found == 1);
    CHECK(report.hook_count == 32);
    CHECK(report.out_of_range_count == 32);
    CHECK(report.armed_count == 0);
    CHECK(report.hooks_armed == 0);

    validate_hook_table(base, 0xC000000ULL, report);
    CHECK(report.module_found == 1);
    CHECK(report.hook_count == 32);
    CHECK(report.out_of_range_count == 0);
    CHECK(report.armed_count == 0);
    CHECK(report.hooks_armed == 0);

    // On the host there is no libil2cpp.so mapping, so registration must refuse to arm.
    uintptr_t lo = 0, hi = 0;
    const bool mapped = resolve_libil2cpp_mapping(lo, hi);
    CHECK(!mapped);
    CHECK(!register_dobby_hooks());
    CHECK(!register_dobby_hooks());  // std::call_once: idempotent, single installer
    CHECK(!hooks_armed());
    CHECK(hook_report().module_found == 0 || mapped);
    CHECK(hook_report().armed_count == 0);
    CHECK(hook_report().backend_available == 0);
    // unregister re-arms the once guard so a later attempt can run again.
    unregister_hooks();
    CHECK(!hooks_armed());
    CHECK(hook_report().hook_count == 0);
    CHECK(!register_dobby_hooks());
    CHECK(!hooks_armed());
    reset_for_test();
    CHECK(!hooks_armed());
    CHECK(!register_dobby_hooks());
    CHECK(!hooks_armed());
}

static void test_owner_tick_telemetry() {
    reset_for_test();
    pgr_gbl::Telemetry t{};
    t.valid = 1;
    t.combat_active = 1;
    t.hp = 80;
    t.max_hp = 100;
    t.energy = 25;
    t.shields = 1;
    t.active_dex = 1;
    t.active_type[0] = 3;
    t.active_type[1] = 0;
    t.active_attack = 180.0;
    t.active_defense = 150.0;
    t.active_fast_type = 1;
    t.active_fast_power = 5;
    t.active_fast_energy = 8;
    t.active_fast_ms = 500;
    t.active_charge_type[0] = 2;
    t.active_charge_power[0] = 50;
    t.active_charge_energy[0] = 35;
    t.active_charge_ms[0] = 2000;
    t.switch_timer_ms = 0;
    t.foe_hp = 90;
    t.foe_max_hp = 90;
    t.foe_energy = 75;
    t.foe_shields = 2;
    t.foe_dex = 4;
    t.foe_type[0] = 9;
    t.foe_fast_type = 1;
    t.foe_fast_power = 5;
    t.foe_fast_energy = 8;
    t.foe_fast_ms = 500;
    g_test_telemetry = t;

    pgr_sbg::pgr_sbg_tick(1, nullptr);
    CombatSnapshot read{};
    CHECK(try_read_snapshot(read));
    CHECK(read.valid == 1);
    CHECK(read.in_battle == 1);
    CHECK(read.actor_side == SIDE_PLAYER);
    CHECK(read.hooks_armed == 0);  // host: no libil2cpp mapping
    CHECK(read.sides[SIDE_PLAYER].present == 1);
    CHECK(read.sides[SIDE_PLAYER].side == SIDE_PLAYER);
    CHECK(read.sides[SIDE_PLAYER].current_energy == 25);
    CHECK(read.sides[SIDE_PLAYER].current_health == 80);
    CHECK(read.sides[SIDE_PLAYER].remaining_shields == 1);
    CHECK(read.sides[SIDE_PLAYER].can_issue_fast_action == 1);
    CHECK(read.sides[SIDE_PLAYER].fast.energy_delta == 8);
    CHECK(read.sides[SIDE_PLAYER].charged[0].energy_delta == 35);
    CHECK(read.sides[SIDE_PLAYER].swap_available_turn == read.current_turn);
    CHECK(read.sides[SIDE_OPPONENT].present == 1);
    CHECK(read.sides[SIDE_OPPONENT].side == SIDE_OPPONENT);
    CHECK(read.sides[SIDE_OPPONENT].current_energy == 75);
    CHECK(read.sides[SIDE_OPPONENT].current_health == 90);
    CHECK(read.sides[SIDE_OPPONENT].remaining_shields == 2);
    CHECK(read.sides[SIDE_OPPONENT].can_issue_fast_action == 0);
    CHECK(player_can_issue_fast_action(read));
    CHECK(side_of_actor(read, 0) == SIDE_PLAYER);

    // Switch timer active pushes the player's swap gate one turn ahead.
    reset_for_test();
    t.switch_timer_ms = 45000;
    g_test_telemetry = t;
    pgr_sbg::pgr_sbg_tick(1, nullptr);
    CHECK(try_read_snapshot(read));
    CHECK(read.sides[SIDE_PLAYER].swap_available_turn == read.current_turn + 1);

    // No telemetry and no hooks: snapshot is not in battle.
    reset_for_test();
    g_test_telemetry = pgr_gbl::Telemetry{};
    pgr_sbg::pgr_sbg_tick(1, nullptr);
    CHECK(try_read_snapshot(read));
    CHECK(read.in_battle == 0);
    g_test_telemetry = pgr_gbl::Telemetry{};
}

static void test_cold_predictor() {
    using namespace pgr_sbg::cold;
    reset_for_test();
    CHECK(fast_move_duration_ms(1) == 500);
    CHECK(fast_move_duration_ms(5) == 2500);
    CHECK(fast_move_duration_ms(0) == 500);
    CHECK(fast_move_duration_ms(99) == 2500);
    CHECK(fast_move_turns(500) == 1);
    CHECK(fast_move_turns(1000) == 2);
    CHECK(fast_move_turns(1500) == 3);
    CHECK(fast_move_turns(2000) == 4);
    CHECK(fast_move_turns(2500) == 5);
    CHECK(fast_move_turns(0) == 1);
    CHECK(fast_move_turns(9999) == 5);
    CHECK(kFastMoveTurnCount == 5);

    int32_t costs[2] = {35, 60};
    EnergyProjection ep = project_energy(30, 8, 1000, costs, 2, 1);
    CHECK(ep.valid == 1);
    CHECK(ep.turns == 1 && ep.fast_moves == 1 && ep.duration_ms == 500);
    CHECK(ep.energy_before == 30 && ep.energy_gain == 8 && ep.energy_after == 38);
    CHECK(ep.charged_ready == 1 && ep.charged_index == 0 && ep.charged_cost == 35);
    ep = project_energy(30, 8, 1000, costs, 2, 5);
    CHECK(ep.energy_after == 70 && ep.charged_ready == 1 && ep.charged_index == 0);
    ep = project_energy(10, 8, 1000, costs, 2, 1);
    CHECK(ep.charged_ready == 0 && ep.charged_index == 0xFF);
    ep = project_energy(0, 0, 0, nullptr, 0, 1);
    CHECK(ep.valid == 0);

    CombatSnapshot snap = empty_snapshot();
    snap.valid = 1;
    snap.in_battle = 1;
    snap.tick_ms = 20000;
    snap.current_turn = 4;
    snap.actor_side = SIDE_PLAYER;
    snap.sides[SIDE_PLAYER] = player_side();
    snap.sides[SIDE_PLAYER].current_energy = 30;
    snap.sides[SIDE_PLAYER].can_issue_fast_action = 1;
    snap.sides[SIDE_PLAYER].attack_stat = 180.0;
    snap.sides[SIDE_PLAYER].fast.duration_ms = 500;  // 1-turn fast move for the cold projection
    snap.sides[SIDE_PLAYER].swap_available_turn = 4;
    snap.sides[SIDE_OPPONENT] = opponent_side();
    snap.sides[SIDE_OPPONENT].attack_stat = 160.0;
    snap.sides[SIDE_OPPONENT].present = 1;
    publish_snapshot(snap);

    ep = project_energy(snap, SIDE_PLAYER, 1);
    CHECK(ep.side == SIDE_PLAYER && ep.energy_after == 38 && ep.charged_index == 0);
    ep = project_energy(snap, SIDE_OPPONENT, 1);
    CHECK(ep.side == SIDE_OPPONENT && ep.valid == 0);
    ep = project_energy(snap, SIDE_UNKNOWN, 1);
    CHECK(ep.valid == 0 && ep.side == SIDE_UNKNOWN);

    CHECK(cmp_tie_break(200.0, 150.0, false) == kCmpPlayerWins);
    CHECK(cmp_tie_break(150.0, 200.0, true) == kCmpOpponentWins);
    CHECK(cmp_tie_break(150.0, 150.0, true) == kCmpPlayerWins);
    CHECK(cmp_tie_break(150.0, 150.0, false) == kCmpTie);
    CHECK(cmp_tie_break(0.0, 0.0, true) == kCmpPlayerWins);
    CHECK(cmp_tie_break(snap, false) == kCmpPlayerWins);
    CHECK(cmp_tie_break(snap, true) == kCmpPlayerWins);

    // Cold HoloPokemonMoveExt table refresh: ids only, no game lookup in the hook path.
    HoloMoveExtRow rows[2] = {{7, 1, 12, 10, 500}, {8, 4, 70, 55, 2300}};
    HoloMoveExtTable table{rows, 2};
    CHECK(find_holo_move_ext(table, 7) == &rows[0]);
    CHECK(find_holo_move_ext(table, 8) == &rows[1]);
    CHECK(find_holo_move_ext(table, 9) == nullptr);
    CHECK(find_holo_move_ext(HoloMoveExtTable{nullptr, 0}, 7) == nullptr);
    snap.sides[SIDE_PLAYER].fast.id = 7;
    snap.sides[SIDE_PLAYER].fast.known = 0;
    snap.sides[SIDE_PLAYER].charged[0].id = 8;
    snap.sides[SIDE_PLAYER].charged[0].known = 0;
    CHECK(apply_move_ext_cold(snap, SIDE_PLAYER, table));
    CHECK(snap.sides[SIDE_PLAYER].fast.known == 1);
    CHECK(snap.sides[SIDE_PLAYER].fast.energy_delta == 10);
    CHECK(snap.sides[SIDE_PLAYER].fast.duration_ms == 500);
    CHECK(snap.sides[SIDE_PLAYER].charged[0].known == 1);
    CHECK(snap.sides[SIDE_PLAYER].charged[0].power == 70);
    CHECK(!apply_move_ext_cold(snap, SIDE_UNKNOWN, table));

    // pvp_rank enrichment (cold) resolves a real snapshot species.
    int species_index = -1;
    int species_dex = 0;
    for (int i = 0; i < pgr_pvp::species_count(); ++i) {
        if (!pgr_pvp::species_base(i)) continue;
        species_index = i;
        species_dex = pgr_pvp::species_dex(i);
        break;
    }
    CHECK(species_index >= 0 && species_dex > 0);
    CombatSide cold_side{};
    cold_side.side = SIDE_PLAYER;
    cold_side.present = 1;
    cold_side.species_id = species_dex;
    cold_side.attack_iv = 15;
    cold_side.defense_iv = 15;
    cold_side.stamina_iv = 15;
    RankEnrichment rank = enrich_pvp_rank(cold_side, 0, 4096);
    CHECK(rank.available == 1);
    CHECK(rank.rank >= 1 && rank.rank <= 4096);
    CHECK(rank.cp > 0 && rank.kept == 1);
    CHECK(rank.species_index == species_index);
    CHECK(enrich_pvp_rank(cold_side, 3, 4096).available == 0);  // invalid league
    cold_side.attack_iv = 16;
    CHECK(enrich_pvp_rank(cold_side, 0, 4096).available == 0);
    cold_side.attack_iv = 15;
    CHECK(enrich_pvp_rank(cold_side, 0, 1).kept == (rank.rank <= 1 ? 1 : 0));

    // Static PvP priors + move_buffs.json wired into the cold predictor.
    {
        using namespace pgr_gbl_predict;
        PriorLookup lookup;
        CHECK(std::strcmp(lookup.resolve_key(25, 13, 0), "dex:25[13/0]") == 0);
        CHECK(std::strcmp(lookup.resolve_key(25, 0, 0), "dex:25") == 0);  // base fallback before typing
        lookup.note_typing(13, 0);
        CHECK(std::strcmp(lookup.resolve_key(25, 0, 0), "dex:25[13/0]") == 0);  // 0/0 inherits
        CHECK(std::strcmp(lookup.resolve_key(6, 10, 3), "dex:6[10/3]") == 0);
        lookup.reset();
        CHECK(std::strcmp(lookup.resolve_key(25, 0, 0), "dex:25") == 0);  // base fallback
        CHECK(std::strcmp(lookup.resolve_key(99999, 0, 0), "*") == 0);  // generic fallback
        const double thunderbolt = lookup.probability(25, 13, 0, "THUNDERBOLT");
        CHECK(thunderbolt > 0.19 && thunderbolt < 0.20);
        PriorMoveProb moves[kPriorMaxMoves];
        const int count = lookup.distribution(25, 13, 0, moves, kPriorMaxMoves);
        CHECK(count == 5);
        double sum = 0.0;
        for (int i = 0; i < count; ++i) {
            CHECK(moves[i].probability >= kPriorFloor - 1e-12);
            sum += moves[i].probability;
        }
        CHECK(std::fabs(sum - 1.0) < 1e-9);
        // Generic fallback is also floored and normalized.
        const int generic_count = lookup.distribution(99999, 0, 0, moves, kPriorMaxMoves);
        CHECK(generic_count > 100);
        double generic_sum = 0.0;
        for (int i = 0; i < generic_count; ++i) {
            CHECK(moves[i].probability >= kPriorFloor - 1e-12);
            generic_sum += moves[i].probability;
        }
        CHECK(std::fabs(generic_sum - 1.0) < 1e-9);
        CHECK(move_buff("ACID_SPRAY") != nullptr && move_buff("ACID_SPRAY")->target == 1 &&
              move_buff("ACID_SPRAY")->def_delta == -2);
        CHECK(move_buff_bits("ACID_SPRAY") == kMoveBuffDefDown);
        CHECK(move_buff_bits("POWER_UP_PUNCH") == kMoveBuffAtkUp);
        CHECK(move_buff_bits("TACKLE") == 0);
        CHECK(move_meta("AQUA_TAIL") != nullptr && move_meta("AQUA_TAIL")->energy_cost == 35.0);
        CHECK(prior_tie_break_bonus("AQUA_TAIL") != 0.0);
        CHECK(prior_tie_break_bonus("AQUA_TAIL", true) == 0.0);

        // Cold helper weights (", x10000 -> 1..10000) and static buff masks.
        CHECK(static_buff_mask_cold("ACID_SPRAY") == kMoveBuffDefDown);
        CHECK(static_buff_mask_cold("POWER_UP_PUNCH") == kMoveBuffAtkUp);
        CHECK(static_buff_mask_cold("NO_SUCH_MOVE") == 0);
        const int32_t weight = prior_weight_for_move_cold(25, 13, 0, "THUNDERBOLT");
        CHECK(weight >= 1942 && weight <= 1945);
        PriorLookup session;
        session.note_typing(13, 0);
        CHECK(prior_weight_for_move_cold(25, 0, 0, "THUNDERBOLT", &session) == weight);
        CHECK(prior_weight_for_move_cold(25, 13, 0, "ACID_SPRAY") == 0);
        CHECK(prior_weight_for_move_cold(99999, 0, 0, "STRUGGLE") > 0);

        FoeMovePredictor fp{};
        reset_foe_move_predictor(fp);
        CHECK(set_foe_move_candidate(fp, 0, 101, 55, 90, 1, 0));
        CHECK(set_foe_move_candidate(fp, 1, 102, 45, 20, 1, 0));
        const char *names[] = {"THUNDERBOLT", "ACID_SPRAY"};
        CHECK(seed_foe_prior_cold(fp, 25, 13, 0, names) == 1);
        CHECK(fp.prior_weights[0] >= 1942 && fp.prior_weights[0] <= 1945);
        CHECK(fp.candidate_buff_mask[0] == 0 && fp.candidate_buff_mask[1] == kMoveBuffDefDown);

        // apply_move_settings_to_predictor_cold accepts the cold name/dex/typing hookup:
        // prior weight is seeded and a proto with no buffs falls back to move_buffs.json.
        uint8_t proto[0x40] = {};
        const int32_t move_id = 103, power = 20, turns = 1, energy_delta = -45;
        void *no_buffs = nullptr;
        std::memcpy(proto + off::CombatMoveSettingsProto::kUniqueId, &move_id, sizeof(move_id));
        std::memcpy(proto + off::CombatMoveSettingsProto::kPower, &power, sizeof(power));
        std::memcpy(proto + off::CombatMoveSettingsProto::kDurationTurns, &turns, sizeof(turns));
        std::memcpy(proto + off::CombatMoveSettingsProto::kEnergyDelta, &energy_delta, sizeof(energy_delta));
        std::memcpy(proto + off::CombatMoveSettingsProto::kBuffs, &no_buffs, sizeof(no_buffs));
        reset_foe_move_predictor(fp);
        CHECK(apply_move_settings_to_predictor_cold(fp, 0, proto, false, "ACID_SPRAY", 25, 13, 0));
        CHECK(fp.candidate_count == 1 && fp.candidate_move_ids[0] == 103);
        CHECK(fp.candidate_costs[0] == 45 && fp.candidate_power[0] == 20);
        CHECK(fp.candidate_buff_mask[0] == kMoveBuffDefDown);
        // Restore settings path keeps the static buff mask when the same move refreshes.
        set_foe_move_candidate(fp, 0, 103, 45, 20, 1, 0);
        CHECK(fp.candidate_buff_mask[0] == kMoveBuffDefDown);
        // Known prior name seeds prior_weights through the same settings entry point.
        uint8_t proto2[0x40] = {};
        const int32_t move_id2 = 104, power2 = 80, cost2 = -50;
        std::memcpy(proto2 + off::CombatMoveSettingsProto::kUniqueId, &move_id2, sizeof(move_id2));
        std::memcpy(proto2 + off::CombatMoveSettingsProto::kPower, &power2, sizeof(power2));
        std::memcpy(proto2 + off::CombatMoveSettingsProto::kDurationTurns, &turns, sizeof(turns));
        std::memcpy(proto2 + off::CombatMoveSettingsProto::kEnergyDelta, &cost2, sizeof(cost2));
        std::memcpy(proto2 + off::CombatMoveSettingsProto::kBuffs, &no_buffs, sizeof(no_buffs));
        CHECK(apply_move_settings_to_predictor_cold(fp, 1, proto2, false, "THUNDERBOLT", 25, 13, 0));
        CHECK(fp.prior_weights[1] >= 1942 && fp.prior_weights[1] <= 1945);
    }

    // Full cold evaluation reads the seqlock and enriches outside any hook.
    set_post_match_continue(true);
    set_reward_status(kRewardsEligible);
    snap.sides[SIDE_PLAYER] = player_side();
    snap.sides[SIDE_PLAYER].current_energy = 30;
    snap.sides[SIDE_PLAYER].can_issue_fast_action = 1;
    snap.sides[SIDE_PLAYER].attack_stat = 180.0;
    snap.sides[SIDE_PLAYER].fast.duration_ms = 500;  // 1-turn fast move
    snap.sides[SIDE_PLAYER].swap_available_turn = snap.current_turn;
    snap.sides[SIDE_OPPONENT] = opponent_side();
    snap.sides[SIDE_OPPONENT].attack_stat = 160.0;
    snap.reward_status = kRewardsEligible;
    snap.post_match_window = 1;
    publish_snapshot(snap);
    ColdEvaluation eval = evaluate_cold(20010, kSnapshotMaxAgeMs, 0, 4096);
    CHECK(eval.valid == 1);
    CHECK(eval.stale == 0);
    CHECK(eval.frame_seq == current_frame_seq());
    CHECK(eval.player_can_act == 1);
    CHECK(eval.projection.side == SIDE_PLAYER);
    CHECK(eval.projection.energy_after == 38);
    CHECK(eval.cmp == kCmpPlayerWins);
    CHECK(eval.post_match == kPostMatchContinue);
    CHECK(eval.auto_swap_allowed == 1);
    CHECK(eval.latch.legal == 1);

    ColdEvaluation stale = evaluate_cold(20000 + kSnapshotMaxAgeMs + 1, kSnapshotMaxAgeMs, 0, 4096);
    CHECK(stale.stale == 1);
    CHECK(stale.player_can_act == 0);
    CHECK(stale.auto_swap_allowed == 0);

    set_reward_status(kMaxRewardsReceived);
    snap.reward_status = kMaxRewardsReceived;
    publish_snapshot(snap);
    ColdEvaluation backoff = evaluate_cold(20020, kSnapshotMaxAgeMs, 0, 4096);
    CHECK(backoff.post_match == kPostMatchBackoff);
    set_post_match_continue(false);
}

static int g_reset_enter = 0, g_reset_end = 0, g_reset_exit = 0;
static void on_lifecycle_reset(LifecycleResetKind kind) noexcept {
    if (kind == kResetEnterState) ++g_reset_enter;
    else if (kind == kResetEndCombatBattle) ++g_reset_end;
    else if (kind == kResetExitState) ++g_reset_exit;
}

static void test_trace_predictor_and_callbacks() {
    reset_for_test();
    clear_lifecycle_reset_callbacks_for_test();
    g_reset_enter = g_reset_end = g_reset_exit = 0;
    CHECK(register_lifecycle_reset_callback(&on_lifecycle_reset));
    CHECK(!register_lifecycle_reset_callback(nullptr));
    CombatSnapshot s = empty_snapshot();
    apply_lifecycle_event(s, kLifecycleEnterState, reinterpret_cast<void *>(0x1234), 1000);
    CHECK(s.in_battle == 1 && s.tick_ms == 1000 && g_reset_enter == 1);
    apply_lifecycle_event(s, kLifecycleWaitForOpponent, nullptr, 1200);
    CHECK(read_combat_trace().wait_opponent_since_ms == 1200);
    int32_t stuck = 0;
    CHECK(!is_combat_state_stuck(1200 + kWaitOpponentStuckMs - 1, stuck));
    CHECK(is_combat_state_stuck(1200 + kWaitOpponentStuckMs, stuck) && stuck == 1);
    clear_wait_opponent_trace();
    CHECK(read_combat_trace().wait_opponent_since_ms == 0 && !is_combat_state_stuck(1500, stuck));
    // Entered battle state stuck (no WaitForOpponentVNext stamp).
    apply_lifecycle_event(s, kLifecycleEnterState, nullptr, 5000);
    CHECK(!is_combat_state_stuck(5000 + kBattleStateStuckMs - 1, stuck));
    CHECK(is_combat_state_stuck(6000 + kBattleStateStuckMs, stuck) && stuck == 2);
    apply_observation_result(kLifecycleVerifyEligibility, 0, 7000);
    apply_observation_result(kLifecycleGetFirstBrokenCondition, 2, 7100);
    CombatTrace tr = read_combat_trace();
    CHECK(tr.verify_eligibility == 0 && tr.verify_eligibility_ms == 7000);
    CHECK(tr.broken_condition == 2 && tr.broken_condition_ms == 7100);
    apply_lifecycle_event(s, kLifecycleCompleteBattle, nullptr, 8000);
    tr = read_combat_trace();
    CHECK(tr.complete_last_ms == 8000 && tr.complete_hits == 1);
    apply_lifecycle_event(s, kLifecycleCombatEnd, nullptr, 9000);
    CHECK(g_reset_end == 1 && read_combat_trace().state_end_ms == 9000);
    apply_lifecycle_event(s, kLifecycleCombatExit, nullptr, 9500);
    CHECK(g_reset_exit == 1 && read_combat_trace().state_exit_ms == 9500);
    clear_lifecycle_reset_callbacks_for_test();

    // POD foe move predictor: fixed candidates, energy-delta narrowing, bait/nuke role.
    FoeMovePredictor p;
    reset_foe_move_predictor(p);
    CHECK(!p.valid && p.last_role == kFoeRoleUnknown && foe_predictor_bait_x100(p) == 100);
    CHECK(set_foe_move_candidate(p, 0, 11, 35, 45, 2, 0));   // bait
    CHECK(set_foe_move_candidate(p, 1, 22, 55, 120, 1, 0));  // nuke
    CHECK(!set_foe_move_candidate(p, 0, 0, 10, 10, 1, 0));
    CHECK(!set_foe_move_candidate(p, 4, 33, 10, 10, 1, 0));
    CHECK(p.valid && p.candidate_count == 2);
    observe_foe_energy_pod(p, 60, 8, 2, 120, 100);  // high shields/hp -> bait
    CHECK(p.last_role == kFoeRoleBait && foe_predictor_bait_x100(p) == 150);
    observe_foe_energy_pod(p, 60, 8, 1, 120, 30);   // low hp -> nuke
    CHECK(p.last_role == kFoeRoleNuke && foe_predictor_bait_x100(p) == 60);
    p.last_predicted_slot = 1;
    record_foe_prediction_result(p, 22);
    CHECK(p.pred_hits == 1 && (p.seen_mask & 2u));
    record_foe_prediction_result(p, 11);
    CHECK(p.pred_misses == 1 && (p.seen_mask & 1u));
    // Energy delta 35 (60 -> 25) matches only slot 0 and rules out slot 1.
    observe_foe_energy_pod(p, 25, 8, 1, 120, 100);
    CHECK(p.observed_casts == 1 && (p.seen_mask & 1u) && (p.ruled_out_mask & 2u));
    reset_match_foe_predictor();
    FoeMovePredictor read{};
    read_match_foe_predictor(read);
    CHECK(!read.valid && read.pred_hits == 0);
    reset_for_test();
}

static void test_match_ledger_and_trace_wiring() {
    reset_for_test();
    alignas(8) unsigned char actor[0x100]{};
    int32_t party = 424242;
    int32_t swap_turn = 9;
    std::memcpy(actor + off::BattleActorState::kPartyId, &party, sizeof(party));
    std::memcpy(actor + off::BattleActorState::kSwapAvailableTurn, &swap_turn, sizeof(swap_turn));
    handle_observation(kObsUpdateActorFromProto, 0, reinterpret_cast<uintptr_t>(actor), 0);
    CombatTrace tr = read_combat_trace();
    CHECK(tr.party_id == 424242);
    CHECK(tr.swap_available_turn == 9);
    // Local actor shield count (matching PartyId) is captured; a different party is ignored.
    handle_observation(kObsRemainingCombatShields, 2, reinterpret_cast<uintptr_t>(actor), 0);
    CHECK(read_combat_trace().remaining_shields == 2);
    alignas(8) unsigned char foe_actor[0x100]{};
    int32_t foe_party = 777;
    std::memcpy(foe_actor + off::BattleActorState::kPartyId, &foe_party, sizeof(foe_party));
    handle_observation(kObsRemainingCombatShields, 0, reinterpret_cast<uintptr_t>(foe_actor), 0);
    CHECK(read_combat_trace().remaining_shields == 2);
    // BattlePokemonState.CurrentShields (+0x6C).
    alignas(8) unsigned char pstate[0x100]{};
    int32_t current_shields = 1;
    std::memcpy(pstate + off::BattlePokemonState::kCurrentShields, &current_shields,
                sizeof(current_shields));
    handle_observation(kObsUpdatePokemonFromProto, 0, reinterpret_cast<uintptr_t>(pstate), 0);
    CHECK(read_combat_trace().current_shields == 1);
    // BattleTurnAction.Turn (+0x70) from SetAttack/SetShield, monotonic max.
    alignas(8) unsigned char action[0x100]{};
    int32_t turn = 12;
    std::memcpy(action + off::BattleTurnAction::kTurn, &turn, sizeof(turn));
    handle_observation(kObsSetAttack, 0, reinterpret_cast<uintptr_t>(action), 0);
    CHECK(read_combat_trace().current_turn == 12);
    turn = 11;
    std::memcpy(action + off::BattleTurnAction::kTurn, &turn, sizeof(turn));
    handle_observation(kObsSetShield, 0, reinterpret_cast<uintptr_t>(action), 0);
    CHECK(read_combat_trace().current_turn == 12);

    // EnterState opens a fresh ledger; EndCombatBattle finalizes party_id, turns,
    // cmp_wins and the POD predictor hits/misses BEFORE the predictor reset.
    CombatSnapshot s = empty_snapshot();
    apply_lifecycle_event(s, kLifecycleEnterState, nullptr, 1000);
    handle_observation(kObsUpdateActorFromProto, 0, reinterpret_cast<uintptr_t>(actor), 0);
    handle_observation(kObsSetAttack, 0, reinterpret_cast<uintptr_t>(action), 0);  // turn 11
    CHECK(set_foe_move_candidate(g_foe_predictor, 0, 11, 35, 45, 2, 0));
    CHECK(set_foe_move_candidate(g_foe_predictor, 1, 22, 55, 120, 1, 0));
    g_foe_predictor.pred_hits = 4;
    g_foe_predictor.pred_misses = 3;
    note_match_ledger(12, 2);
    apply_lifecycle_event(s, kLifecycleCombatEnd, nullptr, 9000);
    MatchLedger ledger{};
    read_match_ledger(ledger);
    CHECK(ledger.valid == 1 && ledger.ended == 1);
    CHECK(ledger.party_id == 424242);
    CHECK(ledger.turns == 12);
    CHECK(ledger.cmp_wins == 2);
    CHECK(ledger.pred_hits == 4 && ledger.pred_misses == 3);
    FoeMovePredictor fp{};
    read_match_foe_predictor(fp);
    CHECK(fp.pred_hits == 0 && fp.pred_misses == 0 && !fp.valid);
    read_match_ledger(ledger);
    CHECK(ledger.pred_hits == 4 && ledger.pred_misses == 3);
    MatchLedger bridge{};
    CHECK(pgr_sbg::pgraz_sbg_read_match_ledger(&bridge, int(sizeof(bridge))));
    CHECK(bridge.party_id == 424242 && bridge.turns == 12 && bridge.cmp_wins == 2);
    CHECK(!pgr_sbg::pgraz_sbg_read_match_ledger(&bridge, 4));
    // ExitState keeps the finalized numbers (finalize is idempotent).
    apply_lifecycle_event(s, kLifecycleCombatExit, nullptr, 9500);
    read_match_ledger(ledger);
    CHECK(ledger.party_id == 424242 && ledger.pred_hits == 4 && ledger.ended == 1);
    reset_match_ledger();
    read_match_ledger(ledger);
    CHECK(ledger.party_id == 0 && ledger.turns == 0 && ledger.valid == 0);
    reset_for_test();
}

void test_move_buff_mask() {
    using namespace pgr_sbg;
    CHECK(move_buff_mask_from_deltas(0, 0, 0, 0) == 0);
    CHECK(move_buff_mask_from_deltas(1, 0, 0, 0) == kMoveBuffAtkUp);
    CHECK(move_buff_mask_from_deltas(0, 0, -1, 0) == kMoveBuffAtkDown);
    CHECK(move_buff_mask_from_deltas(0, -1, 0, 0) == kMoveBuffDefDown);
    CHECK(move_buff_mask_from_deltas(0, 0, 0, 1) == kMoveBuffDefUp);
    CHECK(move_buff_mask_from_deltas(0, 0, -2, 1) == (kMoveBuffAtkDown | kMoveBuffDefUp));
    CHECK(pgr_sbg::off::CombatMoveSettingsProto::kModifier == 0x38);
    CHECK(pgr_sbg::off::CombatMoveSettingsProto::kType == 0x14);
    CHECK(pgr_sbg::off::MoveModifierProto::kModifier == 0x38);
    CHECK(pgr_sbg::off::MoveModifierProto::kVsEffect == 0xA0);
    CHECK(pgr_sbg::off::ModifierCondition::kCondition == 0x10);
    CHECK(pgr_sbg::off::MoveModifierMode::kFirst == 11 && pgr_sbg::off::MoveModifierMode::kLast == 14);
    CHECK(pgr_sbg::off::PokemonProtoFields::kMove2 == 0x2C);
    CHECK(pgr_sbg::off::PokemonProtoFields::kMove3 == 0x30);
    CHECK(pgr_sbg::off::BattlePartyState::kCombatLeagueTemplateId == 0x50);
    CHECK(pgr_sbg::off::Confirmed04412::kNpcCombatStarterTypeDefIndex == 6357);
    CHECK(pgr_sbg::off::Confirmed04412::kStartNpcCombatSlot == 6288);
    CHECK(pgr_sbg::off::Confirmed04412::kNpcCombatStateTypeDefIndex == 6297);
    CHECK(pgr_sbg::off::Confirmed04412::kNpcCombatResolveStateTypeDefIndex == 6062);
    CHECK(pgr_sbg::off::Confirmed04412::kCombatMoveSettingsProtoTypeDefIndex == 16223);
    CHECK(pgr_sbg::off::Confirmed04412::kCombatMoveBuffsProtoTypeDefIndex == 16220);
    CHECK(pgr_sbg::off::Confirmed04412::kHoloPokemonMoveTypeDefIndex == 17137);
    CHECK(pgr_sbg::off::Confirmed04412::kCombatLeagueProtoTypeDefIndex == 18718);
    // Refreshing the same candidate keeps its cold-seeded buff mask/chance; a new move resets.
    FoeMovePredictor fp{};
    reset_foe_move_predictor(fp);
    CHECK(set_foe_move_candidate(fp, 0, 77, 50, 90, 2, 0));
    fp.candidate_buff_mask[0] = kMoveBuffAtkUp;
    fp.buff_activation_chance[0] = 100;
    CHECK(set_foe_move_candidate(fp, 0, 77, 55, 100, 2, 0));
    CHECK(fp.candidate_buff_mask[0] == kMoveBuffAtkUp && fp.buff_activation_chance[0] == 100);
    CHECK(set_foe_move_candidate(fp, 0, 78, 50, 90, 2, 0));
    CHECK(fp.candidate_move_ids[0] == 77 && fp.candidate_buff_mask[0] == kMoveBuffAtkUp);
    CHECK(fp.candidate_move_ids[1] == 78 && fp.candidate_buff_mask[1] == 0 &&
          fp.buff_activation_chance[1] == 0);
}

int main() {
    test_move_buff_mask();
    test_snapshot_and_seqlock();
    test_staleness_watchdog();
    test_side_tagging_and_isolation();
    test_lifecycle_and_exit_reset();
    test_swap_latch();
    test_post_match_and_offsets();
    test_hook_bounds();
    test_owner_tick_telemetry();
    test_cold_predictor();
    test_trace_predictor_and_callbacks();
    test_match_ledger_and_trace_wiring();
    if (failures) {
        std::printf("FAIL smart_battle_gen: %d failure(s)\n", failures);
        return 1;
    }
    std::puts("PASS smart_battle_gen: snapshot seqlock, staleness, side tagging, swap latch, "
              "post-match gating, RVA bounds and cold predictor");
    return 0;
}
