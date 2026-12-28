#pragma once
// Mathematical GBL prediction engine: type chart, Bayesian foe move pool, energy interval,
// bait/nuke tracking, Shield-EV, net matchup delta, local EWMA prior and fast-move phase.
// Fixed-size only: no heap allocation, no STL containers and strictly noexcept on hot paths.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include "gbl_pvp_priors_data.h"

namespace pgr_gbl_predict {

constexpr int kTypeCount = 18;
constexpr double kImmuneMultiplier = 0.390625;

// HoloPokemonType order: Normal, Fighting, Flying, Poison, Ground, Rock, Bug, Ghost,
// Steel, Fire, Water, Grass, Electric, Psychic, Ice, Dragon, Dark, Fairy.
// Row = attacking type, column = defending type. +1 super effective, -1 resisted,
// -2 immunity (Pokemon GO maps immunity to double resistance 0.390625).
inline constexpr int8_t kTypeChart[kTypeCount][kTypeCount] = {
    //NOR FIG FLY POI GRO ROC BUG GHO STE FIR WAT GRA ELE PSY ICE DRA DAR FAI
    {  0,  0,  0,  0,  0, -1,  0, -2, -1,  0,  0,  0,  0,  0,  0,  0,  0,  0},  // normal
    {  1,  0, -1, -1,  0,  1, -1, -2,  1,  0,  0,  0,  0, -1,  1,  0,  1, -1},  // fighting
    {  0,  1,  0,  0,  0, -1,  1,  0, -1,  0,  0,  1, -1,  0,  0,  0,  0,  0},  // flying
    {  0,  0,  0, -1, -1, -1,  0, -1, -2,  0,  0,  1,  0,  0,  0,  0,  0,  1},  // poison
    {  0,  0, -2,  1,  0,  1, -1,  0,  1,  1,  0, -1,  1,  0,  0,  0,  0,  0},  // ground
    {  0, -1,  1,  0, -1,  0,  1,  0, -1,  1,  0,  0,  0,  0,  1,  0,  0,  0},  // rock
    {  0, -1, -1, -1,  0,  0,  0, -1, -1, -1,  0,  1,  0,  1,  0,  0,  1, -1},  // bug
    { -2,  0,  0,  0,  0,  0,  0,  1,  0,  0,  0,  0,  0,  1,  0,  0, -1,  0},  // ghost
    {  0,  0,  0,  0,  0,  1,  0,  0, -1, -1, -1,  0, -1,  0,  1,  0,  0,  1},  // steel
    {  0,  0,  0,  0,  0, -1,  1,  0,  1, -1, -1,  1,  0,  0,  1, -1,  0,  0},  // fire
    {  0,  0,  0,  0,  1,  1,  0,  0,  0,  1, -1, -1,  0,  0,  0, -1,  0,  0},  // water
    {  0,  0, -1, -1,  1,  1, -1,  0, -1, -1,  1, -1,  0,  0,  0, -1,  0,  0},  // grass
    {  0,  0,  1,  0, -2,  0,  0,  0,  0,  0,  1, -1, -1,  0,  0, -1,  0,  0},  // electric
    {  0,  1,  0,  1,  0,  0,  0,  0, -1,  0,  0,  0,  0, -1,  0,  0, -2,  0},  // psychic
    {  0,  0,  1,  0,  1,  0,  0,  0, -1, -1, -1,  1,  0,  0, -1,  1,  0,  0},  // ice
    {  0,  0,  0,  0,  0,  0,  0,  0, -1,  0,  0,  0,  0,  0,  0,  1,  0, -2},  // dragon
    {  0, -1,  0,  0,  0,  0,  0,  1,  0,  0,  0,  0,  0,  1,  0,  0, -1, -1},  // dark
    {  0,  1,  0, -1,  0,  0,  0,  0, -1, -1,  0,  0,  0,  0,  0,  1,  1,  0},  // fairy
};

constexpr double type_step_value(int8_t change) noexcept {
    return change > 0 ? 1.6 : (change == -1 ? 0.625 : (change == -2 ? kImmuneMultiplier : 1.0));
}

struct TypeMatrix {
    double value[kTypeCount][kTypeCount];
    constexpr TypeMatrix() noexcept : value{} {
        for (int move = 0; move < kTypeCount; ++move)
            for (int defend = 0; defend < kTypeCount; ++defend)
                value[move][defend] = type_step_value(kTypeChart[move][defend]);
    }
};
inline constexpr TypeMatrix kTypeMatrix{};

inline constexpr int8_t type_chart_step(int move_type, int defend_type) noexcept {
    if (move_type < 1 || move_type > kTypeCount || defend_type < 1 || defend_type > kTypeCount)
        return 0;
    return kTypeChart[move_type - 1][defend_type - 1];
}

inline constexpr double type_multiplier(int move_type, int defend_type) noexcept {
    if (move_type < 1 || move_type > kTypeCount || defend_type < 1 || defend_type > kTypeCount)
        return 1.0;
    return kTypeMatrix.value[move_type - 1][defend_type - 1];
}

inline constexpr bool is_immune_type(int move_type, int defend_type) noexcept {
    return type_chart_step(move_type, defend_type) == -2;
}

inline constexpr double effectiveness(int move_type, const int defender[2]) noexcept {
    if (move_type < 1 || move_type > kTypeCount) return 1.0;
    double mult = 1.0;
    for (int i = 0; i < 2; ++i) {
        const int d = defender[i];
        if (d >= 1 && d <= kTypeCount && (i == 0 || d != defender[0]))
            mult *= type_multiplier(move_type, d);
    }
    return mult;
}

inline constexpr double stab(int move_type, const int types[2]) noexcept {
    return move_type > 0 && (move_type == types[0] || move_type == types[1]) ? 1.2 : 1.0;
}

inline double damage_estimate(double power, double attack, double defense, int move_type,
                              const int attacker_types[2], const int defender_types[2]) noexcept {
    if (!(power > 0.0) || !(attack > 0.0) || !(defense > 0.0)) return 0.0;
    return std::floor(0.5 * power * (attack / defense) * stab(move_type, attacker_types) *
                      effectiveness(move_type, defender_types)) + 1.0;
}

// ---------------------------------------------------------------------------
// Static PvPoke priors + move_buffs.json (107 buff/debuff moves).
// The generated table is header-only so gbl_autopvp.cpp host tests stay linkable
// with no additional strong or weak symbols. Lookup keys follow the bundle:
//   dex:<id>[t1/t2] -> dex:<id> -> "*" generic, with 0/0 typing inheriting the
//   session's last valid typing, and every probability floored at 1e-4.
// ---------------------------------------------------------------------------
constexpr double kPriorFloor = 1e-4;
constexpr int kPriorMaxMoves = 256;

inline char prior_upper(char c) noexcept {
    return (c >= 'a' && c <= 'z') ? char(c - 'a' + 'A') : c;
}

inline int prior_compare_ci(const char *a, const char *b) noexcept {
    if (!a) a = "";
    if (!b) b = "";
    while (*a && *b) {
        const char ca = prior_upper(*a++);
        const char cb = prior_upper(*b++);
        if (ca != cb) return ca < cb ? -1 : 1;
    }
    if (*a) return 1;
    if (*b) return -1;
    return 0;
}

inline void prior_append_int(char *buf, int &len, int value) noexcept {
    if (value < 0) {
        if (len < 31) buf[len++] = '-';
        value = -value;
    }
    char digits[12];
    int n = 0;
    do {
        digits[n++] = char('0' + value % 10);
        value /= 10;
    } while (value > 0 && n < 11);
    while (n > 0 && len < 31) buf[len++] = digits[--n];
}

struct PriorMoveProb {
    const char *move = nullptr;
    double probability = 0.0;
};

struct PriorLookup {
    int last_valid_types[2] = {0, 0};

