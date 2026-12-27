#pragma once
// Verified IL2CPP RVAs and struct offsets for the Smart Battle Gen PvP predictor,
// synced against dump.cs for Pokemon GO 0.441.2 (active profile version code 2026121002;
// minimum compatible build 2026120902). Every function RVA is relative to the
// libil2cpp.so mapping resolved at runtime from /proc/self/maps. No absolute VA is
// hardcoded anywhere in this module.
//
// Every anchor below is cross-checked against the device-verified
// /sdcard/Download/pvp_04412_hook_manifest.txt (434 normalized "0xRVA | signature"
// lines, zero collisions; includes 0x96EBB60, 0x96F2EA4 and 0x97AA35C). The
// kManifestAnchorRvas table and the host tests enforce that each anchor is present
// exactly once in the Dobby hook table and stays unique.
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
constexpr uint64_t kUpdateActorFromProto = 0x964E6C0ULL;
constexpr uint64_t kGetActorId = 0x964EEB8ULL;
constexpr uint64_t kGetRemainingCombatShields = 0x964F350ULL;
constexpr uint64_t kGetMaxNumShields = 0x964F508ULL;
}  // namespace BattleActorState

namespace BattlePokemonState {
constexpr uint64_t kUpdatePokemonFromProto = 0x9650C4CULL;
constexpr uint64_t kGetMove1 = 0x9651660ULL;
constexpr uint64_t kGetMove2 = 0x96516F8ULL;
constexpr uint64_t kGetMove3 = 0x9651790ULL;
constexpr uint64_t kGetSpecialMove = 0x9651828ULL;
}  // namespace BattlePokemonState

namespace BattleTurnAction {
constexpr uint64_t kSetAttack = 0x965470CULL;
constexpr uint64_t kSetShield = 0x96548F8ULL;
}  // namespace BattleTurnAction

namespace CombatVNextBattleState {
constexpr uint64_t kEnterState = 0x96E8EF4ULL;
constexpr uint64_t kEndCombatBattle = 0x96EB83CULL;
constexpr uint64_t kExitState = 0x96EBB60ULL;
}  // namespace CombatVNextBattleState

namespace CombatVNext {
constexpr uint64_t kStart = 0x96EA074ULL;
constexpr uint64_t kSync = 0x96EB038ULL;
constexpr uint64_t kEnd = 0x96EB83CULL;
constexpr uint64_t kVNextSync = 0x96EB8E0ULL;
constexpr uint64_t kExit = 0x96EBB60ULL;
}  // namespace CombatVNext

namespace CombatVNextGuiController {
constexpr uint64_t kDisableFastAttackInputs = 0x96F2EA4ULL;
constexpr uint64_t kGetIsInputBlocked = 0x96F3CA8ULL;
constexpr uint64_t kUpdateUiMode = 0x96F4418ULL;
constexpr uint64_t kRefreshSwapWidget = 0x96F5EB8ULL;
constexpr uint64_t kFadeSideSwapUI = 0x96F6BF4ULL;
}  // namespace CombatVNextGuiController

namespace CombatVNextGestureHandler {
constexpr uint64_t kGetSuppressFastAttackOnChargeButtonTap = 0x97AA35CULL;
}  // namespace CombatVNextGestureHandler

namespace CombatChallengeRpcService {
// Niantic.Holoholo.Combat.Challenge.CombatChallengeRpcService (0.441.2 VNext Team Leader).
constexpr uint64_t kOpenTeamLeaderVNextCombatSession = 0xABCEFC0ULL;  // slot 14
constexpr uint64_t kCompleteTeamLeaderVNextCombatSession = 0xABCF0D0ULL;  // slot 15
constexpr int kOpenTeamLeaderVNextCombatSessionSlot = 14;
constexpr int kCompleteTeamLeaderVNextCombatSessionSlot = 15;
}  // namespace CombatChallengeRpcService

namespace CombatChallengeService {
// CombatChallengeService.CompleteNpcBattle(string opponentId), fallback/reference (slot 32).
constexpr uint64_t kCompleteNpcBattle = 0xABD3A8CULL;
constexpr int kCompleteNpcBattleSlot = 32;
}  // namespace CombatChallengeService

