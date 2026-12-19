#pragma once

#include <cstddef>
#include <cstdint>

namespace GekkoAddon::Infra::GameOffsets
{
	constexpr uintptr_t kFnStartSessionFromDescription = 0x1c21c0;
	constexpr uintptr_t kFnPeer2PeerCtor = 0x09d110;
	constexpr uintptr_t kFnOperatorDeleteSized = 0x099082;
	constexpr uintptr_t kFnSerializeBattleState = 0x1bff80;
	constexpr uintptr_t kFnRankMatchSetup = 0x2e0840;
	constexpr uintptr_t kFnApplyMatchBlock = 0x447f60;
	constexpr uintptr_t kFnMatchDispatch = 0x2e1250;
	constexpr uintptr_t kFnSessionTeardown = 0x1c0550;
	constexpr uintptr_t kFnLobbySlotDraw = 0x33db40;
	constexpr uintptr_t kFnRoomSearchRowDraw = 0x369070;
	constexpr uintptr_t kFnRankedAcceptTick = 0x1dbe80;
	constexpr uintptr_t kFnBuildBattleSession = 0x2b0a00;
	constexpr uintptr_t kFnCheckRankedReadyPhase = 0x1d9760;
	constexpr uintptr_t kFnAdvanceBattleFrame = 0x1c1280;
	constexpr uintptr_t kFnIntroSkipHold = 0x244400;
	constexpr uintptr_t kFnPlayMenuSe = 0x0d9d70;
	constexpr uintptr_t kFnDelayInputTick = 0x2fa390;
	constexpr uintptr_t kFnDelayHudFormat = 0x3857a0;
	constexpr uintptr_t kFnMenuNavRead = 0x479180;
	constexpr uintptr_t kFnRematchBarDraw = 0x47aa40;
	constexpr uintptr_t kPatchPingLocationBias = 0x0ef878;

	constexpr uintptr_t kSoundManager = 0x5a46f0;
	constexpr uintptr_t kPadStateTable = 0x1d59d88;
	constexpr size_t kPadStateStride = 0x9c;
	constexpr uintptr_t kPadStateL2Offset = 0x13;
	constexpr uintptr_t kDelayHudPrefixTable = 0x53a000;
	constexpr uintptr_t kDelayHudSuffixTable = 0x53a004;
	constexpr uintptr_t kLocalizedStringTable = 0x5df700;
	constexpr uintptr_t kRematchDelayPrefixPtr = 0x5df864;
	constexpr uintptr_t kRematchDelaySuffixPtr = 0x5df868;
	constexpr int kMenuTickSeId = 0x9c;

	constexpr uintptr_t kSceneId = 0x5a4a84;
	constexpr int32_t kSceneBattle = 1;
	constexpr int32_t kSceneWinDemo = 12;
	constexpr int32_t kSceneBattleStart = 0x0f;
	constexpr uintptr_t kGgpoPollGuard = 0x5a469d;
	constexpr uintptr_t kIntroSkipFlag = 0x7764bf;
	constexpr uintptr_t kBattleStartInitFlag = 0x776b64;
	constexpr uintptr_t kBattleStartClearDword = 0x776b88;
	constexpr uintptr_t kBattleStartClearByte = 0x776b8c;
	constexpr uintptr_t kIntroSkipHoldActive = 0x776b8d;
	constexpr uintptr_t kIntroSkipHoldArmed = 0x776b8e;
	constexpr uintptr_t kBattleStartVsDone = 0x84356c;
	constexpr uintptr_t kBattleStartState = 0x843578;
	constexpr int32_t kBattleStartVsScreen = 2;
	constexpr int32_t kBattleStartFadeBegin = 3;
	constexpr int32_t kBattleStartSync = 6;
	constexpr uintptr_t kRoomTaskState = 0xcbcf90;
	constexpr int32_t kRoomTaskBattleStarting = 0x16;
	constexpr int32_t kRoomTaskBarrier = 0x17;
	constexpr int32_t kRoomTaskBattle = 0x18;
	constexpr uintptr_t kReplayFlag = 0x1d54b16;
	constexpr uintptr_t kExternalInputResetDword = 0x1d595f0;
	constexpr uintptr_t kRankedSessionStep = 0x43fa8a0;
	constexpr uintptr_t kRankedSessionHolder = 0x43fa8a8;
	constexpr uintptr_t kBattleStartSessionStep = 0x43fce10;
	constexpr uintptr_t kBattleStartSessionHolder = 0x43fce18;
	constexpr uintptr_t kBattleStartSyncTimer = 0x43ff238;
	constexpr int32_t kMatchKindRoom = 2;

	constexpr uintptr_t kLobbySlotSlideX = 0x274a0;
	constexpr uintptr_t kLobbySlotTable = 0x37d2400;
	constexpr size_t kLobbySlotStride = 0x78;
	constexpr uintptr_t kLobbySlotStateOffset = 0x04;
	constexpr uintptr_t kLobbySlotSteamIdOffset = 0x10;
	constexpr int kLobbySlotCount = 9;
	constexpr int32_t kLobbySlotOccupied = 1;