    static bool valid_typing(int t1, int t2) noexcept {
        return t1 >= 1 && t1 <= kTypeCount && t2 >= 0 && t2 <= kTypeCount;
    }

    void note_typing(int t1, int t2) noexcept {
        if (valid_typing(t1, t2)) {
            last_valid_types[0] = t1;
            last_valid_types[1] = t2;
        }
    }

    void reset() noexcept {
        last_valid_types[0] = 0;
        last_valid_types[1] = 0;
    }

    static const pgr_gbl_prior_data::PriorSpeciesRow *find_key(const char *key) noexcept {
        if (!key) return nullptr;
        int lo = 0;
        int hi = pgr_gbl_prior_data::kPriorSpeciesCount - 1;
        while (lo <= hi) {
            const int mid = lo + (hi - lo) / 2;
            const int cmp = prior_compare_ci(pgr_gbl_prior_data::kPriorSpecies[mid].key, key);
            if (cmp == 0) return &pgr_gbl_prior_data::kPriorSpecies[mid];
            if (cmp < 0) lo = mid + 1;
            else hi = mid - 1;
        }
        return nullptr;
    }

    static void typed_key(char *buf, int &len, int dex, int t1, int t2) noexcept {
        const char prefix[] = "dex:";
        for (int i = 0; i < 4 && len < 31; ++i) buf[len++] = prefix[i];
        prior_append_int(buf, len, dex);
        if (len < 31) buf[len++] = '[';
        prior_append_int(buf, len, t1);
        if (len < 31) buf[len++] = '/';
        prior_append_int(buf, len, t2);
        if (len < 31) buf[len++] = ']';
        buf[len] = '\0';
    }

    static void base_key(char *buf, int &len, int dex) noexcept {
        const char prefix[] = "dex:";
        for (int i = 0; i < 4 && len < 31; ++i) buf[len++] = prefix[i];
        prior_append_int(buf, len, dex);
        buf[len] = '\0';
    }

    /** Resolve dex:<id>[t1/t2] -> dex:<id> -> "*"; 0/0 typing inherits the session typing. */
    const char *resolve_key(int dex, int t1, int t2) const noexcept {
        if (dex <= 0) return "*";
        int use1 = t1;
        int use2 = t2;
        if (!valid_typing(use1, use2)) {
            if (valid_typing(last_valid_types[0], last_valid_types[1])) {
                use1 = last_valid_types[0];
                use2 = last_valid_types[1];
            } else {
                use1 = 0;
                use2 = 0;
            }
        }
        char buf[32];
        int len = 0;
        if (valid_typing(use1, use2)) {
            typed_key(buf, len, dex, use1, use2);
            if (const pgr_gbl_prior_data::PriorSpeciesRow *row = find_key(buf)) return row->key;
        }
        len = 0;
        base_key(buf, len, dex);
        if (const pgr_gbl_prior_data::PriorSpeciesRow *row = find_key(buf)) return row->key;
        return "*";
    }

    const pgr_gbl_prior_data::PriorSpeciesRow *row_for(int dex, int t1, int t2) const noexcept {
        return find_key(resolve_key(dex, t1, t2));
    }

    double raw_probability(int dex, int t1, int t2, const char *move) const noexcept {
        if (!move || !move[0]) return 0.0;
        const pgr_gbl_prior_data::PriorSpeciesRow *row = row_for(dex, t1, t2);
        if (!row) return 0.0;
        for (int i = row->begin; i < row->end; ++i) {
            const pgr_gbl_prior_data::PriorMoveEntry &entry = pgr_gbl_prior_data::kPriorEntries[i];
            if (prior_compare_ci(entry.move, move) == 0) return entry.prior;
        }
        return 0.0;
    }

    // Applies the BayesianMoveScorer floor (1e-4) and renormalizes, matching the Python loader.
    static int floored_values(const pgr_gbl_prior_data::PriorSpeciesRow *row, double *out,
                              int capacity) noexcept {
        if (!row || !out || capacity <= 0) return 0;
        const int n = row->end - row->begin;
        const int m = n > capacity ? capacity : n;
        if (m <= 0) return 0;
        double total = 0.0;
        for (int i = 0; i < m; ++i) {
            const double p = pgr_gbl_prior_data::kPriorEntries[row->begin + i].prior;
            total += p > 0.0 ? p : 0.0;
        }
        if (!(total > 0.0)) return 0;
        for (int i = 0; i < m; ++i) {
            const double p = pgr_gbl_prior_data::kPriorEntries[row->begin + i].prior;
            out[i] = p > 0.0 ? p / total : 0.0;
        }
        const double floor = kPriorFloor;
        const double boost = floor / std::max(1e-12, 1.0 - double(m) * floor);
        for (int iteration = 0; iteration < 8; ++iteration) {
            double sum = 0.0;
            for (int i = 0; i < m; ++i) sum += out[i] > 0.0 ? out[i] : 0.0;
            if (!(sum > 0.0)) return 0;
            for (int i = 0; i < m; ++i) out[i] = out[i] > 0.0 ? out[i] / sum : 0.0;
            bool below = false;
            for (int i = 0; i < m; ++i) {
                if (out[i] < floor) {
                    out[i] = boost;
                    below = true;
                }
            }
            if (!below) break;
        }
        double sum = 0.0;
        for (int i = 0; i < m; ++i) sum += out[i] > 0.0 ? out[i] : 0.0;
        if (sum > 0.0) {
            for (int i = 0; i < m; ++i) out[i] = out[i] > 0.0 ? out[i] / sum : 0.0;
        }
        return m;
    }

