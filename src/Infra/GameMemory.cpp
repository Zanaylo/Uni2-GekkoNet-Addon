#include "Infra/GameMemory.h"

#include "Core/SteamId.h"
#include "Infra/GameOffsets.h"

namespace GekkoAddon::Infra
{
	uint64_t GameMemory::ReadLobbyId(const Core::AddonHost& host)
	{
		const uintptr_t addr = host.RvaToAddress(GameOffsets::kSessionManagerLobbyId);
		if (addr == 0)
			return 0;

		uint32_t low = 0;
		uint32_t high = 0;
		if (!host.ReadValue(addr, low) || !host.ReadValue(addr + 4, high))
			return 0;

		const uint64_t id = Core::CombineSteamId(low, high);
		return Core::IsLobbySteamId(id) ? id : 0;
	}

	bool GameMemory::ReadOnlineFlag(const Core::AddonHost& host)
	{
		uint8_t flag = 0;
		const uintptr_t addr = host.RvaToAddress(GameOffsets::kOnlineMatchFlag);
		return host.ReadValue(addr, flag) && flag != 0;
	}

	bool GameMemory::ReadLobbySlotSteamId(const Core::AddonHost& host, int entryIndex, uint64_t& outSteamId)
	{
		outSteamId = 0;
		if (entryIndex < 0 || entryIndex >= GameOffsets::kLobbySlotCount)
			return false;

		const uintptr_t table = host.RvaToAddress(GameOffsets::kLobbySlotTable);
		if (table == 0)
			return false;

		const uintptr_t base = table + static_cast<uintptr_t>(entryIndex) * GameOffsets::kLobbySlotStride;
		uint32_t state = 0;
		uint64_t steamId = 0;

		if (!host.ReadValue(base + GameOffsets::kLobbySlotStateOffset, state) || state != 1)
			return false;

		if (!host.ReadValue(base + GameOffsets::kLobbySlotSteamIdOffset, steamId) || steamId == 0)
			return false;

		outSteamId = steamId;
		return true;
	}

	bool GameMemory::ReadSessionDescription(const Core::AddonHost& host, void* holder, SessionDescription& outDesc)
	{
		outDesc = {};
		if (holder == nullptr)
			return false;

		uintptr_t descAddr = 0;
		if (!host.ReadValue(reinterpret_cast<uintptr_t>(holder), descAddr) || descAddr == 0)
			return false;

		uint32_t remoteLow = 0;
		uint32_t remoteHigh = 0;
		const bool readOk =
			host.ReadValue(descAddr + GameOffsets::kDescGgpo, outDesc.ggpoPath) &&
			host.ReadValue(descAddr + GameOffsets::kDescOfflineFlag, outDesc.offlineFlag) &&
			host.ReadValue(descAddr + GameOffsets::kDescLocalIndex, outDesc.localIndex) &&
			host.ReadValue(descAddr + GameOffsets::kDescRemoteSteamLow, remoteLow) &&
			host.ReadValue(descAddr + GameOffsets::kDescRemoteSteamHigh, remoteHigh) &&
			host.ReadValue(descAddr + GameOffsets::kDescSpectatorCount, outDesc.spectatorCount);

		if (!readOk)
			return false;

		outDesc.remoteSteamId = Core::CombineSteamId(remoteLow, remoteHigh);
		outDesc.descriptorAddress = descAddr;
		return true;
	}

	bool GameMemory::ReadSpectatorSteamId(
		const Core::AddonHost& host,
		uintptr_t descriptorAddress,
		int index,
		uint64_t& outSteamId)
	{
		outSteamId = 0;
		if (descriptorAddress == 0 || index < 0 || index >= Core::kMaxSpectators)
			return false;

		const uintptr_t entry = descriptorAddress + GameOffsets::kDescSpectatorEntries +
			static_cast<uintptr_t>(index) * GameOffsets::kDescSpectatorStride;

		uint32_t low = 0;
		uint32_t high = 0;
		if (!host.ReadValue(entry + GameOffsets::kDescSpectatorSteamLow, low) ||
			!host.ReadValue(entry + GameOffsets::kDescSpectatorSteamHigh, high))
		{
			return false;
		}

		outSteamId = Core::CombineSteamId(low, high);
		return outSteamId != 0;
	}

	bool GameMemory::ReadFrameWaitClock(const Core::AddonHost& host, FrameWaitClock& outClock)
	{
		outClock = {};
		if (host.ReadDwordRva(GameOffsets::kFrameWaitHasQpc) == 0)
			return false;

		const uintptr_t freqAddr = host.RvaToAddress(GameOffsets::kFrameWaitFrequency);
		const uintptr_t startAddr = host.RvaToAddress(GameOffsets::kFrameWaitStart);
		if (!host.ReadValue(freqAddr, outClock.frequency) || !host.ReadValue(startAddr, outClock.startTicks))
			return false;

		return outClock.frequency > 0;
	}

	void GameMemory::WriteFrameWaitStart(const Core::AddonHost& host, int64_t updatedTicks)
	{
		host.WriteValue(host.RvaToAddress(GameOffsets::kFrameWaitStart), updatedTicks);
	}

	void GameMemory::TriggerTimeSyncStall(const Core::AddonHost& host)
	{
		host.WriteDwordRva(GameOffsets::kTimeSyncPendingStalls, 1);
		host.WriteDwordRva(GameOffsets::kTimeSyncLevel, 0);
	}
}