namespace BattlePartyService {
// BattlePartyService & CombatChallengeService (0.441.2).
constexpr uint64_t kGetFirstBrokenCondition = 0xABC17E4ULL;
constexpr uint64_t kOpenCombatChallenge = 0xABD32ECULL;
constexpr uint64_t kCompletePvpVNextCombatBattle = 0xABD3B44ULL;
constexpr uint64_t kSubmitCombatChallengePokemon = 0xABD4320ULL;
constexpr uint64_t kWaitForOpponentVNext = 0xABD5890ULL;
constexpr uint64_t kGetEligibleCombatLeagues = 0xABD9B18ULL;
constexpr uint64_t kVerifyEligibility = 0xAFD5C20ULL;
}  // namespace BattlePartyService

namespace Move {
// Move & Shadow/Purify protos (0.441.2).
constexpr uint64_t kGetMove2IsPurifiedExclusive = 0xB34A838ULL;
}  // namespace Move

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
constexpr uint64_t kBattleActorUpdateActorFromProtoRva = rva::BattleActorState::kUpdateActorFromProto;
constexpr uint64_t kBattleActorGetActorIdRva = rva::BattleActorState::kGetActorId;
constexpr uint64_t kBattleActorGetRemainingCombatShieldsRva = rva::BattleActorState::kGetRemainingCombatShields;
constexpr uint64_t kBattleActorGetMaxNumShieldsRva = rva::BattleActorState::kGetMaxNumShields;
constexpr uint64_t kBattlePokemonUpdatePokemonFromProtoRva = rva::BattlePokemonState::kUpdatePokemonFromProto;
constexpr uint64_t kBattlePokemonGetMove1Rva = rva::BattlePokemonState::kGetMove1;
constexpr uint64_t kBattlePokemonGetMove2Rva = rva::BattlePokemonState::kGetMove2;
constexpr uint64_t kBattlePokemonGetMove3Rva = rva::BattlePokemonState::kGetMove3;
constexpr uint64_t kBattlePokemonGetSpecialMoveRva = rva::BattlePokemonState::kGetSpecialMove;
constexpr uint64_t kBattleTurnActionSetAttackRva = rva::BattleTurnAction::kSetAttack;
constexpr uint64_t kBattleTurnActionSetShieldRva = rva::BattleTurnAction::kSetShield;
constexpr uint64_t kCombatVNextEnterStateRva = rva::CombatVNextBattleState::kEnterState;
constexpr uint64_t kCombatVNextEndCombatBattleRva = rva::CombatVNextBattleState::kEndCombatBattle;
constexpr uint64_t kCombatVNextExitStateRva = rva::CombatVNextBattleState::kExitState;
constexpr uint64_t kCombatVNextStartRva = rva::CombatVNext::kStart;
constexpr uint64_t kCombatVNextSyncRva = rva::CombatVNext::kSync;
constexpr uint64_t kCombatVNextEndRva = rva::CombatVNext::kEnd;
constexpr uint64_t kCombatVNextVNextSyncRva = rva::CombatVNext::kVNextSync;
constexpr uint64_t kCombatVNextExitRva = rva::CombatVNext::kExit;
constexpr uint64_t kGuiDisableFastAttackInputsRva = rva::CombatVNextGuiController::kDisableFastAttackInputs;
constexpr uint64_t kGuiGetIsInputBlockedRva = rva::CombatVNextGuiController::kGetIsInputBlocked;
constexpr uint64_t kGuiUpdateUiModeRva = rva::CombatVNextGuiController::kUpdateUiMode;
constexpr uint64_t kGuiRefreshSwapWidgetRva = rva::CombatVNextGuiController::kRefreshSwapWidget;
constexpr uint64_t kGuiFadeSideSwapUIRva = rva::CombatVNextGuiController::kFadeSideSwapUI;
constexpr uint64_t kGestureSuppressFastAttackOnChargeTapRva =
    rva::CombatVNextGestureHandler::kGetSuppressFastAttackOnChargeButtonTap;
constexpr uint64_t kPartyGetFirstBrokenConditionRva = rva::BattlePartyService::kGetFirstBrokenCondition;
constexpr uint64_t kPartyOpenCombatChallengeRva = rva::BattlePartyService::kOpenCombatChallenge;
constexpr uint64_t kPartyCompletePvpVNextCombatBattleRva =
    rva::BattlePartyService::kCompletePvpVNextCombatBattle;
constexpr uint64_t kPartySubmitCombatChallengePokemonRva =
    rva::BattlePartyService::kSubmitCombatChallengePokemon;