    double probability(int dex, int t1, int t2, const char *move) const noexcept {
        if (!move || !move[0]) return 0.0;
        const pgr_gbl_prior_data::PriorSpeciesRow *row = row_for(dex, t1, t2);
        if (!row) return 0.0;
        if (row->end - row->begin > kPriorMaxMoves) return 0.0;
        double values[kPriorMaxMoves];
        const int m = floored_values(row, values, kPriorMaxMoves);
        for (int i = 0; i < m; ++i) {
            const pgr_gbl_prior_data::PriorMoveEntry &entry = pgr_gbl_prior_data::kPriorEntries[row->begin + i];
            if (prior_compare_ci(entry.move, move) == 0) return values[i];
        }
        return 0.0;
    }

    int distribution(int dex, int t1, int t2, PriorMoveProb *out, int capacity) const noexcept {
        const pgr_gbl_prior_data::PriorSpeciesRow *row = row_for(dex, t1, t2);
        if (!row || row->end - row->begin > kPriorMaxMoves) return 0;
        if (!out || capacity <= 0) return 0;
        double values[kPriorMaxMoves];
        const int m = floored_values(row, values, kPriorMaxMoves);
        int written = 0;
        for (int i = 0; i < m && written < capacity; ++i) {
            out[written].move = pgr_gbl_prior_data::kPriorEntries[row->begin + i].move;
            out[written].probability = values[i];
            ++written;
        }
        return written;
    }

    int pool_size(int dex, int t1, int t2) const noexcept {
        const pgr_gbl_prior_data::PriorSpeciesRow *row = row_for(dex, t1, t2);
        return row ? row->end - row->begin : 0;
    }
};

inline const pgr_gbl_prior_data::MoveBuffRow *move_buff(const char *move) noexcept {
    if (!move || !move[0]) return nullptr;
    int lo = 0;
    int hi = pgr_gbl_prior_data::kMoveBuffCount - 1;
    while (lo <= hi) {
        const int mid = lo + (hi - lo) / 2;
        const int cmp = prior_compare_ci(pgr_gbl_prior_data::kMoveBuffs[mid].move, move);
        if (cmp == 0) return &pgr_gbl_prior_data::kMoveBuffs[mid];
        if (cmp < 0) lo = mid + 1;
        else hi = mid - 1;
    }
    return nullptr;
}

inline const pgr_gbl_prior_data::MoveMetaRow *move_meta(const char *move) noexcept {
    if (!move || !move[0]) return nullptr;
    int lo = 0;
    int hi = pgr_gbl_prior_data::kMoveMetaCount - 1;
    while (lo <= hi) {
        const int mid = lo + (hi - lo) / 2;
        const int cmp = prior_compare_ci(pgr_gbl_prior_data::kMoveMeta[mid].move, move);
        if (cmp == 0) return &pgr_gbl_prior_data::kMoveMeta[mid];
        if (cmp < 0) lo = mid + 1;
        else hi = mid - 1;
    }
    return nullptr;
}

// MoveBuffBits values matching smart_battle.hpp: ATK-=1, ATK+=2, DEF-=4, DEF+=8.
inline int move_buff_bits(const char *move) noexcept {
    const pgr_gbl_prior_data::MoveBuffRow *info = move_buff(move);
    if (!info) return 0;
    const int self_atk = info->target == 0 ? info->atk_delta : 0;
    const int self_def = info->target == 0 ? info->def_delta : 0;
    const int target_atk = info->target == 1 ? info->atk_delta : 0;
    const int target_def = info->target == 1 ? info->def_delta : 0;
    int mask = 0;
    if (self_atk > 0 || target_atk > 0) mask |= 2;
    if (self_atk < 0 || target_atk < 0) mask |= 1;
    if (self_def > 0 || target_def > 0) mask |= 8;
    if (self_def < 0 || target_def < 0) mask |= 4;
    return mask;
}

// Bounded tie-break bonus using dpe, energy cost and buff pressure; always 0 for observed slots.
inline double prior_tie_break_bonus(const char *move_name, bool observed = false) noexcept {
    if (observed || !move_name || !move_name[0]) return 0.0;
    double bonus = 0.0;
    if (const pgr_gbl_prior_data::MoveMetaRow *meta = move_meta(move_name)) {
        double dpe = meta->dpe > 0.0 ? meta->dpe : 0.0;
        if (dpe > 3.0) dpe = 3.0;
        double cost = meta->energy_cost > 0.0 ? meta->energy_cost : 0.0;
        if (cost > 80.0) cost = 80.0;
        bonus += 0.02 * dpe + 0.0005 * cost;
    }
    if (const pgr_gbl_prior_data::MoveBuffRow *info = move_buff(move_name)) {
        const double raw = info->expected_atk + info->expected_def;
        double pressure = info->target == 1 ? -raw : raw;
        if (pressure < -3.0) pressure = -3.0;
        if (pressure > 3.0) pressure = 3.0;
        bonus += 0.02 * pressure;
    }
    if (bonus < -0.25) bonus = -0.25;
    if (bonus > 0.25) bonus = 0.25;
    return bonus;
}
// ---------------------------------------------------------------------------
// Bayesian move pool. prior stays immutable; posterior is the observed update.
// Impossible high-cost candidates are zeroed and marked impossible.
// ---------------------------------------------------------------------------
constexpr int kMovePoolMax = 8;

enum class MoveOrigin : uint8_t { PRIOR = 0, OBSERVED = 1 };

struct MoveBelief {
    int type = 0;
    int power = 0;
    int energy = 0;
    double prior = 0.0;
    double posterior = 0.0;
    uint8_t observed = 0;
    uint8_t impossible = 0;
};

struct MovePool {
    bool charged = false;
    int max_slots = 2;
    int count = 0;
    int observed_distinct = 0;
    int observed_types[2] = {0, 0};
    MoveBelief moves[kMovePoolMax]{};

    void reset(bool is_charged = false, int slots = 2) noexcept {
        charged = is_charged;
        max_slots = slots < 1 ? 1 : (slots > kMovePoolMax ? kMovePoolMax : slots);
        count = 0;
        observed_distinct = 0;
        observed_types[0] = 0;
        observed_types[1] = 0;
        for (int i = 0; i < kMovePoolMax; ++i) moves[i] = MoveBelief{};
    }

    bool init(const int *types, const int *powers, const int *energies, int n,
              bool is_charged, int slots = 2) noexcept {
        reset(is_charged, slots);
        if (!types || n <= 0) return false;
        count = n > kMovePoolMax ? kMovePoolMax : n;
        const double prior = 1.0 / double(count);
        for (int i = 0; i < count; ++i) {
            moves[i].type = types[i];
            moves[i].power = powers ? powers[i] : 0;
            moves[i].energy = energies ? energies[i] : 0;
            moves[i].prior = prior;
            moves[i].posterior = prior;
        }
        return count > 0;
    }

