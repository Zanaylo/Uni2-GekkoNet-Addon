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
	constexpr uintptr_t kDescRemoteSteamId = 0x18;
	constexpr uintptr_t kDescSpectatorSteamId = 0x00;
	constexpr uintptr_t kDescSpectatorCount = 0x22c;

	constexpr size_t kPeer2PeerAllocationBytes = 0x4ba90;
	constexpr size_t kSpectatorBackendAllocationBytes = 0x34d4;
}