constexpr uint64_t kPartyWaitForOpponentVNextRva = rva::BattlePartyService::kWaitForOpponentVNext;
constexpr uint64_t kPartyGetEligibleCombatLeaguesRva = rva::BattlePartyService::kGetEligibleCombatLeagues;
constexpr uint64_t kPartyVerifyEligibilityRva = rva::BattlePartyService::kVerifyEligibility;
constexpr uint64_t kTeamLeaderOpenRva = rva::CombatChallengeRpcService::kOpenTeamLeaderVNextCombatSession;
constexpr uint64_t kTeamLeaderCompleteRva = rva::CombatChallengeRpcService::kCompleteTeamLeaderVNextCombatSession;
constexpr uint64_t kCompleteNpcBattleRva = rva::CombatChallengeService::kCompleteNpcBattle;
constexpr uint64_t kMoveGetMove2IsPurifiedExclusiveRva = rva::Move::kGetMove2IsPurifiedExclusive;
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
constexpr size_t kPartyId = 0x70;            // verified 0.441.2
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

// Team Leader VNext RPC protos (0.441.2, cold-path only).
namespace StartTeamLeaderBattleProto {
constexpr size_t kRoster = 0x10;         // RepeatedField<ulong>
constexpr size_t kNpcTemplateId = 0x18;  // string
}  // namespace StartTeamLeaderBattleProto

namespace StartTeamLeaderBattleOutProto {
constexpr size_t kResult = 0x10;          // StartTeamLeaderBattleOutProto.Types.Result
constexpr size_t kPvpBattleDetail = 0x18; // PvpBattleDetail
}  // namespace StartTeamLeaderBattleOutProto

namespace CompleteTeamLeaderBattleProto {
constexpr size_t kNpcTemplateId = 0x10;  // string
}  // namespace CompleteTeamLeaderBattleProto

namespace CompleteTeamLeaderBattleOutProto {
constexpr size_t kResult = 0x10;         // CompleteTeamLeaderBattleOutProto.Types.Result
constexpr size_t kBattleResults = 0x18;  // BattleResults
}  // namespace CompleteTeamLeaderBattleOutProto

// CombatMoveSettingsProto / CombatMoveBuffsProto (0.441.2, cold-path only).
namespace CombatMoveSettingsProto {
constexpr size_t kUniqueId = 0x10;
constexpr size_t kType = 0x14;      // HoloPokemonType (confirmed 0.441.2)
constexpr size_t kPower = 0x18;
constexpr size_t kDurationTurns = 0x28;
constexpr size_t kEnergyDelta = 0x2C;
constexpr size_t kBuffs = 0x30;
constexpr size_t kModifier = 0x38;  // MoveModifierProto pointer (confirmed 0.441.2)
}  // namespace CombatMoveSettingsProto

// MoveModifierProto / ModifierCondition / MoveModifierMode (0.441.2, confirmed).
namespace MoveModifierProto {
constexpr size_t kModifier = 0x38;
constexpr size_t kVsEffect = 0xA0;
}  // namespace MoveModifierProto
namespace ModifierCondition {
constexpr size_t kCondition = 0x10;
}  // namespace ModifierCondition
namespace MoveModifierMode {
constexpr int kFirst = 11;
constexpr int kLast = 14;
}  // namespace MoveModifierMode
constexpr int kMoveModifierModeMin = MoveModifierMode::kFirst;
constexpr int kMoveModifierModeMax = MoveModifierMode::kLast;

// Confirmed Pokemon GO / Combat proto move slots (0.441.2).
namespace PokemonProtoFields {
constexpr size_t kMove2 = 0x2C;
constexpr size_t kMove3 = 0x30;
}  // namespace PokemonProtoFields
namespace BattlePartyState {
constexpr size_t kCombatLeagueTemplateId = 0x50;  // BattlePartyCombatLeagueTemplateId
}  // namespace BattlePartyState