    MoveOrigin origin(int index) const noexcept {
        if (index < 0 || index >= count) return MoveOrigin::PRIOR;
        return moves[index].observed ? MoveOrigin::OBSERVED : MoveOrigin::PRIOR;
    }

    double probability(int type) const noexcept {
        double sum = 0.0;
        for (int i = 0; i < count; ++i)
            if (moves[i].type == type) sum += moves[i].posterior;
        return sum;
    }

    int impossible_count() const noexcept {
        int n = 0;
        for (int i = 0; i < count; ++i) n += moves[i].impossible ? 1 : 0;
        return n;
    }

    int observed_count() const noexcept {
        int n = 0;
        for (int i = 0; i < count; ++i) n += moves[i].observed ? 1 : 0;
        return n;
    }

    void normalize_posteriors() noexcept {
        double sum = 0.0;
        for (int i = 0; i < count; ++i) {
            if (moves[i].impossible || moves[i].posterior < 0.0) moves[i].posterior = 0.0;
            sum += moves[i].posterior;
        }
        if (sum > 0.0) {
            for (int i = 0; i < count; ++i) moves[i].posterior /= sum;
        }
    }

    void note_observed_type(int type) noexcept {
        for (int i = 0; i < 2 && i < max_slots; ++i)
            if (observed_types[i] == type) return;
        if (observed_distinct < 2 && observed_distinct < max_slots)
            observed_types[observed_distinct++] = type;
    }

    void observe_throw(int type, int power, int energy, double max_energy_available = -1.0) noexcept {
        if (type < 1 || type > kTypeCount) return;
        if (max_energy_available > 0.0) {
            for (int i = 0; i < count; ++i) {
                if (!moves[i].observed && moves[i].energy > 0 &&
                    double(moves[i].energy) > max_energy_available + 1e-6) {
                    moves[i].posterior = 0.0;
                    moves[i].impossible = 1;
                }
            }
        }
        int match = -1;
        for (int i = 0; i < count; ++i) {
            if (moves[i].impossible || moves[i].type != type) continue;
            if (energy <= 0 || moves[i].energy == energy) { match = i; break; }
            if (match < 0) match = i;
        }
        if (match < 0) {
            if (count < kMovePoolMax) {
                MoveBelief &m = moves[count++];
                m = MoveBelief{};
                m.type = type;
                m.power = power > 0 ? power : 0;
                m.energy = energy > 0 ? energy : 0;
                m.prior = 0.0;  // observed-only entry: never faked into PRIOR
                m.posterior = 1.0;
                m.observed = 1;
                note_observed_type(type);
            }
            normalize_posteriors();
            return;
        }
        MoveBelief &hit = moves[match];
        if (!hit.observed) {
            hit.observed = 1;
            note_observed_type(type);
        }
        if (power > 0) hit.power = power;
        if (energy > 0) hit.energy = energy;
        for (int i = 0; i < count; ++i) {
            MoveBelief &m = moves[i];
            if (m.impossible) {
                m.posterior = 0.0;
            } else if (m.observed) {
                m.posterior = m.prior * 4.0 + 0.5;
            } else if (observed_distinct >= max_slots) {
                m.posterior = 0.0;
                m.impossible = 1;
            } else if (m.type == type) {
                m.posterior = m.prior * 4.0 + 0.5;
            } else {
                m.posterior = m.prior;
            }
        }
        normalize_posteriors();
    }

    void observe_fast(int type, int power, double max_energy_available = -1.0) noexcept {
        if (type < 1 || type > kTypeCount) return;
        if (max_energy_available > 0.0) {
            for (int i = 0; i < count; ++i) {
                if (!moves[i].observed && moves[i].energy > 0 &&
                    double(moves[i].energy) > max_energy_available + 1e-6) {
                    moves[i].posterior = 0.0;
                    moves[i].impossible = 1;
                }
            }
        }
        int match = -1;
        for (int i = 0; i < count; ++i)
            if (!moves[i].impossible && moves[i].type == type) { match = i; break; }
        if (match < 0 && count < kMovePoolMax) {
            MoveBelief &m = moves[count++];
            m = MoveBelief{};
            m.type = type;
            m.power = power > 0 ? power : 0;
            m.prior = 0.0;
            m.posterior = 1.0;
            m.observed = 1;
            match = count - 1;
        }
        if (match < 0) {
            normalize_posteriors();
            return;
        }
        moves[match].observed = 1;
        if (power > 0) moves[match].power = power;
        observed_distinct = 1;
        observed_types[0] = type;
        observed_types[1] = 0;
        moves[match].posterior = moves[match].prior * 4.0 + 0.5;
        for (int i = 0; i < count; ++i) {
            if (i == match) continue;
            moves[i].posterior = 0.0;
            moves[i].impossible = 1;
        }
        normalize_posteriors();
    }
};

// ---------------------------------------------------------------------------
// Energy interval bounds [min_e, max_e, point_e] with desync widening.
// Fast move ticks grow the interval; confirmed throws subtract cost. A throw
// outside the tracked bounds increments desyncs and widens the interval.
// ---------------------------------------------------------------------------
struct EnergyBounds {
    double min_e = 0.0;
    double max_e = 0.0;
    double point_e = 0.0;
    int desyncs = 0;
    bool widened = false;

    void reset() noexcept {
        min_e = 0.0;
        max_e = 0.0;
        point_e = 0.0;
        desyncs = 0;
        widened = false;
    }

    void set_point(double energy) noexcept {
        const double e = energy > 0.0 ? energy : 0.0;
        min_e = e;
        max_e = e;
        point_e = e;
    }

    void add_fast_gain(double gain, double uncertainty = 0.0) noexcept {
        if (!(gain > 0.0)) return;
        const double extra = uncertainty > 0.0 ? uncertainty : 0.0;
        min_e += gain;
        point_e += gain;
        max_e += gain + extra;
        if (point_e > max_e) point_e = max_e;
        if (point_e < min_e) point_e = min_e;
    }

    void add_fast_ticks(int ticks, double gain, double uncertainty = 0.0) noexcept {
        if (ticks <= 0 || !(gain > 0.0)) return;
        for (int i = 0; i < ticks; ++i) add_fast_gain(gain, uncertainty);
    }

    void widen(double extra) noexcept {
        if (extra > 0.0) max_e += extra;
        if (point_e > max_e) point_e = max_e;
        widened = true;
    }