	constexpr uintptr_t kMatchmakingState = 0x1d58fc0;
	constexpr uintptr_t kMatchmakingSubState = 0x1d58fc4;
	constexpr uintptr_t kMatchmakingPeerSteamId = 0x1d594e8;
	constexpr int32_t kMatchmakingStateMatched = 6;
	constexpr int32_t kMatchmakingSubProfileStart = 6;
	constexpr int32_t kMatchmakingSubAccept = 8;
	constexpr int32_t kMatchmakingSubProfileEnd = 9;

	constexpr uintptr_t kGgpoSavedFrames = 0x4448854;
	constexpr uintptr_t kGgpoSession = 0x4448858;
	constexpr uintptr_t kSpectatorOnEvent = 0x28;
	constexpr uintptr_t kNetplayFrame = 0x5a49a4;
	constexpr uintptr_t kNetplaySimFrame = 0x5a49a8;
	constexpr uintptr_t kSoundRollbackActive = 0x5a4738;
	constexpr uintptr_t kFrameWaitHasQpc = 0x848e48;
	constexpr uintptr_t kFrameWaitFrequency = 0x848e50;
	constexpr uintptr_t kFrameWaitStart = 0x848e68;
	constexpr uintptr_t kSessionManagerLobbyId = 0x849031;
	constexpr uintptr_t kSessionManagerLobbyCount = 0x84903c;
	constexpr uintptr_t kRoomSearchManagerPtr = 0x849520;

	constexpr uintptr_t kDescGgpo = 0x00;
	constexpr uintptr_t kDescOfflineFlag = 0x04;
	constexpr uintptr_t kDescLocalIndex = 0x08;
	constexpr uintptr_t kDescLocalPort = 0x0c;
	constexpr uintptr_t kDescFrameDelay = 0x10;
	constexpr uintptr_t kDescPadSlot = 0x14;
	constexpr uintptr_t kDescRemoteIp = 0x18;
	constexpr size_t kDescRemoteIpBytes = 0x40;
	constexpr uintptr_t kDescRemotePort = 0x58;
	constexpr uintptr_t kDescRemoteSteamLow = 0x5c;
	constexpr uintptr_t kDescRemoteSteamHigh = 0x60;
	constexpr uintptr_t kDescSpectatorArray = 0x64;
	constexpr uintptr_t kDescSpectatorStride = 0x4c;
	constexpr uintptr_t kDescSpectatorSteamLow = 0x44;
	constexpr uintptr_t kDescSpectatorSteamHigh = 0x48;
	constexpr uintptr_t kDescSpectatorCount = 0x278;

	constexpr size_t kSessionDescriptionSize = 0x280;
	constexpr uint32_t kGgpoLocalPort = 0xe4a;
	constexpr uintptr_t kInputDelayOption = 0x5a862a;
	constexpr uintptr_t kNetplayPadSlot = 0x7762e8;

	constexpr uintptr_t kMatchRecords = 0x1d59b50;
	constexpr size_t kMatchRecordsSize = 0x80;
	constexpr uintptr_t kMatchRecordStride = 0x40;
	constexpr uintptr_t kMatchRecordStage = 0x24;
	constexpr uintptr_t kMatchKind = 0x1d58fe4;
	constexpr int32_t kMatchKindRank = 1;
	constexpr uintptr_t kMatchLocalSide = 0x1d59520;
	constexpr uintptr_t kMatchRemoteSide = 0x1d59524;
	constexpr int32_t kMatchSpectatorSide = -1;
	constexpr uintptr_t kMatchSettingsWin = 0x1d58fd4;
	constexpr uintptr_t kMatchSeedCounter = 0x1d595e0;
	constexpr uintptr_t kStageLocalPick = 0x4448868;
	constexpr uintptr_t kReadyFlags = 0x1d5962c;
	constexpr int kReadyPhasesPerSide = 3;
	constexpr int kReadyBattleStart = 1;
	constexpr uintptr_t kAfterMatchState = 0x84380c;
	constexpr uint32_t kAfterMatchAwaitRematch = 0x401;
	constexpr uintptr_t kExternalInputFlag = 0x1d595ec;
	constexpr uintptr_t kOnlineMatchFlag = 0x1d595ed;
	constexpr uintptr_t kBattleRuleA = 0x4448798;
	constexpr uintptr_t kBattleRuleB = 0x444879c;
	constexpr uintptr_t kBattleRuleC = 0x4448768;
	constexpr uintptr_t kBattleRuleD = 0x444876c;
	constexpr int32_t kMatchCaseMainMenu = 0xb;

	constexpr size_t kPeer2PeerAllocationBytes = 0x5d890;
	constexpr size_t kSpectatorBackendAllocationBytes = 0x2f2c4;
}

