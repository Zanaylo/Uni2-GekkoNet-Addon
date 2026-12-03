#pragma once

#include <cstddef>
#include <cstdint>

namespace GekkoAddon::Infra::GameOffsets
{
	constexpr uintptr_t kFnStartSessionFromDescription = 0x1c21c0;
	constexpr uintptr_t kFnPeer2PeerCtor = 0x09d110;
	constexpr uintptr_t kFnSpectatorFactory = 0x09e840;
	constexpr uintptr_t kFnOperatorDeleteSized = 0x099082;
	constexpr uintptr_t kFnSerializeBattleState = 0x1bff80;
	constexpr uintptr_t kFnLobbySlotDraw = 0x33db40;

	constexpr uintptr_t kGgpoSession = 0x4448858;
	constexpr uintptr_t kGgpoSavedFrames = 0x4448854;
	constexpr uintptr_t kNetplayFrame = 0x5a49a4;
	constexpr uintptr_t kRollbackCount = 0x845194;
	constexpr uintptr_t kTimeSyncPendingStalls = 0x38c5a9c;
	constexpr uintptr_t kTimeSyncLevel = 0x3802a5c;
	constexpr uintptr_t kFrameWaitHasQpc = 0x848e48;
	constexpr uintptr_t kFrameWaitFrequency = 0x848e50;
	constexpr uintptr_t kFrameWaitStart = 0x848e68;
	constexpr uintptr_t kSessionManagerLobbyId = 0x849031;
	constexpr uintptr_t kOnlineMatchFlag = 0x1603224;
	constexpr uintptr_t kLobbySlotTable = 0x37d2400;

	constexpr uintptr_t kDescGgpo = 0x00;
	constexpr uintptr_t kDescOfflineFlag = 0x04;
	constexpr uintptr_t kDescLocalIndex = 0x08;
	constexpr uintptr_t kDescRemoteSteamLow = 0x5c;
	constexpr uintptr_t kDescRemoteSteamHigh = 0x60;
	constexpr uintptr_t kDescSpectatorEntries = 0x64;
	constexpr uintptr_t kDescSpectatorStride = 0x4c;
	constexpr uintptr_t kDescSpectatorSteamLow = 0x44;
	constexpr uintptr_t kDescSpectatorSteamHigh = 0x48;
	constexpr uintptr_t kDescSpectatorCount = 0x278;

	constexpr uintptr_t kLobbySlotStride = 0x78;
	constexpr uintptr_t kLobbySlotStateOffset = 0x04;
	constexpr uintptr_t kLobbySlotSteamIdOffset = 0x10;
	constexpr uintptr_t kLobbySlotSlideXOffset = 0x274a0;
	constexpr int kLobbySlotCount = 9;

	constexpr size_t kPeer2PeerAllocationBytes = 0x5d890;
}