    void observe_throw(double cost) noexcept {
        if (!(cost > 0.0)) return;
        constexpr double eps = 1e-6;
        if (cost > max_e + eps) {
            ++desyncs;
            widened = true;
            const double slack = cost * 0.5 > 10.0 ? cost * 0.5 : 10.0;
            max_e = cost + slack;
            if (point_e < min_e) point_e = min_e;
            if (point_e > max_e) point_e = max_e;
        } else if (cost < min_e - eps) {
            ++desyncs;
            widened = true;
            // Lower bound was too high: relax it to the observed throw cost so the
            // post-throw minimum becomes zero instead of negative.
            min_e = cost;
            if (point_e < min_e) point_e = min_e;
        }
        min_e = min_e > cost ? min_e - cost : 0.0;
        max_e = max_e > cost ? max_e - cost : 0.0;
        point_e = point_e > cost ? point_e - cost : 0.0;
        if (min_e < 0.0) min_e = 0.0;
        if (max_e < min_e) max_e = min_e;
        if (point_e < min_e) point_e = min_e;
        if (point_e > max_e) point_e = max_e;
    }
};

// Per-match/species bait-vs-nuke ratio. Bait = low-cost/low-power charged move.
constexpr int kFoeMemoryMax = 8;

struct BaitTracker {
    struct Entry {
        int dex = 0;
        int bait = 0;
        int nuke = 0;
        uint8_t used = 0;
    };
    Entry entries[kFoeMemoryMax]{};

    void reset() noexcept {
        for (int i = 0; i < kFoeMemoryMax; ++i) entries[i] = Entry{};
    }

    static bool is_bait(int power, int energy) noexcept {
        if (energy > 0 && energy <= 40) return true;
        if (power > 0 && power < 75) return true;
        return false;
    }

    Entry *find(int dex, bool create) noexcept {
        Entry *free_entry = nullptr;
        for (int i = 0; i < kFoeMemoryMax; ++i) {
            Entry &e = entries[i];
            if (e.used && e.dex == dex) return &e;
            if (!e.used && !free_entry) free_entry = &e;
        }
        if (!create || !free_entry) return nullptr;
        *free_entry = Entry{};
        free_entry->used = 1;
        free_entry->dex = dex;
        return free_entry;
    }

    const Entry *find(int dex) const noexcept {
        for (int i = 0; i < kFoeMemoryMax; ++i)
            if (entries[i].used && entries[i].dex == dex) return &entries[i];
        return nullptr;
    }

    bool observe(int dex, int power, int energy) noexcept {
        Entry *e = find(dex, true);
        const bool bait = is_bait(power, energy);
        if (e) {
            if (bait) ++e->bait;
            else ++e->nuke;
        }
        return bait;
    }

    // bait / nuke ratio; default 1.0 (neutral) when no observation exists.
    double ratio(int dex) const noexcept {
        const Entry *e = find(dex);
        if (!e) return 1.0;
        if (e->nuke > 0) return double(e->bait) / double(e->nuke);
        if (e->bait > 0) return double(e->bait);
        return 1.0;
    }

    int total(int dex) const noexcept {
        const Entry *e = find(dex);
        return e ? e->bait + e->nuke : 0;
    }

    // Bait fraction is bounded to [0.15, 0.85] and shrunk toward the neutral 0.5
    // prior until at least 2 throws have been observed, so one match cannot lock in
    // an extreme bias. Returned as a bait/nuke ratio (neutral = 1.0).
    static constexpr double kBaitFractionFloor = 0.15;
    static constexpr double kBaitFractionCeiling = 0.85;
    double shrunk_ratio(int dex) const noexcept {
        const Entry *e = find(dex);
        if (!e) return 1.0;
        const int observed = e->bait + e->nuke;
        if (observed <= 0) return 1.0;
        double fraction = 0.5;
        if (observed < 2) {
            const double prior_weight = 2.0;
            fraction = (double(e->bait) + 0.5 * prior_weight) /
                       (double(observed) + prior_weight);
        } else {
            fraction = double(e->bait) / double(observed);
        }
        if (fraction < kBaitFractionFloor) fraction = kBaitFractionFloor;
        if (fraction > kBaitFractionCeiling) fraction = kBaitFractionCeiling;
        return fraction / (1.0 - fraction);
    }
};

// Local EWMA species prior. Values start at 0.5 and are updated per match/species.
struct SpeciesEwma {
    struct Entry {
        int dex = 0;
        int samples = 0;
        double value = 0.5;
        uint8_t used = 0;
    };
    Entry entries[kFoeMemoryMax]{};

    void reset() noexcept {
        for (int i = 0; i < kFoeMemoryMax; ++i) entries[i] = Entry{};
    }

    Entry *find(int dex, bool create) noexcept {
        Entry *free_entry = nullptr;
        for (int i = 0; i < kFoeMemoryMax; ++i) {
            Entry &e = entries[i];
            if (e.used && e.dex == dex) return &e;
            if (!e.used && !free_entry) free_entry = &e;
        }
        if (!create || !free_entry) return nullptr;
        *free_entry = Entry{};
        free_entry->used = 1;
        free_entry->dex = dex;
        free_entry->value = 0.5;
        return free_entry;
    }

    double prior(int dex) const noexcept {
        for (int i = 0; i < kFoeMemoryMax; ++i) {
            const Entry &e = entries[i];
            if (e.used && e.dex == dex) return e.value;
        }
        return 0.5;
    }