// Confirmed Pokemon GO 0.441.2 dump.cs type indices / method slots used by the Team Leader
// and GBL entry paths. Method names resolved by reflection: GetCombatNpcTrainer(string,string),
// GetAllCombatNpcTrainerNames(), CreateNpcCombatChallenge(profile, leagueId, pokemon, type=1),
// StartNpcCombat, GetNpcCombatRewards, StartMatchmaking(string,IEnumerable<ulong>), MatchFound,
// plus OpenNpcCombatSessionData/OpenNpcCombatSessionResponseData; interfaces
// ICombatChallengeService, IVsSeekerService, IBattlePartyService, ArenaCombatState.
namespace Confirmed04412 {
constexpr int kNpcCombatStarterTypeDefIndex = 6357;
constexpr int kStartNpcCombatSlot = 6288;
constexpr int kNpcCombatStateTypeDefIndex = 6297;
constexpr int kNpcCombatResolveStateTypeDefIndex = 6062;
constexpr int kCombatMoveSettingsProtoTypeDefIndex = 16223;
constexpr int kCombatMoveBuffsProtoTypeDefIndex = 16220;
constexpr int kHoloPokemonMoveTypeDefIndex = 17137;
constexpr int kCombatLeagueProtoTypeDefIndex = 18718;
}  // namespace Confirmed04412

namespace CombatMoveBuffsProto {
constexpr size_t kFieldsStart = 0x10;
constexpr size_t kAttackerAttackStatChange = 0x10;
constexpr size_t kAttackerDefenseStatChange = 0x14;
constexpr size_t kTargetAttackStatChange = 0x18;
constexpr size_t kTargetDefenseStatChange = 0x1C;
constexpr size_t kBuffActivationChance = 0x20;
}  // namespace CombatMoveBuffsProto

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

// ---------------------------------------------------------------------------
// Device-verified 0.441.2 hook manifest anchors (unique RVAs). Used by the host
// tests to prove parity between the verified manifest subset and the Dobby table.
// ---------------------------------------------------------------------------
constexpr uint64_t kManifestAnchorRvas[] = {
    0x964E6C0ULL,  // BattleActorState.UpdateActorFromProto
    0x964F350ULL,  // BattleActorState.get_RemainingCombatShields
    0x9650C4CULL,  // BattlePokemonState.UpdatePokemonFromProto
    0x9651660ULL,  // BattlePokemonState.get_Move1
    0x96516F8ULL,  // BattlePokemonState.get_Move2
    0x9651790ULL,  // BattlePokemonState.get_Move3
    0x9651828ULL,  // BattlePokemonState.get_SpecialMove
    0x96E8EF4ULL,  // CombatVNextBattleState.EnterState
    0x96EB83CULL,  // CombatVNextBattleState.EndCombatBattle
    0x96EBB60ULL,  // CombatVNextBattleState.ExitState
    0x96F2EA4ULL,  // CombatVNextGuiController.DisableFastAttackInputs
    0x96F3CA8ULL,  // CombatVNextGuiController.get_IsInputBlocked
    0x96F4418ULL,  // CombatVNextGuiController.UpdateUiMode
    0x96F5EB8ULL,  // CombatVNextGuiController.RefreshSwapWidget
    0x96F6BF4ULL,  // CombatVNextGuiController.FadeSideSwapUI
    0x97AA35CULL,  // CombatVNextGestureHandler.get_SuppressFastAttackOnChargeButtonTap
    0xABC17E4ULL,  // BattlePartyService.GetFirstBrokenCondition
    0xABD32ECULL,  // BattlePartyService.OpenCombatChallenge
    0xABD3B44ULL,  // BattlePartyService.CompletePvpVNextCombatBattle
    0xABD4320ULL,  // BattlePartyService.SubmitCombatChallengePokemon
    0xABD5890ULL,  // BattlePartyService.WaitForOpponentVNext
    0xABD9B18ULL,  // BattlePartyService.GetEligibleCombatLeagues
    0xAFD5C20ULL,  // BattlePartyService.VerifyEligibility
    0xB34A838ULL,  // Move.get_Move2IsPurifiedExclusive
};
constexpr int kManifestAnchorCount =
    static_cast<int>(sizeof(kManifestAnchorRvas) / sizeof(kManifestAnchorRvas[0]));

static_assert(kProtoSwapAvailableTurn == 0x38, "proto swap-available turn must stay +0x38");
static_assert(off::BattleActorState::kSwapAvailableTurn == 0x78, "actor swap-available turn must stay +0x78");
static_assert(off::BattleActorState::kPartyId == 0x70, "actor party id must stay +0x70");
static_assert(off::BattlePokemonState::kCurrentShields == 0x6C, "pokemon current shields must stay +0x6C");
static_assert(off::BattleActorState::kAttackBoostsToBroadcast == 0x50, "boosts to broadcast must stay +0x50");
static_assert(off::BattleActorState::kAttackBoostBroadcastSerialWatermark == 0x64,
              "boost broadcast watermark must stay +0x64");
