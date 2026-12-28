// Focused host tests for dynamic league rules/priority/team ranking and smart type switching.
#include "gbl_league.h"
#include "gbl_switch.h"
#include <cstdio>
#include <cstring>

using namespace pgr_gbl_league;
using namespace pgr_gbl_switch;

namespace {
int failures = 0;
void check(bool ok, const char *what) {
    if (!ok) { std::printf("FAIL %s\n", what); ++failures; }
}
enum { NORMAL = 1, FIGHTING, FLYING, POISON, GROUND, ROCK, BUG, GHOST, STEEL, FIRE, WATER, GRASS, ELECTRIC, PSYCHIC, ICE, DRAGON, DARK, FAIRY };
Move move(int type, double power, double energy, double seconds, bool charged) {
    Move m; m.type = type; m.power = power; m.energy = energy; m.seconds = seconds; m.charged = charged; m.known = true; return m;
}
}

int main() {
    // Dynamic rule discovery: metadata first, label/CP fallback only when missing.
    LeagueInfo great;
    great.label = "Great League";
    finalize(great);
    check(great.cp_cap == 1500 && !great.mega_allowed, "great fallback cap");
    LeagueInfo ultra;
    ultra.label = "Ultra League";
    finalize(ultra);
    check(ultra.cp_cap == 2500, "ultra fallback cap");
    LeagueInfo custom;
    custom.label = "Spring Cup (1500 CP)";
    custom.cp_cap = 1500; custom.allowed_mask = type_bit(WATER) | type_bit(GRASS); custom.rules_from_metadata = true;
    finalize(custom);
    check(custom.allowed_mask == (type_bit(WATER) | type_bit(GRASS)), "metadata type allowlist preserved");
    LeagueInfo mega;
    mega.label = "Mega Edition Ultra";
    finalize(mega);
    check(mega.mega_allowed && mega.cp_cap == 2500, "mega edition allows Mega Evolution");
    LeagueInfo bare;
    bare.label = "Remix 1750";
    finalize(bare);
    check(bare.cp_cap == 1750, "CP cap parsed from label");
    LeagueInfo meta_types;
    meta_types.label = "Great League";
    meta_types.allowed_mask = type_bit(WATER); meta_types.rules_from_metadata = true;
    finalize(meta_types);
    check(meta_types.cp_cap == 1500 && meta_types.allowed_mask == type_bit(WATER),
          "CP cap falls back to label when metadata only supplied types");
    check(parse_cp_cap("Season 2026 Cup") == 0, "season year is not a CP cap");
    check(parse_cp_cap("2025") == 0, "bare year is not a CP cap");
    check(parse_cp_cap("Season 2026 (1500 CP)") == 1500, "explicit CP cap wins over year");
    check(parse_cp_cap("2026 CP Cup") == 2026, "explicit CP context allows a number");

    // Priority: Master > Ultra > Great > open cup; locked/future/non-interactable skipped.
    LeagueInfo list[5];
    list[0] = great;
    list[1] = ultra;
    LeagueInfo master; master.label = "Master League"; master.cp_cap = 0; finalize(master);
    list[2] = master;
    LeagueInfo cup = custom; cup.cp_cap = 1750; cup.label = "Little Cup"; cup.allowed_mask = 0; finalize(cup);
    list[3] = cup;
    LeagueInfo locked = master; locked.label = "Master Premier"; locked.locked = true; finalize(locked);
    list[4] = locked;
    check(pick_league(list, 5) == 2, "master wins priority and locked skipped");
    list[2].locked = true;
    check(pick_league(list, 5) == 1, "ultra next");
    list[1].interactable = false;
    check(pick_league(list, 5) == 0, "great next");
    list[0].future = true;
    check(pick_league(list, 5) == 3, "open cup fallback");

    // Eligibility: CP cap, Mega exemption in Mega editions, type allow/ban.
    LeagueInfo gl; gl.label = "Great League"; finalize(gl);
    TeamCandidate c;
    c.species = 65; c.dex_id = 65; c.cp = 1400; c.type[0] = PSYCHIC; c.species_rank = 50; c.iv_rank = 50;
    check(eligible(c, gl), "under cap is eligible");
    c.cp = 1600;
    check(!eligible(c, gl), "over cap rejected");
    c.cp = 1400;
    c.mega_evolved = true;
    check(!eligible(c, gl), "Mega-Evolved rejected when league does not allow Mega");
    LeagueInfo ml; ml.label = "Mega Edition Great"; finalize(ml);
    check(eligible(c, ml), "Mega-Evolved exempt in Mega edition");
    c.mega_evolved = false;
    c.cp = 1600;
    check(!eligible(c, ml), "non-Mega still capped in Mega edition");
    LeagueInfo water_cup; water_cup.label = "Water Cup"; water_cup.cp_cap = 1500; water_cup.allowed_mask = type_bit(WATER); finalize(water_cup);
    TeamCandidate w = c; w.cp = 1200; w.mega_evolved = false; w.type[0] = WATER;
    check(eligible(w, water_cup), "allowed type passes cup");
    TeamCandidate fire = w; fire.type[0] = FIRE;
    check(!eligible(fire, water_cup), "disallowed type rejected");
    LeagueInfo ban_cup = water_cup;
    ban_cup.banned_species.push_back(65);
    check(!eligible(w, ban_cup), "banned species rejected");
    LeagueInfo form_cup = water_cup;
    w.form = 1234;
    form_cup.banned_forms.push_back(1234);
    check(!eligible(w, form_cup), "banned form rejected");
    w.form = 0;

    // PvP IV role weighting: CP-capped leagues reward low Attack / high bulk, while uncapped
    // Master League favours perfect 15/15/15 IVs.
    {
        TeamCandidate bulk = w;
        bulk.iv_attack = 0; bulk.iv_defense = 15; bulk.iv_stamina = 15;
        TeamCandidate perfect = w;
        perfect.iv_attack = 15; perfect.iv_defense = 15; perfect.iv_stamina = 15;
        check(iv_role_bonus(bulk, gl) > iv_role_bonus(perfect, gl),
              "capped league favours low-attack high-bulk IVs");
        check(iv_role_bonus(perfect, master) > iv_role_bonus(bulk, master),
              "uncapped master favours 15/15/15 IVs");
        TeamCandidate single = bulk;
        single.charged_moves = 1;
        TeamCandidate dual = bulk;
        dual.charged_moves = 2; dual.charged_distinct = true;
        check(charged_move_bonus(dual) > charged_move_bonus(single) && charged_move_bonus(single) == 0.0,
              "dual charged moves score higher; single-move fallback unpenalized");
        // Same species/meta/IV rank: bulk IVs and a second charged move break the tie.
        TeamCandidate iv_bulk = w;
        iv_bulk.species_rank = 20; iv_bulk.iv_rank = 100;
        iv_bulk.iv_attack = 0; iv_bulk.iv_defense = 15; iv_bulk.iv_stamina = 15;
        TeamCandidate iv_atk = iv_bulk;
        iv_atk.iv_attack = 15; iv_atk.iv_defense = 0; iv_atk.iv_stamina = 0;
        check(candidate_score(iv_bulk, gl) > candidate_score(iv_atk, gl),
              "bulk IV candidate wins capped-league tie");
        TeamCandidate single_mon = iv_bulk;
        single_mon.charged_moves = 1;
        TeamCandidate dual_mon = iv_bulk;
        dual_mon.charged_moves = 2; dual_mon.charged_distinct = true;
        check(candidate_score(dual_mon, gl) > candidate_score(single_mon, gl),
              "second charged move raises candidate score");
    }

    // Team weighting: PvP meta rank ahead of raw IV rank.
    TeamCandidate meta_mon = w; meta_mon.species_rank = 20; meta_mon.iv_rank = 3000;
    TeamCandidate iv_mon = w; iv_mon.species_rank = 900; iv_mon.iv_rank = 1;
    check(candidate_score(meta_mon, water_cup) > candidate_score(iv_mon, water_cup), "meta viability beats rank-1 IV on weak species");
    TeamCandidate cands[3] = {fire, iv_mon, meta_mon};
    int order[3] = {-1, -1, -1};
    const int n = rank_team(cands, 3, water_cup, order, 3);
    check(n == 2 && order[0] == 2 && order[1] == 1, "ranking filters cup and orders meta first");
    // Unique-species leagues deduplicate by dex id even with different forms/CP.
    TeamCandidate dedup[3] = {meta_mon, meta_mon, iv_mon};
    dedup[1].form = 7; dedup[1].dex_id = 65;
    dedup[0].species_rank = 20; dedup[1].species_rank = 25;
    dedup[2].dex_id = 66; dedup[2].species = 66;
    LeagueInfo unique_cup = water_cup; unique_cup.unique_species = true;
    int uorder[3] = {-1, -1, -1};
    const int un = rank_team(dedup, 3, unique_cup, uorder, 3);
    check(un == 2 && uorder[0] == 0 && uorder[1] == 2, "unique species dedup keeps best form");

    // League tabs: AUTO rotation, GREAT/ULTRA/MASTER standard tiers, CUP/EVENT for cups.
    check(league_tab_for(great) == LeagueTab::GREAT, "great tab");
    check(league_tab_for(ultra) == LeagueTab::ULTRA, "ultra tab");
    check(league_tab_for(master) == LeagueTab::MASTER, "master tab");
    check(league_tab_for(cup) == LeagueTab::CUP, "little cup tab");
    check(league_tab_for(mega) == LeagueTab::CUP, "mega edition is a cup/event");
    LeagueInfo holiday; holiday.label = "Holiday Cup"; finalize(holiday);
    check(league_tab_for(holiday) == LeagueTab::CUP, "holiday cup tab");
    LeagueInfo german_great; german_great.label = "Gro\xC3\x9F" "e Liga"; finalize(german_great);
    check(league_tab_for(german_great) == LeagueTab::GREAT && german_great.cp_cap == 1500,
          "localized great league tab/cap");
    LeagueInfo spanish_ultra; spanish_ultra.label = "Hiperliga"; finalize(spanish_ultra);
    check(league_tab_for(spanish_ultra) == LeagueTab::ULTRA && spanish_ultra.cp_cap == 2500,
          "localized ultra league tab/cap");
    LeagueInfo german_master; german_master.label = "Meisterliga"; finalize(german_master);
    check(league_tab_for(german_master) == LeagueTab::MASTER, "localized master league tab");
    check(parse_league_tab("event") == LeagueTab::CUP && parse_league_tab("gbl") == LeagueTab::GREAT &&
              parse_league_tab("nonsense") == LeagueTab::AUTO,
          "league tab parsing");
    LeagueInfo tab_list[5];
    tab_list[0] = great; tab_list[1] = ultra; tab_list[2] = master;
    tab_list[3] = holiday; tab_list[4] = mega;
    check(pick_league_for_tab(tab_list, 5, LeagueTab::AUTO) == 2, "auto tab picks master");
    check(pick_league_for_tab(tab_list, 5, LeagueTab::GREAT) == 0, "great tab picks great");
    check(pick_league_for_tab(tab_list, 5, LeagueTab::ULTRA) == 1, "ultra tab picks ultra");
    check(pick_league_for_tab(tab_list, 5, LeagueTab::MASTER) == 2, "master tab picks master");
    const int cup_pick = pick_league_for_tab(tab_list, 5, LeagueTab::CUP);
    check(cup_pick == 3 || cup_pick == 4, "cup tab picks a visible cup");
    tab_list[0].locked = true;
    check(pick_league_for_tab(tab_list, 5, LeagueTab::GREAT) == -1, "missing chosen tab returns -1 (scroll/pause)");
    tab_list[0].locked = false;

    // Team selection: preferred name/slot, eligibility fallback reasons and safe pause.
    TeamCandidate picks[4];
    picks[0] = w; picks[0].name = "Swampert"; picks[0].cp = 1490; picks[0].species = 260; picks[0].dex_id = 260;
    picks[0].species_rank = 20; picks[0].iv_rank = 10; picks[0].mega_evolved = false; picks[0].type[0] = WATER;
    picks[1] = picks[0]; picks[1].name = "Azumarill"; picks[1].species = 184; picks[1].dex_id = 184;
    picks[1].species_rank = 40; picks[1].iv_rank = 30;
    picks[2] = picks[0]; picks[2].name = "Mega Swampert"; picks[2].species_rank = 1; picks[2].cp = 1700;
    picks[2].mega_evolved = true;
    picks[3] = picks[0]; picks[3].name = "Fire Cup Mon"; picks[3].type[0] = FIRE; picks[3].dex_id = 999; picks[3].species = 999;
    const int pick_count = 4;
    TeamPrefs prefs;
    TeamPick tp = pick_team_for_league(picks, pick_count, water_cup, prefs);
    check(!tp.paused && tp.count >= 2 && !tp.preferred_used, "auto-pick ranks valid team");
    prefs.preferred_name = "Azumarill";
    tp = pick_team_for_league(picks, pick_count, water_cup, prefs);
    check(tp.count >= 2 && tp.order[0] == 1 && tp.preferred_used && tp.reason == "preferred party used",
          "preferred party by name is used");
    prefs.preferred_name = "Missingmon";
    tp = pick_team_for_league(picks, pick_count, water_cup, prefs);
    check(tp.count >= 2 && !tp.preferred_used && tp.reason.find("missing") != std::string::npos,
          "missing preferred party falls back with reason");
    prefs.preferred_name = "Mega Swampert";
    tp = pick_team_for_league(picks, pick_count, water_cup, prefs);
    check(tp.count >= 2 && !tp.preferred_used && tp.reason.find("ineligible") != std::string::npos,
          "ineligible preferred party falls back with reason");
    prefs.preferred_name = "Azumarill";
    prefs.preferred_slot = 2;
    tp = pick_team_for_league(picks, pick_count, water_cup, prefs);
    check(tp.count >= 2 && tp.order[1] == 1, "preferred slot moves the preferred pick");
    prefs.preferred_slot = 0;
    prefs.preferred_name.clear();
    prefs.auto_pick = false;
    tp = pick_team_for_league(picks, pick_count, water_cup, prefs);
    check(!tp.paused && tp.count == 0 && tp.reason == "auto-pick off", "auto-pick off confirms current team");
    prefs.auto_pick = true;
    LeagueInfo electric_cup = water_cup;
    electric_cup.allowed_mask = type_bit(ELECTRIC);
    tp = pick_team_for_league(picks, pick_count, electric_cup, prefs);
    check(tp.paused && tp.count == 0 && tp.reason.find("no eligible party") != std::string::npos,
          "no eligible party pauses safely");

    // Type matrix: single resist (0.625) is not a hard block; double resist (0.390625) is.
    const int fire_type[2] = {FIRE, 0};
    check(move_matchup(WATER, fire_type) == Matchup::Weak, "water super effective vs fire");
    check(move_matchup(FIRE, fire_type) == Matchup::Resisted, "fire single resisted by fire is not hard block");
    check(!hard_blocked(FIRE, fire_type), "single resisted is not a hard block");
    const int flying_ground[2] = {FLYING, GROUND};
    check(!hard_blocked(ELECTRIC, flying_ground), "electric 0.625x vs flying/ground is single resist, not hard block");
    const int ground_grass[2] = {GROUND, GRASS};
    check(hard_blocked(ELECTRIC, ground_grass), "electric 0.244x vs ground/grass is double resisted");
    check(move_matchup(ELECTRIC, ground_grass) == Matchup::DoubleResisted, "double resisted classification");
    check(stab(WATER, (const int[2]){WATER, FLYING}) == 1.2, "STAB 1.2 when move type matches");
    check(stab(WATER, (const int[2]){FIRE, 0}) == 1.0, "no STAB off-type");

    // Switching: bench counter beats bad lead, energy carryover holds, switch-timer lock blocks,
    // low HP allows a panic switch, cooldown prevents thrashing.
    SwitchContext ctx;
    ctx.active_type[0] = GRASS; ctx.active_type[1] = 0;
    ctx.active_attack = 180; ctx.active_attack = 180; ctx.active_defense = 150;
    ctx.active_hp = 120; ctx.active_max_hp = 150; ctx.active_energy = 10;
    ctx.active_fast = move(GRASS, 10, 8, 1.0, false);
    ctx.active_charged[0] = move(GRASS, 90, 60, 2.5, true);
    ctx.foe_type[0] = FIRE; ctx.foe_type[1] = 0;
    ctx.foe_attack = 200; ctx.foe_defense = 150; ctx.foe_hp = 140; ctx.foe_max_hp = 140;
    ctx.now_ms = 100000;
    BenchMon bench[2];
    bench[0].index = 1; bench[0].hp = 140; bench[0].max_hp = 150; bench[0].type[0] = WATER;
    bench[0].attack = 200; bench[0].defense = 160; bench[0].fast = move(WATER, 12, 10, 1.0, false);
    bench[0].charged[0] = move(WATER, 110, 55, 2.4, true); bench[0].known = true;
    bench[1].index = 2; bench[1].hp = 30; bench[1].max_hp = 150; bench[1].type[0] = GRASS;
    bench[1].attack = 180; bench[1].defense = 150; bench[1].fast = move(GRASS, 10, 8, 1.0, false);
    bench[1].known = true;
    Policy policy;
    check(kChargeSwitchLockMs == 2000 && kSwitchCooldownMs == 45000,
          "named charge lock and switch cooldown constants");
    check(policy.switch_lock_ms == kChargeSwitchLockMs && policy.cooldown_ms == kSwitchCooldownMs,
          "Policy defaults use the named GBL lock constants");
    Decision d = decide(ctx, bench, 2, policy);
    check(d.swap_index == 0 && d.party_index == 1, "water bench swaps into fire foe");
    check(d.swap_score > d.active_score, "swap score logged above active score");
    check(d.foe_types[0] == FIRE && d.foe_types[1] == 0, "foe_types surfaced");
    // With the game timer exposed, the 2 s charge animation lock blocks while dominant.
    ctx.last_charge_ms = ctx.now_ms - 500;
    ctx.game_switch_timer_ms = 1000;  // 1500 ms animation lock > 1000 ms game timer
    d = decide(ctx, bench, 2, policy);
    check(d.swap_index < 0 && std::strcmp(d.why, "cooldown_active") == 0 &&
          std::strcmp(d.block_detail, "switch_timer_lock") == 0 && d.cooldown_ms > 0,
          "switch lock blocks swap after charged move while game timer active");
    // With switchTimerMs=0 the stale local animation lock must not block a legal swap.
    ctx.game_switch_timer_ms = 0;
    d = decide(ctx, bench, 2, policy);
    check(d.swap_index == 0 && d.voluntary_swap && d.cooldown_ms == 0,
          "switchTimerMs=0 allows voluntary swap despite local charge lock");
    // Cooldown after a recent swap blocks more swaps (no thrashing).
    ctx.last_charge_ms = 0;
    ctx.last_switch_ms = ctx.now_ms - 1000;
    d = decide(ctx, bench, 2, policy);
    check(d.swap_index < 0 && d.cooldown_ms > 0 &&
          std::strcmp(d.why, "cooldown_active") == 0 &&
          std::strcmp(d.block_detail, "swap_cooldown") == 0,
          "swap cooldown blocks thrash with blockDetail=swap_cooldown");
    // Energy carryover: within 2 fast moves of a lethal charged attack, stay.
    ctx.last_switch_ms = 0;
    ctx.active_energy = 46;  // needs 14 more -> within 2 fast moves of 60
    ctx.active_charged[0] = move(GRASS, 120, 60, 2.5, true);
    ctx.foe_hp = 40;  // the carried charged attack is lethal; water bench would be better but energy wins
    d = decide(ctx, bench, 2, policy);
    check(d.swap_index < 0 && std::strcmp(d.why, "energy carryover") == 0, "energy carryover holds charged attack");
    // Guaranteed faint before firing overrides carryover.
    ctx.guaranteed_faint = true;
    d = decide(ctx, bench, 2, policy);
    check(d.swap_index >= 0, "guaranteed faint allows swap despite energy");
    // Low HP panic swap allowed even without margin.
    ctx.guaranteed_faint = false;
    ctx.active_hp = 10;
    ctx.active_energy = 0;
    bench[1].type[0] = GRASS; bench[1].fast = move(GRASS, 10, 8, 1.0, false);
    bench[1].charged[0] = move(GRASS, 90, 60, 2.5, true); bench[1].hp = 30;
    // Low-HP swaps still respect energy carryover unless the active is guaranteed to faint.
    ctx.active_hp = 10;
    ctx.active_energy = 46;
    ctx.foe_hp = 40;
    d = decide(ctx, bench, 2, policy);
    check(d.swap_index < 0 && std::strcmp(d.why, "energy carryover") == 0, "low HP still respects energy carryover");
    ctx.active_energy = 0;
    ctx.foe_hp = 140;
    d = decide(ctx, bench, 2, policy);
    check(d.swap_index == 0, "low HP allows panic swap to best bench");
    // Live game switch timer blocks normal swaps but never a fainted forced switch.
    ctx.active_hp = 120;
    ctx.game_switch_timer_ms = 30000;
    d = decide(ctx, bench, 2, policy);
    check(d.swap_index < 0 && d.cooldown_ms >= 30000 && std::strcmp(d.why, "cooldown_active") == 0 &&
          std::strcmp(d.block_detail, "game_switch_timer") == 0,
          "game switch timer blocks normal swap");
    ctx.active_hp = 0;
    d = decide(ctx, bench, 2, policy);
    check(d.swap_index == 0 && std::strcmp(d.why, "fainted") == 0, "fainted active bypasses switch timer");

    // blockDetail parity: winning branch always names its own blocker.
    {
        SwitchContext empty = ctx;
        BenchMon dead[1];
        dead[0].index = 1; dead[0].hp = 0; dead[0].max_hp = 150;
        dead[0].type[0] = WATER; dead[0].known = true;
        Decision none = decide(empty, dead, 1, policy);
        check(none.swap_index < 0 && std::strcmp(none.why, "no_bench") == 0 &&
              std::strcmp(none.block_detail, "no_surviving_bench") == 0,
              "no_bench branch sets blockDetail=no_surviving_bench");
        SwitchContext stay_ctx;
        stay_ctx.active_type[0] = WATER; stay_ctx.active_type[1] = 0;
        stay_ctx.active_attack = 240; stay_ctx.active_defense = 180;
        stay_ctx.active_hp = 150; stay_ctx.active_max_hp = 150; stay_ctx.active_energy = 0;
        stay_ctx.active_fast = move(WATER, 15, 10, 1.0, false);
        stay_ctx.active_charged[0] = move(WATER, 120, 60, 2.4, true);
        stay_ctx.foe_type[0] = FIRE; stay_ctx.foe_type[1] = 0;
        stay_ctx.foe_attack = 120; stay_ctx.foe_defense = 100;
        stay_ctx.foe_hp = 140; stay_ctx.foe_max_hp = 140;
        stay_ctx.now_ms = 200000;
        BenchMon weak[1];
        weak[0].index = 1; weak[0].hp = 150; weak[0].max_hp = 150;
        weak[0].type[0] = NORMAL; weak[0].type[1] = 0;
        weak[0].attack = 20; weak[0].defense = 20;
        weak[0].fast = move(NORMAL, 2, 2, 1.0, false);
        weak[0].charged[0] = move(NORMAL, 5, 5, 3.0, true);
        weak[0].known = true;
        Decision stay = decide(stay_ctx, weak, 1, policy);
        check(stay.swap_index < 0 && std::strcmp(stay.why, "delta_below_threshold") == 0 &&
              std::strcmp(stay.block_detail, "matcher_stay") == 0,
              "delta_below_threshold branch sets blockDetail=matcher_stay");
    }

    if (failures) { std::printf("gbl_policy_test: %d failure(s)\n", failures); return 1; }
    std::printf("gbl_policy_test: OK\n");
    return 0;
}