    double update(int dex, double outcome, double alpha = 0.25) noexcept {
        if (dex <= 0) return 0.5;
        if (!(alpha > 0.0)) return prior(dex);
        if (alpha > 1.0) alpha = 1.0;
        const double sample = outcome < 0.0 ? 0.0 : (outcome > 1.0 ? 1.0 : outcome);
        Entry *e = find(dex, true);
        if (!e) return 0.5;
        e->value = (1.0 - alpha) * e->value + alpha * sample;
        if (e->value < 0.0) e->value = 0.0;
        if (e->value > 1.0) e->value = 1.0;
        ++e->samples;
        return e->value;
    }
};

// ---------------------------------------------------------------------------
// Shield-EV vs tanking. STAB and type effectiveness are applied to the
// incoming hit; bait/nuke ratio lowers EV for suspected baits; the shield
// horizon values 0-shield endgame higher and early pivots lower.
// ---------------------------------------------------------------------------
struct ShieldEvInput {
    int incoming_type = 0;
    int incoming_power = 0;
    int incoming_energy = 0;
    int attacker_types[2] = {0, 0};
    int defender_types[2] = {0, 0};
    double attack = 170.0;   // attacker attack
    double defense = 170.0;  // defender defense
    double hp = 100.0;
    double max_hp = 100.0;
    int shields = 1;         // our remaining shields
    int foe_shields = 1;     // foe remaining shields
    bool early_pivot = false;
    bool tanking = false;
    bool bait_move = false;
    bool foe_move_prior = false; // incoming move is unobserved PRIOR, not OBSERVED
    double bait_ratio = 1.0; // per-match/species bait / nuke ratio
    // AttackBoostsToBroadcast (+0x50) / AttackBoostBroadcastSerialWatermark (+0x64):
    // a pending boost broadcast raises the incoming damage estimate before spending a shield.
    bool boost_pending = false;
};

struct ShieldEvResult {
    double use_ev = 0.0;
    double keep_ev = 0.0;
    double net_ev = 0.0;
    double damage = 0.0;
    double damage_fraction = 0.0;
    double hp_ratio = 0.0;
    double ko_penalty = 0.0;
    double ko_prob = 0.0;
    double bait_factor = 1.0;
    double horizon_weight = 1.0;
    double symmetry_penalty = 0.0;
    int shield_delta = 0;
    bool lethal = false;
    bool endgame = false;
    bool use = false;
    bool tank = false;
};

inline ShieldEvResult shield_ev(const ShieldEvInput &in) noexcept {
    ShieldEvResult out;
    const double max_hp = in.max_hp > 0.0 ? in.max_hp : 100.0;
    const double hp = in.hp > 0.0 ? in.hp : 0.0;
    out.hp_ratio = hp / max_hp;
    if (out.hp_ratio < 0.0) out.hp_ratio = 0.0;
    if (out.hp_ratio > 1.0) out.hp_ratio = 1.0;
    out.damage = damage_estimate(double(in.incoming_power), in.attack, in.defense,
                                 in.incoming_type, in.attacker_types, in.defender_types);
    if (in.boost_pending) out.damage *= 1.25;
    out.lethal = hp > 0.0 && out.damage >= hp;
    out.damage_fraction = hp > 0.0 ? out.damage / hp : (out.damage > 0.0 ? 2.0 : 0.0);
    if (out.damage_fraction < 0.0) out.damage_fraction = 0.0;
    if (out.damage_fraction > 2.0) out.damage_fraction = 2.0;
    out.ko_penalty = out.lethal ? 1.0 : (out.damage_fraction > 1.0 ? 1.0 : out.damage_fraction);
    out.ko_prob = out.ko_penalty;

    const bool bait = in.bait_move ||
        (in.incoming_energy > 0 && in.incoming_energy <= 40) ||
        (in.incoming_power > 0 && in.incoming_power < 70);
    const double ratio = in.bait_ratio > 0.0 ? in.bait_ratio : 0.0;
    out.bait_factor = bait ? 1.0 / (1.0 + ratio * 2.0) : 1.0 / (1.0 + ratio * 0.25);

    const int foe_shields = in.foe_shields >= 0 ? in.foe_shields : 1;
    out.endgame = foe_shields <= 0;
    if (out.endgame) out.horizon_weight = 1.25;
    else if (in.early_pivot || (in.shields >= 2 && foe_shields >= 2))
        out.horizon_weight = 0.85;
    else
        out.horizon_weight = 1.0;

    if (in.shields > 0 && !in.tanking) {
        const double endgame_bonus = out.endgame ? 0.15 : 0.0;
        out.use_ev = (out.damage_fraction * 0.8 + out.ko_penalty * 0.9 + endgame_bonus) *
                     out.bait_factor * out.horizon_weight;
    }
    const double shield_resource = 0.22 + 0.10 * double(in.shields < 0 ? 0 : (in.shields > 3 ? 3 : in.shields));
    if (in.shields <= 0) {
        out.keep_ev = 0.0;
    } else {
        out.keep_ev = shield_resource + (out.endgame ? 0.05 : 0.25) +
                      ((in.early_pivot && !out.endgame) ? 0.15 : 0.0);
    }
    // Shield-count symmetry: our_shields - foe_shields. Being down shields raises the
    // threshold for shielding an unobserved PRIOR move; a shield surplus makes shielding
    // a confirmed OBSERVED threat cheaper.
    out.shield_delta = in.shields - foe_shields;
    if (out.shield_delta < 0) {
        const int deficit = -out.shield_delta > 2 ? 2 : -out.shield_delta;
        out.symmetry_penalty = (in.foe_move_prior ? 0.18 : 0.06) * double(deficit);
    } else if (out.shield_delta > 0 && !in.foe_move_prior) {
        const int surplus = out.shield_delta > 2 ? 2 : out.shield_delta;
        out.symmetry_penalty = -0.04 * double(surplus);
    }
    if (in.shields > 0) out.keep_ev += out.symmetry_penalty;
    if (out.keep_ev < 0.0) out.keep_ev = 0.0;
    out.net_ev = out.use_ev - out.keep_ev;
    out.use = in.shields > 0 && !in.tanking && out.use_ev > out.keep_ev;
    out.tank = in.tanking || !out.use;
    return out;
}

// Live shield decision hook: hard overrides (tanking / no shields) always return false.
inline bool should_shield_ev(const ShieldEvInput &in) noexcept {
    if (in.tanking || in.shields <= 0) return false;
    return shield_ev(in).use;
}

// ---------------------------------------------------------------------------
// Fast-move phase / 0-turn post-charge awareness.
// ---------------------------------------------------------------------------
struct PhaseInfo {
    double since_charge_ms = 0.0;
    double fast_phase_fraction = 0.0;
    bool fast_move_phase = false;
    bool post_charge_zero_turn = false;
};

inline PhaseInfo fast_move_phase(uint64_t now_ms, uint64_t last_charge_ms, int active_fast_ms) noexcept {
    PhaseInfo out;
    if (!last_charge_ms || !now_ms || now_ms < last_charge_ms) return out;
    out.since_charge_ms = double(now_ms - last_charge_ms);
    const double duration = active_fast_ms > 0 ? double(active_fast_ms) : 1000.0;
    out.post_charge_zero_turn = out.since_charge_ms <= duration + 1e-6;
    out.fast_phase_fraction = out.since_charge_ms < duration
        ? out.since_charge_ms / duration : 1.0;
    out.fast_move_phase = out.post_charge_zero_turn;
    return out;
}

// 0-turn post-charge swap window: after the charge animation lock expires but before
// the active fast move lands, a banked swap may be taken immediately.
inline bool post_charge_swap_window(uint64_t now_ms, uint64_t last_charge_ms,
                                    uint64_t charge_lock_ms, int active_fast_ms) noexcept {
    if (!last_charge_ms || !now_ms || now_ms < last_charge_ms) return false;
    const uint64_t since = now_ms - last_charge_ms;
    const uint64_t duration = active_fast_ms > 0 ? uint64_t(active_fast_ms) : 1000;
    return since >= charge_lock_ms && since <= charge_lock_ms + duration;
}

// Monotonic deadline for the 0-turn post-charge swap window. Store this once instead
// of recomputing a single-tick boolean so a slipped frame cannot miss the window.
inline uint64_t post_charge_window_until(uint64_t last_charge_ms, uint64_t charge_lock_ms,
                                         int active_fast_ms) noexcept {
    if (!last_charge_ms) return 0;
    const uint64_t duration = active_fast_ms > 0 ? uint64_t(active_fast_ms) : 1000;
    return last_charge_ms + charge_lock_ms + duration;
}

inline bool post_charge_window_active(uint64_t now_ms, uint64_t window_until_ms) noexcept {
    return now_ms && window_until_ms && now_ms < window_until_ms;
}

// ---------------------------------------------------------------------------
// Net matchup delta swap evaluation.
// ---------------------------------------------------------------------------
struct MatchupInput {
    int self_type[2] = {0, 0};
    int foe_type[2] = {0, 0};
    double self_attack = 170.0;
    double self_defense = 170.0;
    double self_hp = 100.0;
    double self_max_hp = 100.0;
    double foe_attack = 170.0;
    double foe_defense = 170.0;
    double foe_hp = 100.0;
    double foe_max_hp = 100.0;
    int fast_type = 0;
    int fast_power = 0;
    int fast_energy = 0;
    int fast_ms = 0;
    int self_energy = 0;
    int charge_type[2] = {0, 0};
    int charge_power[2] = {0, 0};
    int charge_energy[2] = {0, 0};
    int charge_ms[2] = {0, 0};
    double foe_energy = 0.0;
    double foe_fast_energy = 0.0;
    bool post_charge_zero_turn = false;
    bool banked_switch = false;
    bool force_swap = false;
    double species_prior = 0.5;
    double bait_ratio = 1.0;
};

struct MatchupDelta {
    double active_score = 0.0;
    double bench_score = 0.0;
    double delta = 0.0;
    double nuke_threat = 0.0;
    double species_prior_bonus = 0.0;
    double hp_ratio = 1.0;
    double charged_ready_bonus = 0.0;
    bool post_charge_window = false;
    bool banked_switch = false;
    bool force_swap = false;
};

inline bool hard_charge_blocked(int move_type, const int defender[2]) noexcept {
    return move_type >= 1 && move_type <= kTypeCount && effectiveness(move_type, defender) <= 0.40;
}

inline double side_net_score(const MatchupInput &in) noexcept {
    if (in.self_hp <= 0.0) return 0.0;
    const bool has_types = in.self_type[0] != 0 || in.self_type[1] != 0;
    const bool has_moves = in.fast_type != 0 || in.charge_type[0] != 0 || in.charge_type[1] != 0;
    if (!has_types && !has_moves) return 0.0;

    const double attack = in.self_attack > 0.0 ? in.self_attack : 170.0;
    const double defense = in.self_defense > 0.0 ? in.self_defense : 170.0;
    const double foe_defense = in.foe_defense > 0.0 ? in.foe_defense : 170.0;
    const double fast_sec = in.fast_ms > 0 ? double(in.fast_ms) / 1000.0 : 1.0;
    const double fast_gain = in.fast_energy > 0 ? double(in.fast_energy) : 8.0;

    double best_dps = 0.0;
    if (in.fast_type > 0) {
        const double power = in.fast_power > 0 ? double(in.fast_power) : 10.0;
        const double dmg = damage_estimate(power, attack, foe_defense, in.fast_type,
                                           in.self_type, in.foe_type);
        if (fast_sec > 0.05) best_dps = std::max(best_dps, dmg / fast_sec);
    }
    for (int i = 0; i < 2; ++i) {
        if (in.charge_type[i] <= 0) continue;
        const double power = in.charge_power[i] > 0 ? double(in.charge_power[i]) : 80.0;
        const double cost = in.charge_energy[i] > 0 ? double(in.charge_energy[i]) : 50.0;
        const double charge_sec = in.charge_ms[i] > 0 ? double(in.charge_ms[i]) / 1000.0 : 2.2;
        const double fasts = std::ceil(cost / fast_gain);
        const double total = charge_sec + fasts * fast_sec;
        const double dmg = damage_estimate(power, attack, foe_defense, in.charge_type[i],
                                           in.self_type, in.foe_type);
        if (total > 0.05) best_dps = std::max(best_dps, dmg / total);
    }
    if (best_dps <= 0.0) {
        const int stab_type = in.self_type[0] ? in.self_type[0] : in.self_type[1];
        const double mult = stab_type ? effectiveness(stab_type, in.foe_type) : 1.0;
        const double user_stab = stab_type ? 1.2 : 1.0;
        best_dps = attack * 0.05 * user_stab * mult;
    }
    const double offense = best_dps / 25.0;

    double threat = 0.0;
    const bool foe_types_known = in.foe_type[0] != 0 || in.foe_type[1] != 0;
    if (foe_types_known) {
        for (int i = 0; i < 2; ++i) {
            const int t = in.foe_type[i];
            if (t <= 0) continue;
            const double mult = effectiveness(t, in.self_type);
            threat = std::max(threat, 12.0 * 1.2 * mult);
        }
    } else {
        threat = 12.0 * 1.2;
    }
    const double bait_scale = 2.0 / (1.0 + (in.bait_ratio > 0.0 ? in.bait_ratio : 0.0));
    if (bait_scale > 0.0 && bait_scale < 2.0) threat *= bait_scale;
    if (threat <= 0.0) threat = 12.0;
    const double hp = in.self_hp > 0.0 ? in.self_hp : (in.self_max_hp > 0.0 ? in.self_max_hp : 1.0);
    double hp_ratio = in.self_max_hp > 0.0 ? hp / in.self_max_hp : 1.0;
    if (hp_ratio < 0.0) hp_ratio = 0.0;
    if (hp_ratio > 1.0) hp_ratio = 1.0;
    const double bulk = (hp * std::max(1.0, defense)) / 1000.0 * (0.7 + 0.3 * hp_ratio);
    const double defense_score = bulk / threat * 20.0;
    const double prior = in.species_prior < 0.0 ? 0.0 : (in.species_prior > 1.0 ? 1.0 : in.species_prior);
    const double prior_bonus = (prior - 0.5) * 0.20;
    // A charged move already paid for (energy >= cost) is banked damage.
    double charged_ready_bonus = 0.0;
    for (int i = 0; i < 2; ++i) {
        if (in.charge_type[i] > 0 && in.charge_energy[i] > 0 &&
            in.self_energy >= in.charge_energy[i] && !hard_charge_blocked(in.charge_type[i], in.foe_type)) {
            charged_ready_bonus = 0.12;
            break;
        }
    }
    return 0.55 * offense + 0.45 * defense_score + prior_bonus + charged_ready_bonus;
}

inline MatchupDelta net_matchup_delta(const MatchupInput &active, const MatchupInput &bench) noexcept {
    MatchupDelta out;
    out.active_score = side_net_score(active);
    out.bench_score = side_net_score(bench);
    out.delta = out.bench_score - out.active_score;
    out.species_prior_bonus = (bench.species_prior - 0.5) * 0.20;
    const double hp_ratio = active.self_max_hp > 0.0 ? active.self_hp / active.self_max_hp : 1.0;
    out.hp_ratio = hp_ratio < 0.0 ? 0.0 : (hp_ratio > 1.0 ? 1.0 : hp_ratio);
    const int charge_type = active.charge_type[0] > 0 ? active.charge_type[0] : active.charge_type[1];
    const int charge_cost = active.charge_type[0] > 0 ? active.charge_energy[0] : active.charge_energy[1];
    out.charged_ready_bonus = charge_type > 0 && charge_cost > 0 && active.self_energy >= charge_cost &&
                              !hard_charge_blocked(charge_type, active.foe_type) ? 0.12 : 0.0;
    out.post_charge_window = active.post_charge_zero_turn;
    out.banked_switch = active.banked_switch;
    out.force_swap = active.force_swap;
    const double e = active.foe_energy > 0.0 ? active.foe_energy : 0.0;
    out.nuke_threat = e >= 45.0 ? 1.0 : (e / 45.0);
    if (out.post_charge_window) out.delta += 0.05;
    return out;
}

// ---------------------------------------------------------------------------
// Match predictor: fixed-size observed-move, energy, bait and EWMA state.
// ---------------------------------------------------------------------------
struct MatchPredictor {
    MovePool foe_fast_pool;
    MovePool foe_charged_pool;
    EnergyBounds foe_energy_bounds;
    BaitTracker bait;
    SpeciesEwma ewma;
    PriorLookup priors;
    int last_dex = 0;
    int last_energy = -1;
    int observed_fast_type = 0;
    int observed_charge_type[2] = {0, 0};
    ShieldEvResult last_shield_ev{};
    bool initialized = false;

