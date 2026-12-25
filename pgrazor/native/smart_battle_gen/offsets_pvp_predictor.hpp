#pragma once
// Verified IL2CPP RVAs and struct offsets for the Smart Battle Gen PvP predictor,
// synced against dump.cs for Pokemon GO 0.441.2 (active profile version code 2026121002;
// minimum compatible build 2026120902). Every function RVA is relative to the
// libil2cpp.so mapping resolved at runtime from /proc/self/maps. No absolute VA is
// hardcoded anywhere in this module.
//
// Scope lock: ChallengeMilestoneGuiController.IsLocalPlayer (+0x28, RVA 0xA4D1FC8) is a
// private UI/milestone class and is explicitly excluded from GBL actor-side detection.
// The ccb entries below stay zero by contract; never use them for side tagging.
#include <cstddef>
#include <cstdint>

namespace pgr_sbg {

// Active game profile. 0.441.2 (2026121002) is the current profile; 2026120902 is the
// minimum build this offset table was verified against.
constexpr uint32_t kMinCompatibleVersionCode = 2026120902u;
constexpr uint32_t kTargetVersionCode = 2026121002u;

// Minimum code bytes that must remain after a function RVA inside libil2cpp.so before a
// hook is allowed to touch the prologue.
constexpr uint64_t kMinHookCodeBytes = 16;

// ---------------------------------------------------------------------------
// Function RVAs (relative to the dynamic libil2cpp.so base).
// ---------------------------------------------------------------------------
namespace rva {

namespace BattleActorState {
constexpr uint64_t kGetActorId = 0x964EEB8ULL;
constexpr uint64_t kGetRemainingCombatShields = 0x964F350ULL;
constexpr uint64_t kGetMaxNumShields = 0x964F508ULL;
}  // namespace BattleActorState

namespace BattleTurnAction {
constexpr uint64_t kSetAttack = 0x965470CULL;
constexpr uint64_t kSetShield = 0x96548F8ULL;
}  // namespace BattleTurnAction

namespace CombatVNext {
constexpr uint64_t kStart = 0x96EA074ULL;
constexpr uint64_t kSync = 0x96EB038ULL;
constexpr uint64_t kEnd = 0x96EB83CULL;
constexpr uint64_t kVNextSync = 0x96EB8E0ULL;
constexpr uint64_t kExit = 0x96EBB60ULL;
}  // namespace CombatVNext

namespace Visuals {
constexpr uint64_t kUpdateRemainingActorResourceVisuals = 0x96F075CULL;
constexpr uint64_t kSetEnemyNameplate = 0x9815CDCULL;
constexpr uint64_t kShowButtons = 0x9815F10ULL;
constexpr uint64_t kEnergyMaybeChanged = 0x981636CULL;
}  // namespace Visuals

namespace ShieldModal {
// Function range that makes up the shield modal; Open and Dismiss are its entry points.
constexpr uint64_t kRangeStart = 0xABC5784ULL;
constexpr uint64_t kRangeEnd = 0xABC67DCULL;
constexpr uint64_t kOpen = 0xABC70F4ULL;
constexpr uint64_t kDismiss = 0xABC72ACULL;
}  // namespace ShieldModal

}  // namespace rva

// Flat aliases for callers that prefer a single prefix.
constexpr uint64_t kBattleActorGetActorIdRva = rva::BattleActorState::kGetActorId;
constexpr uint64_t kBattleActorGetRemainingCombatShieldsRva = rva::BattleActorState::kGetRemainingCombatShields;
constexpr uint64_t kBattleActorGetMaxNumShieldsRva = rva::BattleActorState::kGetMaxNumShields;
constexpr uint64_t kBattleTurnActionSetAttackRva = rva::BattleTurnAction::kSetAttack;
constexpr uint64_t kBattleTurnActionSetShieldRva = rva::BattleTurnAction::kSetShield;
constexpr uint64_t kCombatVNextStartRva = rva::CombatVNext::kStart;
constexpr uint64_t kCombatVNextSyncRva = rva::CombatVNext::kSync;
constexpr uint64_t kCombatVNextEndRva = rva::CombatVNext::kEnd;
constexpr uint64_t kCombatVNextVNextSyncRva = rva::CombatVNext::kVNextSync;
constexpr uint64_t kCombatVNextExitRva = rva::CombatVNext::kExit;
constexpr uint64_t kUpdateRemainingActorResourceVisualsRva = rva::Visuals::kUpdateRemainingActorResourceVisuals;
constexpr uint64_t kSetEnemyNameplateRva = rva::Visuals::kSetEnemyNameplate;
constexpr uint64_t kShowButtonsRva = rva::Visuals::kShowButtons;
constexpr uint64_t kEnergyMaybeChangedRva = rva::Visuals::kEnergyMaybeChanged;
constexpr uint64_t kShieldModalRangeStartRva = rva::ShieldModal::kRangeStart;
constexpr uint64_t kShieldModalRangeEndRva = rva::ShieldModal::kRangeEnd;
constexpr uint64_t kShieldModalOpenRva = rva::ShieldModal::kOpen;
constexpr uint64_t kShieldModalDismissRva = rva::ShieldModal::kDismiss;

// ---------------------------------------------------------------------------
// Struct field offsets.
// ---------------------------------------------------------------------------
namespace off {

namespace BattleActorState {
constexpr size_t kAttackBoostsToBroadcast = 0x50;
constexpr size_t kRoster = 0x58;
constexpr size_t kAttackBoostBroadcastSerialWatermark = 0x64;
constexpr size_t kCountdowns = 0x68;
constexpr size_t kSwapAvailableTurn = 0x78;  // verified line 2386640; separate from proto +0x38
constexpr size_t kPredictedActivePokemonId = 0x88;
constexpr size_t kActorProto = 0x98;
}  // namespace BattleActorState

namespace BattlePokemonState {
constexpr size_t kAreUpdatesPaused = 0x58;
constexpr size_t kCurrentBreadGuard = 0x5C;
constexpr size_t kCurrentEnergy = 0x60;
constexpr size_t kCurrentHealth = 0x64;
constexpr size_t kCurrentMegaShields = 0x68;
constexpr size_t kCurrentShields = 0x6C;
constexpr size_t kLastHealthBeforeSwap = 0x70;
constexpr size_t kMaxBreadGuard = 0x74;
constexpr size_t kMaxEnergy = 0x78;
constexpr size_t kMaxHealth = 0x7C;
constexpr size_t kMaxMegaShields = 0x80;
constexpr size_t kMaxShields = 0x84;
constexpr size_t kProjectedHealth = 0x88;
constexpr size_t kQueuedActions = 0x90;
constexpr size_t kQueuedActionsWatermark = 0x98;
constexpr size_t kSuppressFastMovePredIds = 0xA0;
constexpr size_t kUseProjectedHealth = 0xA8;
constexpr size_t kProto = 0xB0;
constexpr size_t kLastReceivedHealTurn = 0xC8;
constexpr size_t kFaintedTurn = 0xD0;
}  // namespace BattlePokemonState

namespace BattlePokemonVNext {
// +0x50 is defenseDecreaseBuffSfx, NOT BattleActorState. Do not read it as an actor.
constexpr size_t kDefenseDecreaseBuffSfx = 0x50;
constexpr size_t kOnStartPokemonChange = 0xD8;
constexpr size_t kOnPokemonChange = 0xE0;
constexpr size_t kOnPokemonTransform = 0xE8;
constexpr size_t kOnHealthChange = 0xF0;
constexpr size_t kOnProjectedHealthChange = 0xF8;
constexpr size_t kOnEnergySet = 0x100;
constexpr size_t kOnDodge = 0x110;
}  // namespace BattlePokemonVNext

namespace BattleTurnAction {
constexpr size_t kAttackMove = 0x1C;
constexpr size_t kAttackType = 0x30;
constexpr size_t kAttackVariety = 0x34;
constexpr size_t kPending = 0x50;
constexpr size_t kSerial = 0x54;
constexpr size_t kStatChanges = 0x60;
constexpr size_t kTurn = 0x70;
constexpr size_t kType = 0x78;
}  // namespace BattleTurnAction

// ChallengeMilestoneGuiController (ccb) IsLocalPlayer is explicitly excluded.
namespace ccb {
constexpr size_t kIsLocalPlayerOffset = 0;
constexpr uint64_t kIsLocalPlayerRva = 0;
}  // namespace ccb

}  // namespace off

// ActorProto/BattleActorProto swap gate. This is distinct from
// off::BattleActorState::kSwapAvailableTurn (+0x78) and must never be mixed with it.
constexpr size_t kProtoSwapAvailableTurn = 0x38;

// CombatRematchProto / CombatRewardStatus layout.
constexpr size_t kRematchProtoRewardStatus = 0x14;
constexpr size_t kRematchProtoCombatRematch = 0x30;

// CombatRewardStatus enum values from the proto.
enum CombatRewardStatus : int32_t {
    kRewardUnset = 0,            // Unset
    kRewardsGranted = 1,         // RewardsGranted
    kMaxRewardsReceived = 2,     // MaxRewardsReceived
    kPlayerBagFull = 3,          // PlayerBagFull
    kNoRewards = 4,              // NoRewards
    kRewardsEligible = 5,        // RewardsEligible
};

// Explicit exclusion marker: the private ChallengeMilestoneGuiController
// IsLocalPlayer rva/offset is never used for actor side detection.
constexpr uint64_t kCcbIsLocalPlayerRva = off::ccb::kIsLocalPlayerRva;
constexpr size_t kCcbIsLocalPlayerOffset = off::ccb::kIsLocalPlayerOffset;

static_assert(kProtoSwapAvailableTurn == 0x38, "proto swap-available turn must stay +0x38");
static_assert(off::BattleActorState::kSwapAvailableTurn == 0x78, "actor swap-available turn must stay +0x78");
static_assert(kRematchProtoRewardStatus == 0x14, "CombatRematchProto.RewardStatus must stay +0x14");
static_assert(kRematchProtoCombatRematch == 0x30, "CombatRematchProto.CombatRematch must stay +0x30");
static_assert(kCcbIsLocalPlayerRva == 0 && kCcbIsLocalPlayerOffset == 0,
              "ccb.IsLocalPlayer is excluded from GBL actor side detection");

// True when base+rva..base+rva+min_bytes fits inside the mapped module range without
// overflow. Used for every hook registration before the prologue is touched.
constexpr bool rva_in_module(uint64_t rva, uintptr_t base, uint64_t module_size,
                             uint64_t min_bytes = kMinHookCodeBytes) noexcept {
    if (!base || !module_size || min_bytes == 0) return false;
    if (module_size > UINTPTR_MAX - base) return false;
    if (rva > module_size || module_size - rva < min_bytes) return false;
    if (rva > UINTPTR_MAX - base) return false;
    if (min_bytes > UINTPTR_MAX - base - rva) return false;
    return true;
}

}  // namespace pgr_sbg
