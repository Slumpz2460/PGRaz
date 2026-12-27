#pragma once
// Dynamic GBL league discovery, eligibility filtering and team ranking.
// Pure logic with no managed calls: gbl_autopvp.cpp reads live CombatLeague metadata, fills
// LeagueInfo/TeamCandidate and asks this header what to pick. Nothing here hardcodes seasonal
// league names, dates, CP caps or cup type allowlists; those come from live metadata first and
// fall back to label substring / CP-cap parsing only when a field is unavailable.
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

#include "pvp_rank.h"

namespace pgr_gbl_league {

constexpr int kTypeCount = 18;  // HoloPokemonType 1..18

inline std::string lower(std::string text) {
    for (char &c : text) c = char(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

inline uint32_t type_bit(int type) {
    return type >= 1 && type <= kTypeCount ? (uint32_t(1) << (type - 1)) : 0u;
}

inline bool contains_any(const std::string &text, std::initializer_list<const char *> needles) {
    for (const char *needle : needles) {
        if (needle && *needle && text.find(needle) != std::string::npos) return true;
    }
    return false;
}

// Localized standard-league words (English, German, Spanish, French, Italian, Portuguese, Japanese).
inline int standard_tier(const std::string &lower_label) {
    if (contains_any(lower_label, {"master", "meister", "maestra", "ma\xC3\xAEtre", "maitre", "maestro",
                                   "\xE3\x83\x9E\xE3\x82\xB9\xE3\x82\xBF\xE3\x83\xBC"}))
        return 3;
    if (contains_any(lower_label, {"ultra", "hiperliga", "hyperliga", "ligue hyper", "ultra liga"}))
        return 2;
    if (contains_any(lower_label, {"great", "gro\xC3\x9F", "grosse", "superliga", "gran liga",
                                   "grande liga", "ligue super"}))
        return 1;
    return 0;
}

struct LeagueInfo {
    std::string label;
    int64_t league_id = 0;
    bool selected = false;           // panel/tab shows the active selection highlight or marker
    int cp_cap = 0;                  // 0 = no CP cap (Master-style)
    bool mega_allowed = false;       // Mega Evolutions legal in this league (Mega editions)
    uint32_t allowed_mask = 0;       // 0 = all types allowed
    uint32_t banned_mask = 0;        // types banned
    std::vector<int> banned_species; // banned dex ids (empty = none)
    std::vector<int> banned_forms;   // banned form enum values (empty = none)
    bool unique_species = false;
    bool locked = false;
    bool interactable = true;
    bool future = false;
    bool rules_from_metadata = false;
    bool cp_cap_known = false;       // live metadata actually supplied the CP cap
    int priority = 0;
};

// Parses a CP cap written in a label or rule text, for example "1500 CP" or "CP 2500".
// Returns 0 when no plausible cap is present.
inline int parse_cp_cap(const std::string &text) {
    const std::string s = lower(text);
    for (size_t i = 0; i < s.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) continue;
        size_t j = i;
        while (j < s.size() && std::isdigit(static_cast<unsigned char>(s[j]))) ++j;
        if (j - i > 6) { i = j; continue; }
        const int value = std::atoi(s.substr(i, j - i).c_str());
        if (value < 10 || value > 100000) { i = j; continue; }
        const size_t before = i >= 3 ? i - 3 : 0;
        const std::string prefix = s.substr(before, i - before);
        const std::string suffix = j < s.size() ? s.substr(j, std::min<size_t>(4, s.size() - j)) : std::string();
        const bool cp_before = prefix.find("cp") != std::string::npos;
        const bool cp_after = suffix.find("cp") != std::string::npos;
        if (cp_before || cp_after) return value;
        // A bare number in a league/cup label can be a CP cap (for example "Remix 1750"), but
        // season years (1900..2100) are rejected unless the text explicitly says CP.
        const bool year_like = value >= 1900 && value <= 2100;
        if (year_like) { i = j; continue; }
        if (value >= 100 && value <= 10000) return value;
        i = j;
    }
    return 0;
}

// Fills metadata-independent fallback rules from the live display label. Called only after the
// live league metadata fields were read, so a real metadata value always wins.
inline void parse_label_fallback(LeagueInfo &info) {
    const std::string s = lower(info.label);
    if (s.empty()) return;
    if (!info.cp_cap_known && info.cp_cap <= 0) {
        const int parsed = parse_cp_cap(info.label);
        const int tier = standard_tier(s);
        if (parsed > 0) info.cp_cap = parsed;
        else if (tier == 3) info.cp_cap = 0;
        else if (tier == 2) info.cp_cap = 2500;
        else if (tier == 1) info.cp_cap = 1500;
    }
    if (!info.rules_from_metadata && s.find("mega") != std::string::npos) info.mega_allowed = true;
    // Cup type allow/ban hints are only a fallback: type words in the label name the cup.
    if (info.allowed_mask == 0 && info.banned_mask == 0) {
        static const char *const kTypeNames[kTypeCount] = {
            "normal", "fighting", "flying", "poison", "ground", "rock", "bug", "ghost", "steel",
            "fire", "water", "grass", "electric", "psychic", "ice", "dragon", "dark", "fairy"};
        const bool cup = s.find("cup") != std::string::npos;
        if (cup) {
            uint32_t named = 0;
            for (int i = 0; i < kTypeCount; ++i) {
                if (s.find(std::string(kTypeNames[i]) + " cup") != std::string::npos ||
                    s.find(std::string("cup: ") + kTypeNames[i]) != std::string::npos ||
                    s.find(std::string("(") + kTypeNames[i]) != std::string::npos) {
                    named |= type_bit(i + 1);
                }
            }
            if (named) info.allowed_mask = named;
        }
    }
}

// Auto-pick priority across the currently open leagues. Higher is preferred. It is derived from
// the live rule tier (no-cap Master > Ultra > Great), with any other open cup still selectable.
inline int league_priority(const LeagueInfo &info) {
    const std::string s = lower(info.label);
    const int standard = standard_tier(s);
    int tier = 0;
    if (info.cp_cap <= 0 && standard == 3) tier = 30;
    else if (standard == 3) tier = 30;
    else if (standard == 2) tier = 20;
    else if (standard == 1) tier = 10;
    else if (info.cp_cap <= 0) tier = 25;  // uncapped live league/cup
    else if (info.cp_cap >= 2500) tier = 18;
    else if (info.cp_cap >= 1500) tier = 9;
    else tier = 8;
    if (info.mega_allowed) tier += 1;
    return tier;
}

inline void finalize(LeagueInfo &info) {
    parse_label_fallback(info);
    info.priority = league_priority(info);
}

// The best open league index, or -1 when none is unlocked and interactable.
inline int pick_league(const LeagueInfo *leagues, int count) {
    if (!leagues || count <= 0) return -1;
    int best = -1;
    for (int i = 0; i < count; ++i) {
        const LeagueInfo &l = leagues[i];
        if (l.locked || l.future || !l.interactable) continue;
        if (best < 0 || l.priority > leagues[best].priority ||
            (l.priority == leagues[best].priority &&
             (l.cp_cap > leagues[best].cp_cap ||
              (l.cp_cap == leagues[best].cp_cap && l.label < leagues[best].label)))) {
            best = i;
        }
    }
    return best;
}

// League tabs shown in the Auto PvP / Batch GBL modal. AUTO keeps the rotation pick.
enum class LeagueTab : int {
    AUTO = 0,
    GREAT = 1,
    ULTRA = 2,
    MASTER = 3,
    CUP = 4,
};

inline LeagueTab parse_league_tab(const std::string &raw) {
    const std::string s = lower(raw);
    if (s == "great" || s == "gbl" || s == "1") return LeagueTab::GREAT;
    if (s == "ultra" || s == "ubl" || s == "2") return LeagueTab::ULTRA;
    if (s == "master" || s == "mbl" || s == "3") return LeagueTab::MASTER;
    if (s == "cup" || s == "event" || s == "cup/event" || s == "cup_event" || s == "4")
        return LeagueTab::CUP;
    // Settings-selected labels and batch options can carry a full league label such as
    // "Great League: Mega Edition(1500,mega)" or "Holiday Cup: Great League Edition".
    // Prefer an explicit standard-tier word (edition variants match their base tier),
    // then fall back to cup/event keywords when no standard tier is named.
    const int tier = standard_tier(s);
    if (tier == 3) return LeagueTab::MASTER;
    if (tier == 2) return LeagueTab::ULTRA;
    if (tier == 1) return LeagueTab::GREAT;
    if (contains_any(s, {"cup", "copa", "coupe", "pokal", "event", "holiday", "edition",
                         "remix", "little", "premier", "classic"}))
        return LeagueTab::CUP;
    return LeagueTab::AUTO;
}

inline const char *league_tab_name(LeagueTab tab) {
    switch (tab) {
        case LeagueTab::GREAT: return "great";
        case LeagueTab::ULTRA: return "ultra";
        case LeagueTab::MASTER: return "master";
        case LeagueTab::CUP: return "cup";
        default: return "auto";
    }
}

// A cup/event is a non-standard league: Holiday Cup, Mega Edition, seasonal cups, Remix,
// Premier/Little/Classic variants, or any league with metadata type/species rules or a
// non-standard CP cap.
inline bool is_cup_or_event(const LeagueInfo &info) {
    const std::string s = lower(info.label);
    if (contains_any(s, {"cup", "copa", "coupe", "pokal", "holiday", "edition", "event",
                         "remix", "little", "premier", "classic", "championship", "festival",
                         "bash", "challenge", "mega"}))
        return true;
    if (info.allowed_mask || info.banned_mask || !info.banned_species.empty() ||
        !info.banned_forms.empty() || info.unique_species)
        return true;
    if (info.cp_cap > 0 && info.cp_cap != 1500 && info.cp_cap != 2500) return true;
    return false;
}

inline LeagueTab league_tab_for(const LeagueInfo &info) {
    if (is_cup_or_event(info)) return LeagueTab::CUP;
    const int tier = standard_tier(lower(info.label));
    if (tier == 3) return LeagueTab::MASTER;
    if (tier == 2) return LeagueTab::ULTRA;
    if (tier == 1) return LeagueTab::GREAT;
    if (info.cp_cap <= 0) return LeagueTab::MASTER;
    if (info.cp_cap <= 1500) return LeagueTab::GREAT;
    if (info.cp_cap <= 2500) return LeagueTab::ULTRA;
    return LeagueTab::CUP;
}

inline bool matches_tab(const LeagueInfo &info, LeagueTab tab) {
    if (tab == LeagueTab::AUTO) return true;
    if (league_tab_for(info) == tab) return true;
    if (tab == LeagueTab::CUP) return false;
    const int want = tab == LeagueTab::GREAT ? 1 : tab == LeagueTab::ULTRA ? 2 :
                     tab == LeagueTab::MASTER ? 3 : 0;
    if (want == 0) return false;
    const std::string s = lower(info.label);
    // Edition/cup labels often carry the base league tier in their text, for example
    // "Great League: Mega Edition(1500,mega)" or "Holiday Cup: Great League Edition".
    // Match that normalized tier before treating the card as CUP-only.
    const int tier = standard_tier(s);
    if (tier != 0) return tier == want;
    // No tier word in the label: match by CP cap for capped standard tabs. Master has no
    // cap-based inference because uncapped cups also report cp_cap=0.
    if (tab == LeagueTab::GREAT) return info.cp_cap > 0 && info.cp_cap <= 1500;
    if (tab == LeagueTab::ULTRA) return info.cp_cap > 1500 && info.cp_cap <= 2500;
    return false;
}

// Best open league for the chosen tab. AUTO uses the rotation priority; a specific tab
// returns -1 when no open matching panel is visible (the caller scrolls/retries/pauses).
inline int pick_league_for_tab(const LeagueInfo *leagues, int count, LeagueTab tab) {
    if (!leagues || count <= 0) return -1;
    if (tab == LeagueTab::AUTO) return pick_league(leagues, count);
    int best = -1;
    for (int i = 0; i < count; ++i) {
        const LeagueInfo &l = leagues[i];
        if (l.locked || l.future || !l.interactable) continue;
        if (!matches_tab(l, tab)) continue;
        if (best < 0) { best = i; continue; }
        const bool standard_tab = tab == LeagueTab::GREAT || tab == LeagueTab::ULTRA ||
                                  tab == LeagueTab::MASTER;
        // For explicit standard tabs, prefer a plain standard league over an edition/cup
        // variant when both are visible; edition variants still win when they are the only match.
        const bool l_plain = !standard_tab || !is_cup_or_event(l);
        const bool b_plain = !standard_tab || !is_cup_or_event(leagues[best]);
        bool better = false;
        if (l_plain != b_plain) better = l_plain;
        else if (l.priority != leagues[best].priority) better = l.priority > leagues[best].priority;
        else if (l.cp_cap != leagues[best].cp_cap) better = l.cp_cap > leagues[best].cp_cap;
        else better = l.label < leagues[best].label;
        if (better) best = i;
    }
    return best;
}

// Whether a discovered league panel can currently be selected.
inline bool league_is_open(const LeagueInfo &info) {
    return !info.locked && !info.future && info.interactable;
}

// Normalized league label for matching: trims whitespace and leading selection markers
// ("*Great League: Mega Edition" -> "great league: mega edition").
inline std::string normalize_league_label(const std::string &raw) {
    size_t begin = 0, end = raw.size();
    while (end > begin && std::isspace(static_cast<unsigned char>(raw[end - 1]))) --end;
    while (begin < end) {
        const unsigned char c = static_cast<unsigned char>(raw[begin]);
        if (std::isspace(c) || c == '*' || c == '>' || c == '-') {
            ++begin;
            continue;
        }
        // Skip UTF-8 bullets / check marks used as selection markers.
        if (c == 0xE2 && begin + 2 < end && static_cast<unsigned char>(raw[begin + 1]) == 0x80 &&
            (static_cast<unsigned char>(raw[begin + 2]) == 0xA2 ||
             static_cast<unsigned char>(raw[begin + 2]) == 0xA0 ||
             static_cast<unsigned char>(raw[begin + 2]) == 0x94 ||
             static_cast<unsigned char>(raw[begin + 2]) == 0xA6)) {
            begin += 3;
            continue;
        }
        break;
    }
    std::string out;
    out.reserve(end - begin);
    bool space = false;
    for (size_t i = begin; i < end; ++i) {
        const unsigned char c = static_cast<unsigned char>(raw[i]);
        if (std::isspace(c)) {
            space = true;
            continue;
        }
        if (space && !out.empty()) out += ' ';
        space = false;
        out += char(std::tolower(c));
    }
    return out;
}

// Compares two league labels, ignoring selection markers, case, spacing and a trailing
// parenthesized rule summary added by rules_text().
inline bool league_label_matches(const std::string &a, const std::string &b) {
    auto base = [](std::string s) {
        const size_t paren = s.find('(');
        if (paren != std::string::npos) s.resize(paren);
        while (!s.empty() && s.back() == ' ') s.pop_back();
        return s;
    };
    const std::string na = base(normalize_league_label(a));
    const std::string nb = base(normalize_league_label(b));
    return !na.empty() && na == nb;
}

// Index of a league panel that is already active/selected for the requested tab. Matches
// the selected highlight, the last discovered league (by id, or by label for zero-id cup
// panels such as "*Great League: Mega Edition"), and the current widget league id. Returns
// -1 when no open panel is already selected.
inline int active_league_panel_index(const LeagueInfo *leagues, int count, LeagueTab tab,
                                     bool have_current, int64_t current_id,
                                     bool have_cached, const LeagueInfo &cached) {
    if (!leagues || count <= 0) return -1;
    auto tab_ok = [&](const LeagueInfo &l) { return tab == LeagueTab::AUTO || matches_tab(l, tab); };
    auto selectable = [](const LeagueInfo &l) { return !l.locked && !l.future; };
    int selected_index = -1;
    for (int i = 0; i < count; ++i) {
        if (!leagues[i].selected || !selectable(leagues[i]) || !tab_ok(leagues[i])) continue;
        if (have_cached && !cached.label.empty() &&
            league_label_matches(leagues[i].label, cached.label))
            return i;
        if (selected_index < 0) selected_index = i;
    }
    if (have_cached) {
        if (cached.league_id > 0) {
            for (int i = 0; i < count; ++i) {
                if (league_is_open(leagues[i]) && tab_ok(leagues[i]) &&
                    leagues[i].league_id == cached.league_id)
                    return i;
            }
        }
        if (!cached.label.empty()) {
            for (int i = 0; i < count; ++i) {
                if (!league_is_open(leagues[i]) || !tab_ok(leagues[i])) continue;
                if (leagues[i].league_id > 0 && cached.league_id > 0) continue;
                if (league_label_matches(leagues[i].label, cached.label)) return i;
            }
        }
    }
    if (have_current && current_id > 0) {
        for (int i = 0; i < count; ++i) {
            if (league_is_open(leagues[i]) && tab_ok(leagues[i]) &&
                leagues[i].league_id == current_id)
                return i;
        }
    }
    return selected_index;
}

inline int find_league_index_by_id(const LeagueInfo *leagues, int count, int64_t league_id) {
    if (!leagues || count <= 0 || league_id <= 0) return -1;
    for (int i = 0; i < count; ++i) {
        if (leagues[i].league_id == league_id) return i;
    }
    return -1;
}

struct LeagueTabPick {
    int index = -1;
    bool preserve_current = false;  // explicit choice already selected: never clobber it
    bool fallback = false;          // explicit choice unavailable: rotation fallback
};

// Chooses a league panel for the user's preference. An explicit tab preserves the currently
// selected open league when it matches that tab (even when another visible panel has a higher
// AUTO priority), and only falls back to rotation when the chosen league is unavailable.
// AUTO keeps the rotation priority pick.
inline LeagueTabPick pick_league_panel(const LeagueInfo *leagues, int count, LeagueTab tab,
                                       bool have_current, int64_t current_id) {
    LeagueTabPick out;
    if (!leagues || count <= 0) return out;
    if (tab != LeagueTab::AUTO && have_current) {
        const int current = find_league_index_by_id(leagues, count, current_id);
        if (current >= 0 && league_is_open(leagues[current]) && matches_tab(leagues[current], tab)) {
            out.index = current;
            out.preserve_current = true;
            return out;
        }
    }
    out.index = pick_league_for_tab(leagues, count, tab);
    if (out.index >= 0) return out;
    if (tab != LeagueTab::AUTO) {
        const int fallback = pick_league(leagues, count);
        if (fallback >= 0) {
            out.index = fallback;
            out.fallback = true;
        }
    }
    return out;
}

// Short rule summary for logs and the GBL status/HUD JSON.
inline std::string rules_text(const LeagueInfo &info) {
    std::string out = info.label.empty() ? "League" : info.label;
    out += "(";
    out += info.cp_cap > 0 ? std::to_string(info.cp_cap) : std::string("no-cap");
    if (info.mega_allowed) out += ",mega";
    if (info.allowed_mask || info.banned_mask) {
        out += ",allowed=0x";
        static const char *hex = "0123456789abcdef";
        char buf[9]{};
        for (int i = 7; i >= 0; --i) {
            buf[7 - i] = hex[(info.allowed_mask >> (i * 4)) & 0xF];
        }
        buf[8] = 0;
        out += buf;
        out += ",banned=0x";
        char bbuf[9]{};
        for (int i = 7; i >= 0; --i) {
            bbuf[7 - i] = hex[(info.banned_mask >> (i * 4)) & 0xF];
        }
        bbuf[8] = 0;
        out += bbuf;
    }
    if (!info.banned_species.empty()) out += ",banned-species=" + std::to_string(info.banned_species.size());
    if (!info.banned_forms.empty()) out += ",banned-forms=" + std::to_string(info.banned_forms.size());
    if (info.unique_species) out += ",species-dedup";
    out += ")";
    return out;
}

inline std::string leagues_summary(const LeagueInfo *leagues, int count, int selected) {
    std::string out;
    for (int i = 0; i < count; ++i) {
        if (!out.empty()) out += "; ";
        if (i == selected) out += "*";
        out += rules_text(leagues[i]);
        if (leagues[i].locked) out += "[locked]";
        if (!leagues[i].interactable) out += "[disabled]";
        if (leagues[i].future) out += "[future]";
    }
    return out;
}

// PGRazor PvP meta rank position for a species in a league (0 when unranked).
inline int pvp_species_position(int species_index, bool shadow, int league) {
    const pgr_pvp::Keep rank = pgr_pvp::species_rank(species_index, shadow, league);
    return rank.league >= 0 ? rank.rank : 0;
}

// IV stat-product rank for the species in a league (0 when it cannot fit the cap).
inline int pvp_iv_position(int species_index, int league, int attack, int defense, int stamina) {
    return pgr_pvp::rank(species_index, league, attack, defense, stamina);
}

struct TeamCandidate {
    std::string name;      // species nickname or default species name for party matching
    int species = 0;       // snapshot index for pvp_rank
    int dex_id = 0;        // game HoloPokemonId / pokedex number
    int form = 0;          // PokemonDisplayProto.Form value
    bool shadow = false;
    bool mega_evolved = false;
    bool mega_capable = false;
    int cp = 0;
    int type[2] = {0, 0};
    bool types_known = true;  // false when GameMaster type lookup failed: keep the box entry
    int species_rank = 0;  // PvPoke meta position (1 = best, 0 = unranked)
    int iv_rank = 0;       // IV stat-product rank 1..4096 (0 = unknown)
    int iv_attack = -1;    // IVs 0..15 (-1 = unknown)
    int iv_defense = -1;
    int iv_stamina = -1;
    int charged_moves = 0;    // 0..2 known charged moves
    bool charged_distinct = false;  // two different charged moves (bait + coverage)
    double pvp_score = 0;  // optional pre-computed PvP viability score
};

// Fills the PGRazor PvP meta position and IV rank on a candidate before scoring.
inline void fill_pvp_ranks(TeamCandidate &c, bool shadow, int league, int attack, int defense,
                           int stamina) {
    c.species_rank = pvp_species_position(c.species, shadow, league);
    c.iv_rank = pvp_iv_position(c.species, league, attack, defense, stamina);
    c.iv_attack = attack;
    c.iv_defense = defense;
    c.iv_stamina = stamina;
}

// PvP IV role bonus. CP-capped leagues (Great 1500 / Ultra 2500) reward bulk: low Attack
// gives a higher level under the cap, so Defense + Stamina carry more value than Attack.
// Uncapped Master League rewards near-perfect 15/15/15 IVs. Returns 0..0.6.
inline double iv_role_bonus(const TeamCandidate &c, const LeagueInfo &league) {
    if (c.iv_attack < 0 || c.iv_defense < 0 || c.iv_stamina < 0) return 0.0;
    const int a = std::max(0, std::min(15, c.iv_attack));
    const int d = std::max(0, std::min(15, c.iv_defense));
    const int s = std::max(0, std::min(15, c.iv_stamina));
    if (league.cp_cap > 0) {
        const double bulk = double(d + s) - double(a);  // -15 .. 30
        return 0.6 * std::max(0.0, bulk) / 30.0;
    }
    return 0.6 * double(a + d + s) / 45.0;
}

// Second charged move bonus: a dual-move set enables bait + coverage and is scored higher
// than a single-move set; distinct move ids add a small coverage bonus. Single-move sets keep
// their existing score (no penalty) so the single-move fallback is preserved.
inline double charged_move_bonus(const TeamCandidate &c) {
    if (c.charged_moves < 2) return 0.0;
    return 0.8 + (c.charged_distinct ? 0.2 : 0.0);
}

// Dynamic league eligibility: CP cap, Mega-form eligibility in Mega editions, and the active
// league's type allow/ban lists. Returns false and an optional reason when not legal.
inline bool eligible(const TeamCandidate &c, const LeagueInfo &league, const char **why = nullptr) {
    auto reject = [&](const char *reason) {
        if (why) *why = reason;
        return false;
    };
    // Unknown types (type lookup failed) never drop a valid box entry from standard leagues;
    // cup type masks still apply whenever the GameMaster types were read.
    if (league.banned_mask && c.types_known &&
        ((type_bit(c.type[0]) | type_bit(c.type[1])) & league.banned_mask))
        return reject("banned type");
    if (league.allowed_mask && c.types_known) {
        const uint32_t bits = type_bit(c.type[0]) | type_bit(c.type[1]);
        if ((bits & league.allowed_mask) == 0) return reject("type not allowed in cup");
    }
    for (int banned : league.banned_species) {
        if (banned && (banned == c.dex_id || banned == c.species)) return reject("banned species");
    }
    for (int banned : league.banned_forms) {
        if (banned && banned == c.form) return reject("banned form");
    }
    // Mega-Evolved Pokemon are legal only in leagues whose live metadata allows Mega Evolution.
    if (c.mega_evolved && !league.mega_allowed) return reject("Mega Evolution not allowed in league");
    // In Mega editions Mega-Evolved Pokemon are not excluded by a CP cap.
    const bool mega_exempt = league.mega_allowed && c.mega_evolved;
    if (league.cp_cap > 0 && c.cp > league.cp_cap && !mega_exempt)
        return reject("over CP cap");
    if (why) *why = nullptr;
    return true;
}

// Candidate weight: PGRazor PvP meta viability (pvp_rank / pvp_data) is weighted ahead of raw
// IV rank, so a well-ranked meta species beats a rank-1 IV on a weak species.
inline double candidate_score(const TeamCandidate &c, const LeagueInfo &league) {
    if (!eligible(c, league)) return 0.0;
    double meta = 0.0;
    if (c.species_rank > 0) meta = 1000.0 / (c.species_rank + 10.0);
    if (c.pvp_score > 0.0) meta += c.pvp_score * 25.0;
    double iv = 0.0;
    if (c.iv_rank > 0) iv = 200.0 / (c.iv_rank + 10.0);
    double cp_bonus = 0.0;
    if (league.cp_cap > 0 && c.cp > 0) {
        cp_bonus = 0.05 * c.cp / double(league.cp_cap);
    }
    // Meta range is about 0..909, IV range is capped near 18: meta always wins ties.
    // IV role and second-move bonuses are small tie-breakers within the same meta rank.
    return meta * 10.0 + iv + cp_bonus + iv_role_bonus(c, league) + charged_move_bonus(c);
}

// Fills out[] with candidate indexes sorted by score (best first), filtered by league rules.
inline int rank_team(const TeamCandidate *candidates, int count, const LeagueInfo &league, int *out,
                     int out_cap) {
    if (!candidates || count <= 0 || !out || out_cap <= 0) return 0;
    std::vector<std::pair<double, int>> scored;
    scored.reserve(size_t(count));
    std::vector<int> used_dex;
    for (int i = 0; i < count; ++i) {
        const double score = candidate_score(candidates[i], league);
        if (score <= 0.0) continue;
        if (league.unique_species) {
            const int dex = candidates[i].dex_id ? candidates[i].dex_id : candidates[i].species;
            bool seen = false;
            for (int u : used_dex) seen = seen || u == dex;
            if (seen) continue;
            used_dex.push_back(dex);
        }
        scored.emplace_back(score, i);
    }
    std::stable_sort(scored.begin(), scored.end(),
                     [](const std::pair<double, int> &a, const std::pair<double, int> &b) {
                         if (a.first != b.first) return a.first > b.first;
                         return a.second < b.second;
                     });
    const int n = std::min<int>(out_cap, int(scored.size()));
    for (int i = 0; i < n; ++i) out[i] = scored[size_t(i)].second;
    return n;
}

// Per-league team selection preferences (persisted per account/profile by the modal).
struct TeamPrefs {
    int preferred_slot = 0;     // 0 any, 1..3 preferred battle-party slot for the lead pick
    std::string preferred_name; // optional species/party name to prefer when eligible
    bool auto_pick = true;      // false: keep the game's current party and just confirm
};

// True when the user pinned the pre-made party (auto-pick off, a party slot, or a party
// name). The runner then keeps the league and party already selected in the game and
// only validates/confirms that party before queueing; it never rotates leagues or
// re-opens the party picker.
inline bool team_is_pinned(const TeamPrefs &prefs) {
    return !prefs.auto_pick || (prefs.preferred_slot >= 1 && prefs.preferred_slot <= 3) ||
           !prefs.preferred_name.empty();
}

inline const char *team_pin_reason(const TeamPrefs &prefs) {
    if (!prefs.auto_pick) return "auto-pick off";
    if (prefs.preferred_slot >= 1 && prefs.preferred_slot <= 3) return "party slot pinned";
    if (!prefs.preferred_name.empty()) return "party name pinned";
    return "auto";
}

struct TeamPick {
    int order[3] = {-1, -1, -1};
    int count = 0;
    bool paused = false;        // no valid party: pause safely instead of submitting
    bool preferred_used = false;
    std::string reason;         // short status reason for logs and the modal
};

inline bool team_name_matches(const TeamCandidate &c, const std::string &want) {
    if (want.empty()) return false;
    const std::string w = lower(want);
    const std::string n = lower(c.name);
    if (!n.empty() && (n == w || n.find(w) != std::string::npos)) return true;
    if (c.dex_id > 0 && std::to_string(c.dex_id) == w) return true;
    if (c.species > 0 && std::to_string(c.species) == w) return true;
    return false;
}

// Picks the team for a league/cup. A preferred slot/name is honored only when that
// Pokemon is eligible; otherwise the next valid ranked party is used and the reason is
// returned. With no eligible party the result is paused=true (never an abort).
inline TeamPick pick_team_for_league(const TeamCandidate *candidates, int count,
                                     const LeagueInfo &league, const TeamPrefs &prefs) {
    TeamPick out;
    if (!candidates || count <= 0) {
        out.paused = true;
        out.reason = "no candidates";
        return out;
    }
    if (!prefs.auto_pick) {
        out.reason = "auto-pick off";
        return out;
    }
    int ranked[3] = {-1, -1, -1};
    const int n = rank_team(candidates, count, league, ranked, 3);
    if (n <= 0) {
        out.paused = true;
        out.reason = std::string("no eligible party for ") +
                     (league.label.empty() ? std::string("league") : league.label);
        return out;
    }
    int preferred = -1;
    if (!prefs.preferred_name.empty()) {
        for (int i = 0; i < count; ++i) {
            if (!team_name_matches(candidates[i], prefs.preferred_name)) continue;
            const char *why = nullptr;
            if (!eligible(candidates[i], league, &why)) {
                out.reason = "preferred party ineligible: " + prefs.preferred_name + " (" +
                             (why ? why : "not eligible") + ")";
                continue;
            }
            preferred = i;
            break;
        }
        if (preferred < 0 && out.reason.empty())
            out.reason = "preferred party missing: " + prefs.preferred_name;
    }
    if (preferred >= 0) {
        out.order[out.count++] = preferred;
        out.preferred_used = true;
        for (int i = 0; i < n && out.count < 3; ++i)
            if (ranked[i] != preferred) out.order[out.count++] = ranked[i];
    } else {
        for (int i = 0; i < n; ++i) out.order[out.count++] = ranked[i];
    }
    if (out.count <= 0) {
        out.paused = true;
        if (out.reason.empty()) out.reason = "no valid party";
        return out;
    }
    if (prefs.preferred_slot >= 1 && prefs.preferred_slot <= 3) {
        const int target = std::min(prefs.preferred_slot - 1, out.count - 1);
        if (target > 0) {
            const int lead = out.order[0];
            for (int i = 0; i < target; ++i) out.order[i] = out.order[i + 1];
            out.order[target] = lead;
        }
    }
    if (out.reason.empty()) out.reason = out.preferred_used ? "preferred party used" : "ranked";
    return out;
}

// Best matching PvPoke league index for a live CP cap (Great 1500, Ultra 2500, Master uncapped).
inline int pvp_league_for_cap(int cp_cap) {
    if (cp_cap <= 0) return 2;
    if (cp_cap <= 1500) return 0;
    if (cp_cap <= 2500) return 1;
    return 2;
}

}  // namespace pgr_gbl_league