    MatchPredictor() noexcept { reset(); }

    void reset() noexcept {
        foe_fast_pool.reset(false, 1);
        foe_charged_pool.reset(true, 2);
        foe_energy_bounds.reset();
        bait.reset();
        ewma.reset();
        priors.reset();
        last_dex = 0;
        last_energy = -1;
        observed_fast_type = 0;
        observed_charge_type[0] = 0;
        observed_charge_type[1] = 0;
        last_shield_ev = ShieldEvResult{};
        initialized = false;
    }

    void observe_foe(int foe_dex, int foe_energy, int foe_fast_type, int foe_fast_power,
                     int foe_fast_energy, const int charge_type[2], const int charge_power[2],
                     const int charge_energy[2], bool valid, int foe_type1 = 0,
                     int foe_type2 = 0) noexcept {
        if (!valid) return;
        if (foe_type1 > 0 || foe_type2 > 0) priors.note_typing(foe_type1, foe_type2);
        if (!initialized || foe_dex != last_dex) {
            foe_energy_bounds.reset();
            foe_fast_pool.reset(false, 1);
            foe_charged_pool.reset(true, 2);
            observed_fast_type = 0;
            observed_charge_type[0] = 0;
            observed_charge_type[1] = 0;
            last_energy = -1;
            last_dex = foe_dex;
            initialized = true;
        }
        const double pre_max = foe_energy_bounds.max_e;
        if (foe_energy >= 0) {
            if (last_energy < 0) {
                foe_energy_bounds.set_point(double(foe_energy));
            } else {
                const int delta = foe_energy - last_energy;
                if (delta > 0) {
                    if (foe_fast_energy > 0) {
                        int ticks = (delta + foe_fast_energy / 2) / foe_fast_energy;
                        if (ticks < 1) ticks = 1;
                        if (ticks > 16) ticks = 16;
                        foe_energy_bounds.add_fast_ticks(ticks, double(foe_fast_energy));
                    } else {
                        foe_energy_bounds.add_fast_gain(double(delta));
                    }
                } else if (delta < 0) {
                    const double cost = double(-delta);
                    foe_energy_bounds.observe_throw(cost);
                }
            }
            last_energy = foe_energy;
        }
        if (foe_fast_type >= 1 && foe_fast_type <= kTypeCount) {
            if (observed_fast_type != foe_fast_type) {
                observed_fast_type = foe_fast_type;
                foe_fast_pool.observe_fast(foe_fast_type, foe_fast_power);
            }
        }
        if (charge_type && charge_power && charge_energy) {
            for (int i = 0; i < 2; ++i) {
                const int type = charge_type[i];
                if (type < 1 || type > kTypeCount) continue;
                bool known = observed_charge_type[0] == type || observed_charge_type[1] == type;
                if (!known) {
                    if (observed_charge_type[0] == 0) observed_charge_type[0] = type;
                    else if (observed_charge_type[1] == 0) observed_charge_type[1] = type;
                    const double max_bound = pre_max > 0.0 ? pre_max : foe_energy_bounds.max_e;
                    foe_charged_pool.observe_throw(type, charge_power[i], charge_energy[i], max_bound);
                    bait.observe(last_dex, charge_power[i], charge_energy[i]);
                }
            }
        }
    }