static_assert(off::CombatMoveSettingsProto::kUniqueId == 0x10, "move unique id must stay +0x10");
static_assert(off::CombatMoveSettingsProto::kType == 0x14, "move type must stay +0x14");
static_assert(off::CombatMoveSettingsProto::kPower == 0x18, "move power must stay +0x18");
static_assert(off::CombatMoveSettingsProto::kDurationTurns == 0x28, "move duration turns must stay +0x28");
static_assert(off::CombatMoveSettingsProto::kEnergyDelta == 0x2C, "move energy delta must stay +0x2C");
static_assert(off::CombatMoveSettingsProto::kBuffs == 0x30, "move buffs must stay +0x30");
static_assert(off::CombatMoveSettingsProto::kModifier == 0x38, "move modifier must stay +0x38");
static_assert(off::MoveModifierProto::kModifier == 0x38, "MoveModifierProto.Modifier must stay +0x38");
static_assert(off::MoveModifierProto::kVsEffect == 0xA0, "MoveModifierProto.VsEffect must stay +0xA0");
static_assert(off::ModifierCondition::kCondition == 0x10, "ModifierCondition must stay +0x10");
static_assert(off::MoveModifierMode::kFirst == 11 && off::MoveModifierMode::kLast == 14,
              "MoveModifierMode range must stay 11..14");
static_assert(off::PokemonProtoFields::kMove2 == 0x2C, "Move2 must stay +0x2C");
static_assert(off::PokemonProtoFields::kMove3 == 0x30, "Move3 must stay +0x30");
static_assert(off::BattlePartyState::kCombatLeagueTemplateId == 0x50,
              "BattlePartyCombatLeagueTemplateId must stay +0x50");
static_assert(off::CombatMoveBuffsProto::kAttackerAttackStatChange == 0x10,
              "attacker attack stage change must stay +0x10");
static_assert(off::CombatMoveBuffsProto::kAttackerDefenseStatChange == 0x14,
              "attacker defense stage change must stay +0x14");
static_assert(off::CombatMoveBuffsProto::kTargetAttackStatChange == 0x18,
              "target attack stage change must stay +0x18");
static_assert(off::CombatMoveBuffsProto::kTargetDefenseStatChange == 0x1C,
              "target defense stage change must stay +0x1C");
static_assert(off::CombatMoveBuffsProto::kBuffActivationChance == 0x20,
              "buff activation chance must stay +0x20");
static_assert(off::StartTeamLeaderBattleProto::kRoster == 0x10, "StartTeamLeaderBattleProto.Roster must stay +0x10");
static_assert(off::StartTeamLeaderBattleProto::kNpcTemplateId == 0x18, "StartTeamLeaderBattleProto.NpcTemplateId must stay +0x18");
static_assert(off::StartTeamLeaderBattleOutProto::kResult == 0x10, "StartTeamLeaderBattleOutProto.Result must stay +0x10");
static_assert(off::StartTeamLeaderBattleOutProto::kPvpBattleDetail == 0x18, "StartTeamLeaderBattleOutProto.PvpBattleDetail must stay +0x18");
static_assert(off::CompleteTeamLeaderBattleProto::kNpcTemplateId == 0x10, "CompleteTeamLeaderBattleProto.NpcTemplateId must stay +0x10");
static_assert(off::CompleteTeamLeaderBattleOutProto::kResult == 0x10, "CompleteTeamLeaderBattleOutProto.Result must stay +0x10");
static_assert(off::CompleteTeamLeaderBattleOutProto::kBattleResults == 0x18, "CompleteTeamLeaderBattleOutProto.BattleResults must stay +0x18");
static_assert(rva::CombatChallengeRpcService::kOpenTeamLeaderVNextCombatSessionSlot == 14, "OpenTeamLeaderVNextCombatSession slot must stay 14");
static_assert(rva::CombatChallengeRpcService::kCompleteTeamLeaderVNextCombatSessionSlot == 15, "CompleteTeamLeaderVNextCombatSession slot must stay 15");
static_assert(rva::CombatChallengeService::kCompleteNpcBattleSlot == 32, "CompleteNpcBattle slot must stay 32");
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
