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

		const int clampedCount = outDesc.spectatorCount < 0
			? 0
			: (outDesc.spectatorCount > Core::kMaxRoomSpectators ? Core::kMaxRoomSpectators : outDesc.spectatorCount);
		outDesc.validSpectatorIds = 0;
		for (int i = 0; i < clampedCount; ++i)
		{
			const uintptr_t entryAddr = descAddr + GameOffsets::kDescSpectatorArray +
				static_cast<uintptr_t>(i) * GameOffsets::kDescSpectatorStride;
			uint32_t specLow = 0;
			uint32_t specHigh = 0;
			if (!host.ReadValue(entryAddr + GameOffsets::kDescSpectatorSteamLow, specLow) ||
				!host.ReadValue(entryAddr + GameOffsets::kDescSpectatorSteamHigh, specHigh))
			{
				continue;
			}

			const uint64_t specId = Core::CombineSteamId(specLow, specHigh);
			if (Core::IsIndividualSteamId(specId))
				outDesc.spectatorSteamIds[outDesc.validSpectatorIds++] = specId;
		}

		return true;
	}

	void* GameMemory::ReadGgpoSession(const Core::AddonHost& host)
	{
		const uintptr_t addr = host.RvaToAddress(GameOffsets::kGgpoSession);
		if (addr == 0)
			return nullptr;

		uintptr_t sessionPtr = 0;
		if (!host.ReadValue(addr, sessionPtr) || sessionPtr == 0)
			return nullptr;

		return reinterpret_cast<void*>(sessionPtr);
	}

	int GameMemory::ReadNetplayFrame(const Core::AddonHost& host)
	{
		return static_cast<int>(host.ReadDwordRva(GameOffsets::kNetplayFrame));
	}

	void GameMemory::CountSavedFrame(const Core::AddonHost& host)
	{
		host.WriteDwordRva(GameOffsets::kGgpoSavedFrames, host.ReadDwordRva(GameOffsets::kGgpoSavedFrames) + 1);
	}

	void GameMemory::OpenSoundRewind(const Core::AddonHost& host, int simFrame)
	{
		// The tail of load_game_state (0x1c10c0 in 1.43) without the restore; sounds then match by this frame.
		host.WriteDwordRva(GameOffsets::kNetplaySimFrame, static_cast<uint32_t>(simFrame));
		host.WriteDwordRva(GameOffsets::kSoundRollbackActive, 1);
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
}
