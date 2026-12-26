#pragma once
// Standalone cold-path freshness guard for GBL Auto-Pick candidate sync.
//
// Header-only, allocation-free, constexpr/noexcept and arm64-v8a ABI-safe. Never
// include this from the Dobby hooks or from the CombatSnapshot seqlock publish path;
// callers run it on the cold owner thread after try_read_snapshot().
#include <cstdint>
#include <type_traits>

namespace pgr_sbg {

enum class CandidateFreshness : uint8_t {
    Fresh = 0,
    StaleFallback = 1,
    DeferredRefresh = 2,
};

struct CandidateSyncMeta {
    uint64_t roster_generation = 0;
    uint32_t moves_hash = 0;
    uint64_t snapshot_epoch_ms = 0;
    int32_t cp = 0;
};

static_assert(std::is_trivially_copyable_v<CandidateSyncMeta>,
              "CandidateSyncMeta must stay a POD for cold-path snapshot copies");
static_assert(std::is_standard_layout_v<CandidateSyncMeta>,
              "CandidateSyncMeta must stay standard layout on arm64-v8a");
static_assert(sizeof(CandidateFreshness) == 1, "CandidateFreshness must stay uint8_t sized");

// 32-bit FNV-1a over the little-endian bytes of:
//   fast_move_id, charged_move_1_id, second move id (0 when locked), unlock flag.
// Locking a second move zeroes both its id and its flag, so a later unlock or a TM
// always changes the hash deterministically on every ABI.
constexpr uint32_t compute_moves_hash_fnv1a(int32_t fast_move_id, int32_t charged_move_1_id,
                                            int32_t charged_move_2_id,
                                            bool second_move_unlocked) noexcept {
    const uint32_t fields[4] = {
        static_cast<uint32_t>(fast_move_id),
        static_cast<uint32_t>(charged_move_1_id),
        static_cast<uint32_t>(second_move_unlocked ? charged_move_2_id : 0),
        second_move_unlocked ? 1u : 0u,
    };
    uint32_t hash = 2166136261u;  // FNV offset basis
    for (uint32_t field : fields) {
        for (int shift = 0; shift < 32; shift += 8) {
            hash ^= (field >> shift) & 0xFFu;
            hash *= 16777619u;  // FNV prime
        }
    }
    return hash;
}

// Fresh only when generation, moves hash and CP equal the latest candidate sync AND
// the entry timestamp is neither in the future (clock skew) nor older than max_age_ms.
// Any mismatch or stale timestamp falls back or defers according to the policy flag.
constexpr CandidateFreshness evaluate_candidate_freshness(
    const CandidateSyncMeta &entry, const CandidateSyncMeta &latest, uint64_t now_ms,
    uint64_t max_age_ms, bool allow_stale_fallback) noexcept {
    const bool identity_matches = entry.roster_generation == latest.roster_generation &&
                                  entry.moves_hash == latest.moves_hash &&
                                  entry.cp == latest.cp;
    const bool clock_ok = now_ms >= entry.snapshot_epoch_ms;
    const bool age_ok = clock_ok && (now_ms - entry.snapshot_epoch_ms) <= max_age_ms;
    if (identity_matches && clock_ok && age_ok) return CandidateFreshness::Fresh;
    return allow_stale_fallback ? CandidateFreshness::StaleFallback
                                : CandidateFreshness::DeferredRefresh;
}

struct CandidatePickerPolicy {
    uint64_t max_age_ms = 1200000ULL;  // 20 minutes
    bool allow_stale_fallback = true;
    bool ignore_second_move_lock_on_stale = true;
};

// Strict second-move unlock enforcement is kept for Fresh and DeferredRefresh entries.
// A stale fallback may relax it when the policy allows that, so Auto-Pick can still
// evaluate a stale candidate instead of blocking forever on an unverified unlock.
constexpr bool should_enforce_second_move_unlock(CandidateFreshness freshness,
                                                bool require_second_move,
                                                const CandidatePickerPolicy &policy) noexcept {
    if (!require_second_move) return false;
    if (freshness == CandidateFreshness::StaleFallback &&
        policy.ignore_second_move_lock_on_stale) {
        return false;
    }
    return true;
}

}  // namespace pgr_sbg
