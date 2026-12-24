#include "battle_tactics.h"
#include <cstdio>
#include <string>

using namespace pgr_tactics;

namespace {
enum { NORMAL = 1, FIGHTING, FLYING, POISON, GROUND, ROCK, BUG, GHOST, STEEL, FIRE, WATER, GRASS, ELECTRIC, PSYCHIC, ICE, DRAGON, DARK, FAIRY };
int failures = 0;
void check(bool ok, const char *what) {
    if (!ok) { std::printf("FAIL %s\n", what); ++failures; }
}
Move move(int type, double power, double energy, double seconds = 2.0, bool charged = true) {
    Move m; m.type = type; m.power = power; m.energy = energy; m.seconds = seconds; m.charged = charged; m.known = true; return m;
}
Side side(int t1, int t2, int hp, double atk = 200, double def = 150) {
    Side s; s.type[0] = t1; s.type[1] = t2; s.attack = atk; s.defense = def; s.hp = hp; s.max_hp = hp; s.energy = 0; s.shields = 0; s.known = true;
    s.fast = move(t1, 10, 8, 1.0, false);
    return s;
}
}

int main() {
    // A water Pokemon against a fire boss, with Hydro Pump (water, 130/100) and Surf (water, 65/50) and
    // Ice Beam (ice, 90/55: not very effective against fire).
    Side me = side(WATER, 0, 150), boss = side(FIRE, 0, 10000);
    me.energy = 60;
    const Move hydro = move(WATER, 130, 100), surf = move(WATER, 65, 50), ice = move(ICE, 90, 55);

    // Raid: only Ice Beam is ready; Surf (much better per energy) is not: keep fast attacking.
    {
        Option o[2] = {{ice, true}, {surf, false}};
        Choice c = choose_charge(kPve, o, 2, me, boss);
        check(c.index == -1, "raid waits for the clearly better move");
    }
    // ... unless the energy is full.
    {
        Side full = me; full.energy = 100;
        Option o[2] = {{ice, true}, {surf, false}};
        check(choose_charge(kPve, o, 2, full, boss).index == 0, "raid fires when energy is full");
    }
    // ... or the attacker is about to faint.
    {
        Side weak = me; weak.hp = 5;
        Option o[2] = {{ice, true}, {surf, false}};
        check(choose_charge(kPve, o, 2, weak, boss).index == 0, "raid fires when about to faint");
    }
    // Both ready: the better one per energy, wherever it sits in the list.
    {
        Option o[2] = {{ice, true}, {surf, true}};
        Choice c = choose_charge(kPve, o, 2, me, boss);
        check(c.index == 1, "raid picks the better ready move");
    }
    // Close moves per energy (Hydro Pump vs Surf both water): no waiting.
    {
        Option o[2] = {{hydro, false}, {surf, true}};
        check(choose_charge(kPve, o, 2, me, boss).index == 1, "raid does not wait for a near-equal move");
    }
    // A finisher: the cheapest move that knocks the boss out.
    {
        Side low = boss; low.hp = 40;
        Option o[2] = {{hydro, true}, {surf, true}};
        check(choose_charge(kPve, o, 2, me, low).index == 1, "cheapest knock-out move");
    }
    // A ready button whose move is unknown: unknown, so the caller presses the first ready one.
    {
        Option o[2] = {{Move{}, true}, {surf, true}};
        check(choose_charge(kPve, o, 2, me, boss).index == -2, "unknown move means unknown");
    }
    // Unknown sides: unknown.
    {
        Side unknown; Option o[1] = {{surf, true}};
        check(choose_charge(kPve, o, 1, unknown, boss).index == -2, "unknown side means unknown");
    }

    // Rocket: the grunt has shields, so bait with the cheapest ready move.
    {
        Side grunt = side(FIRE, 0, 120); grunt.shields = 2;
        Option o[2] = {{hydro, true}, {surf, true}};
        Choice c = choose_charge(kPvp, o, 2, me, grunt);
        check(c.index == 1, "pvp baits a shield with the cheaper move");
    }
    // No shields left: the best per energy, or the cheapest knock-out.
    {
        Side grunt = side(FIRE, 0, 500); grunt.shields = 0;
        Option o[2] = {{ice, true}, {surf, true}};
        check(choose_charge(kPvp, o, 2, me, grunt).index == 1, "pvp without shields uses the best move");
    }
    // Two fast attacks finish it: keep the energy for the next Pokemon.
    {
        Side grunt = side(FIRE, 0, 20); grunt.shields = 0;
        const double fast = damage(me.fast, me, grunt);
        grunt.hp = int(fast * 2);
        Option o[1] = {{surf, true}};
        Choice c = choose_charge(kPvp, o, 1, me, grunt);
        check(c.index == -1, "pvp leaves a nearly fainted foe to fast attacks");
    }
    // ... but not when this Pokemon may faint first.
    {
        Side grunt = side(FIRE, 0, 20); grunt.shields = 0;
        grunt.hp = int(damage(me.fast, me, grunt) * 2);
        Side weak = me; weak.hp = 3;
        Option o[1] = {{surf, true}};
        check(choose_charge(kPvp, o, 1, weak, grunt).index == 0, "pvp fires when it may faint first");
    }
    // About to faint with two ready: the harder hit, not the better one per energy.
    {
        Side dying = side(GHOST, FIRE, 100); dying.energy = 50; dying.hp = 1;
        Side foe = side(ELECTRIC, 0, 200); foe.shields = 0;
        const Move flame = move(FIRE, 65, 33), ball = move(GHOST, 100, 50);
        Option o[2] = {{flame, true}, {ball, true}};
        Choice c = choose_charge(kPvp, o, 2, dying, foe);
        check(c.index == 1, "about to faint: hardest-hitting ready move");
        Option o2[2] = {{flame, true}, {ball, true}};
        Side well = dying; well.hp = 100;
        check(choose_charge(kPvp, o2, 2, well, side(STEEL, 0, 500)).index == 0, "healthy: better per energy");
    }
    // Battle profiles: one engine, each battle type turns on what applies to it.
    {
        check(tactics_for(kTraining).pvp && tactics_for(kTraining).shields && !tactics_for(kTraining).dodges, "training: pvp rules and shields, no dodges");
        check(tactics_for(kRocket).pvp && tactics_for(kRocket).shields && !tactics_for(kRocket).max_energy, "rocket: pvp rules and shields");
        check(!tactics_for(kGym).pvp && !tactics_for(kGym).shields && tactics_for(kGym).dodges && !tactics_for(kGym).max_energy, "gym: dodges only");
        check(!tactics_for(kRaid).pvp && tactics_for(kRaid).dodges && !tactics_for(kRaid).max_energy, "raid: dodges only");
        check(tactics_for(kMax).dodges && tactics_for(kMax).max_energy && !tactics_for(kMax).shields, "max: dodges and max energy");
        check(valid_battle(kMax) && !valid_battle(5) && !valid_battle(-1), "battle range");
        Side me2 = side(WATER, 0, 150), foe2 = side(FIRE, 0, 150); foe2.shields = 2; me2.energy = 60;
        const Move cheap = move(WATER, 40, 35), big = move(WATER, 130, 60);
        Option o[2] = {{big, true}, {cheap, true}};
        check(choose_charge(kRocket, o, 2, me2, foe2).index == 1, "rocket baits the shield");
        check(std::string(choose_charge(kGym, o, 2, me2, foe2).why) != "bait a shield", "gym never baits");
        check(std::string(choose_charge(kRaid, o, 2, me2, foe2).why) != "bait a shield", "raid never baits");
        check(choose_shield(kRaid, me2, foe2, big, 2).use == -1, "no shields outside trainer battles");
        check(choose_dodge(kTraining, me2, foe2, big, true).dodge == -1, "no dodges in trainer battles");
        check(choose_dodge(kMax, me2, foe2, big, true).dodge != -1, "max battles dodge");
    }
    // One fast attack finishes it: keep the energy even when about to faint.
    {
        Side dying = side(GHOST, FIRE, 100); dying.energy = 50; dying.hp = 1;
        Side foe = side(ELECTRIC, 0, 200); foe.hp = 1; foe.shields = 1;
        const Move flame = move(FIRE, 65, 33);
        Option o[1] = {{flame, true}};
        check(choose_charge(kPvp, o, 1, dying, foe).index == -1, "one fast attack finishes it, even in danger");
    }

    // Shields: a hit that would faint uses one; a small hit keeps it; fainting anyway keeps it.
    {
        Side grunt = side(GRASS, 0, 120, 220, 150);
        const Move solar = move(GRASS, 180, 100);
        Side mine = side(WATER, GROUND, 100, 200, 100);  // grass is 4x against water/ground
        check(choose_shield(mine, grunt, solar, 2).use == 1, "shield a fainting hit");
        Side tank = side(FIRE, 0, 2000, 200, 300);
        const Move weak = move(GRASS, 20, 35);
        check(choose_shield(tank, grunt, weak, 2).use == 0, "keep the shield for a small hit");
        Side dying = mine; dying.hp = 2;
        check(choose_shield(dying, grunt, solar, 2).use == 0, "no shield when fainting anyway");
        check(choose_shield(mine, grunt, Move{}, 2).use == -1, "unknown incoming move means unknown");
        // Half of the HP or more: shield with two left, not with one.
        Side half = side(NORMAL, 0, 200, 200, 150);
        const Move mid = move(GRASS, 120, 50);
        const double hit = damage(mid, grunt, half);
        half.hp = int(hit * 1.5);
        check(choose_shield(half, grunt, mid, 2).use == 1, "two shields: shield a big hit");
        check(choose_shield(half, grunt, mid, 1).use == 0, "last shield: only for a fainting hit");
    }

    // Overfarm windows: with enough energy for a back-to-back charge, apply pressure with the
    // harder ready move against shields; with shields gone, do not hold a super-effective
    // move when the energy is overfarmed; tanking/unknown paths stay unchanged.
    {
        Side foe = side(FIRE, 0, 500); foe.shields = 2;
        Side over = side(WATER, 0, 150); over.energy = 100;
        const Move cheap = move(WATER, 40, 35), big = move(WATER, 110, 55);
        Option o[2] = {{cheap, true}, {big, true}};
        Choice c = choose_charge(kPvp, o, 2, over, foe);
        check(c.index == 1 && std::string(c.why) == "overfarm pressure", "overfarm fires harder move with a follow-up ready");
        over.energy = 60;
        c = choose_charge(kPvp, o, 2, over, foe);
        check(c.index == 0 && std::string(c.why) == "bait a shield", "bait kept when not overfarmed");
        check(overfarm_headroom_energy(100, (const int[2]){35, 55}, 2) == 65,
              "overfarm headroom uses cheapest cost");
        // Type-advantage saving branch: super-effective ready move fires when overfarmed.
        Side no_shields = side(FIRE, 0, 500); no_shields.shields = 0;
        Side mid = side(WATER, 0, 150); mid.energy = 70;
        const Move low = move(WATER, 65, 35), high = move(WATER, 140, 60);
        Option save[2] = {{low, true}, {high, false}};
        Choice sc = choose_charge(kPvp, save, 2, mid, no_shields);
        check(sc.index == 0 && std::string(sc.why) == "most damage per energy",
              "overfarm fires super-effective ready move instead of saving");
        // Same situation without type advantage still saves for the stronger move.
        Side neutral = side(WATER, 0, 500); neutral.shields = 0;
        sc = choose_charge(kPvp, save, 2, mid, neutral);
        check(sc.index == -1 && std::string(sc.why) == "saving for the stronger one",
              "no overfarm hold when the ready move is not super effective");
    }

    // Move counting and catch hint: read-only foe energy tracking against offline costs.
    {
        MoveTracker tracker;
        tracker.observe(0, 8);
        tracker.observe(16, 8);
        check(tracker.fast_count == 2, "tracker counts foe fast moves from energy gain");
        CatchHint h = catch_hint(tracker, 16, 8, 40, 55);
        check(h.next_cost == 40 && h.fast_moves_to_charge == 3 && !h.catch_swap &&
              std::string(h.why) == "building", "catch hint counts moves to cheapest charge");
        h = catch_hint(tracker, 32, 8, 40, 55);
        check(h.fast_moves_to_charge == 1 && h.catch_swap &&
              std::string(h.why) == "catch_swap_next_fast", "catch swap hint one fast move out");
        h = catch_hint(tracker, 40, 8, 40, 55);
        check(h.fast_moves_to_charge == 0 && !h.catch_swap && std::string(h.why) == "charge_ready",
              "catch hint reports ready charge");
        tracker.observe(0, 8);
        check(tracker.fast_count == 0, "tracker resets after the foe spends energy");
    }

    // Shield discipline: discount early low-energy bait, protect a sweeper with the last shield.
    {
        Side tank = side(FIRE, 0, 2000, 200, 300);
        const Move bait = move(GRASS, 20, 35);
        Side grunt = side(GRASS, 0, 120);
        ShieldChoice bc = choose_shield(tank, grunt, bait, 2);
        check(bc.use == 0 && std::string(bc.why) == "bait move", "low-energy bait is not shielded");
        // A lethal cheap hit still shields (fainting check wins over bait discount).
        Side almost_dead = side(FIRE, 0, 40, 200, 300);
        const Move heavy_bait = move(GRASS, 200, 35);
        check(choose_shield(almost_dead, grunt, heavy_bait, 2).use == 1, "lethal bait hit still shields");
        // Last shield protects a sweeper from a big hit, but not a low-energy non-sweeper.
        Side half = side(NORMAL, 0, 200, 200, 150);
        const Move mid = move(GRASS, 120, 50);
        const double hit = damage(mid, grunt, half);
        half.hp = int(hit * 1.5); half.energy = 60;
        ShieldChoice sc = choose_shield(half, grunt, mid, 1);
        check(sc.use == 1 && std::string(sc.why) == "protect sweeper", "last shield protects sweeper");
        half.energy = 0;
        sc = choose_shield(half, grunt, mid, 1);
        check(sc.use == 0 && std::string(sc.why) == "can take it", "last shield kept for non-sweeper");
    }

    // Dodges: fast attacks never, small charged hits never, big charged hits yes.
    {
        Side mine = side(WATER, 0, 150);
        const Move ember = move(FIRE, 10, 10, 1.0, false), blast = move(FIRE, 140, 100);
        check(choose_dodge(mine, boss, ember, false).dodge == 0, "no dodge for a fast attack");
        check(choose_dodge(mine, boss, blast, true).dodge == 1, "dodge a big charged attack");
        Side tank = side(WATER, 0, 5000, 200, 400);
        const Move tiny = move(FIRE, 20, 33);
        check(choose_dodge(tank, boss, tiny, true).dodge == 0, "no dodge for a small charged hit");
        check(choose_dodge(mine, boss, Move{}, true).dodge == -1, "unknown move means unknown");
    }

    if (failures) { std::printf("battle_tactics_test: %d failure(s)\n", failures); return 1; }
    std::printf("battle_tactics_test: OK\n");
    return 0;
}