    void note_result(int foe_dex, double outcome) noexcept {
        ewma.update(foe_dex, outcome);
    }

    double bait_ratio(int foe_dex) const noexcept { return bait.shrunk_ratio(foe_dex); }
    double species_prior(int foe_dex) const noexcept { return ewma.prior(foe_dex); }
    void note_foe_types(int foe_type1, int foe_type2) noexcept { priors.note_typing(foe_type1, foe_type2); }
    const char *prior_key(int foe_dex, int foe_type1 = 0, int foe_type2 = 0) const noexcept {
        return priors.resolve_key(foe_dex, foe_type1, foe_type2);
    }
    double move_prior(int foe_dex, const char *move, int foe_type1 = 0, int foe_type2 = 0) const noexcept {
        return priors.probability(foe_dex, foe_type1, foe_type2, move);
    }
    int move_prior_count(int foe_dex, int foe_type1 = 0, int foe_type2 = 0) const noexcept {
        return priors.pool_size(foe_dex, foe_type1, foe_type2);
    }
    PhaseInfo phase(uint64_t now_ms, uint64_t last_charge_ms, int active_fast_ms) const noexcept {
        return fast_move_phase(now_ms, last_charge_ms, active_fast_ms);
    }
};

}  // namespace pgr_gbl_predict