namespace GekkoAddon::Infra::MbtlOffsets
{
	// Verified against MBTL.exe PE stamp 0x6B0E6993; hook sites also verify prologues before installing.
	constexpr uintptr_t kFnLobbySlotDraw = 0x2cc980;
	constexpr uintptr_t kFnRoomSearchCardDraw = 0x2f43b0;
	constexpr uintptr_t kFnRankedAcceptTick = 0x1a6d40;
	constexpr uintptr_t kFnBuildBattleSession = 0x24e910;
	constexpr uintptr_t kFnCheckRankedReadyPhase = 0x1a3fa0;
	constexpr uintptr_t kFnAdvanceBattleFrame = 0x18ac10;
	constexpr uintptr_t kFnPlayMenuSe = 0x0bc260;
	constexpr uintptr_t kFnDelayInputTick = 0x292620;
	constexpr uintptr_t kFnDelayHudFormat = 0x30b290;
	constexpr uintptr_t kFnMenuNavRead = 0x3ee700;
	constexpr uintptr_t kFnRematchBarDraw = 0x3eee60;

	constexpr uintptr_t kSoundManager = 0x62eb20;
	constexpr uintptr_t kPadStateTable = 0x17a83c0;
	constexpr size_t kPadStateStride = 0x9c;
	constexpr uintptr_t kPadStateL2Offset = 0x13;
	constexpr uintptr_t kNetplayPadSlot = 0x80b758;
	constexpr uintptr_t kDelayHudPrefixTable = 0x4e4888;
	constexpr uintptr_t kDelayHudSuffixTable = 0x4e488c;
	constexpr uintptr_t kLocalizedStringTable = 0x67c834;
	constexpr uintptr_t kRematchDelayPrefixPtr = 0x67c96c;
	constexpr uintptr_t kRematchDelaySuffixPtr = 0x67c970;
	constexpr int kMenuTickSeId = 0x9c;

	constexpr uintptr_t kSceneId = 0x6657b0;
	constexpr int32_t kSceneBattle = 1;
	constexpr int32_t kSceneWinDemo = 12;
	constexpr int32_t kSceneBattleStart = 0x0f;
	constexpr uintptr_t kGgpoPollGuard = 0x62ea5c;
	constexpr uintptr_t kIntroSkipFlag = 0x324a37f;
	constexpr uintptr_t kBattleStartInitFlag = 0x80bddc;
	constexpr uintptr_t kBattleStartVsDone = 0x87a304;
	constexpr uintptr_t kBattleStartState = 0x87a314;
	constexpr uintptr_t kRoomTaskState = 0xd46e24;
	constexpr int32_t kRoomTaskBattleStarting = 0x14;
	constexpr int32_t kRoomTaskBarrier = 0x15;
	constexpr int32_t kRoomTaskBattle = 0x16;
	constexpr uintptr_t kReplayFlag = 0x17a490a;
	constexpr uintptr_t kExternalInputFlag = 0x17a7c7c;
	constexpr uintptr_t kOnlineMatchFlag = 0x17a7c7d;
	constexpr uintptr_t kExternalInputResetDword = 0x17a7c80;
	constexpr uintptr_t kRankedSessionStep = 0x3204620;
	constexpr uintptr_t kRankedSessionHolder = 0x3204624;
	constexpr uintptr_t kBattleStartSessionStep = 0x32065f0;
	constexpr uintptr_t kBattleStartSessionHolder = 0x32065f4;

	constexpr uintptr_t kLobbySlotTable = 0x2922940;
	constexpr size_t kLobbySlotStride = 0x70;
	constexpr uintptr_t kLobbySlotStateOffset = 0x04;
	constexpr uintptr_t kLobbySlotSteamIdOffset = 0x10;
	constexpr int kLobbySlotCount = 8;
	constexpr int32_t kLobbySlotOccupied = 1;
	constexpr uintptr_t kSessionManagerLobbyCount = 0x6ea658;
	constexpr uintptr_t kSessionManagerLobbyId = 0x89d510;

	constexpr uintptr_t kMatchKind = 0x17a7734;
	constexpr int32_t kMatchKindRank = 1;
	constexpr int32_t kMatchKindRoom = 2;
	constexpr uintptr_t kMatchLocalSide = 0x17a7bb0;
	constexpr uintptr_t kMatchmakingState = 0x17a7710;
	constexpr uintptr_t kMatchmakingSubState = 0x17a7714;
	constexpr uintptr_t kMatchmakingPeerSteamId = 0x17a7aa0;
	constexpr int32_t kMatchmakingStateMatched = 6;
	constexpr int32_t kMatchmakingSubProfileStart = 7;
	constexpr int32_t kMatchmakingSubAccept = 9;
	constexpr int32_t kMatchmakingSubProfileEnd = 10;

	constexpr uintptr_t kDescRemoteSteamId = 0x18;
	constexpr uintptr_t kDescSpectatorSteamId = 0x00;
	constexpr uintptr_t kDescSpectatorCount = 0x22c;
	constexpr size_t kSessionDescriptionSize = 0x230;

	constexpr size_t kPeer2PeerAllocationBytes = 0x4ba90;
	constexpr size_t kSpectatorBackendAllocationBytes = 0x34d4;
}
