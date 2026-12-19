#include "Infra/GameMemory.h"

#include "Core/SteamId.h"
#include "Infra/GameOffsets.h"

namespace GekkoAddon::Infra
{
	uint64_t GameMemory::ReadLobbyId(const Core::AddonHost& host, const GameBinding& game)
	{
		const uintptr_t rva = game.profile == &kUni2Profile
			? GameOffsets::kSessionManagerLobbyId
			: MbtlOffsets::kSessionManagerLobbyId;
		const uintptr_t addr = host.RvaToAddress(rva);
		if (addr != 0)
		{
			uint32_t low = 0;
			uint32_t high = 0;
			if (!host.ReadValue(addr, low) || !host.ReadValue(addr + 4, high))
				return 0;

			const uint64_t id = Core::CombineSteamId(low, high);
			return Core::IsLobbySteamId(id) ? id : 0;
		}

		return game.profile != &kUni2Profile ? host.GetLobbyId() : 0;
	}

	bool GameMemory::ReadSessionDescription(const Core::AddonHost& host, const GameBinding& game, void* holder,
		SessionDescription& outDesc)
	{
		outDesc = {};
		if (holder == nullptr || game.profile == nullptr)
			return false;

		uintptr_t descAddr = 0;
		if (!host.ReadValue(reinterpret_cast<uintptr_t>(holder), descAddr) || descAddr == 0)
			return false;

		const DescriptionLayout& layout = game.profile->description;
		const bool readOk =
			host.ReadValue(descAddr + GameOffsets::kDescGgpo, outDesc.ggpoPath) &&
			host.ReadValue(descAddr + GameOffsets::kDescOfflineFlag, outDesc.offlineFlag) &&
			host.ReadValue(descAddr + GameOffsets::kDescLocalIndex, outDesc.localIndex) &&
			host.ReadValue(descAddr + layout.remoteSteamId, outDesc.remoteSteamId) &&
			host.ReadValue(descAddr + layout.spectatorCount, outDesc.spectatorCount);

		if (!readOk)
			return false;

		const int clampedCount = outDesc.spectatorCount < 0
			? 0
			: (outDesc.spectatorCount > Core::kMaxRoomSpectators ? Core::kMaxRoomSpectators : outDesc.spectatorCount);
		outDesc.validSpectatorIds = 0;
		for (int i = 0; i < clampedCount; ++i)
		{
			const uintptr_t entryAddr = descAddr + GameOffsets::kDescSpectatorArray +
				static_cast<uintptr_t>(i) * GameOffsets::kDescSpectatorStride;
			uint64_t specId = 0;
			if (!host.ReadValue(entryAddr + layout.spectatorSteamId, specId))
				continue;

			if (Core::IsIndividualSteamId(specId))
				outDesc.spectatorSteamIds[outDesc.validSpectatorIds++] = specId;
		}

		return true;
	}

	bool GameMemory::CopySessionDescription(const Core::AddonHost& host, const GameBinding& game, void* holder,
		uint8_t (&out)[Core::kMaxDescriptionBytes])
	{
		uintptr_t descAddr = 0;
		if (holder == nullptr || game.profile == nullptr ||
			!host.ReadValue(reinterpret_cast<uintptr_t>(holder), descAddr) || descAddr == 0)
		{
			return false;
		}

		return host.ReadMemory(out, descAddr, game.profile->description.bytes);
	}

	void* GameMemory::ReadGgpoSession(const Core::AddonHost& host, const GameBinding& game)
	{
		uintptr_t sessionPtr = 0;
		if (!host.ReadValue(game.ggpoSession, sessionPtr) || sessionPtr == 0)
			return nullptr;

		return reinterpret_cast<void*>(sessionPtr);
	}

	int GameMemory::ReadNetplayFrame(const Core::AddonHost& host, const GameBinding& game)
	{
		int32_t frame = 0;
		host.ReadValue(game.netplayFrame, frame);
		return frame;
	}

	void GameMemory::CountSavedFrame(const Core::AddonHost& host, const GameBinding& game)
	{
		uint32_t saved = 0;
		if (host.ReadValue(game.savedFrames, saved))
			host.WriteValue(game.savedFrames, saved + 1);
	}

	void GameMemory::OpenSoundRewind(const Core::AddonHost& host, const GameBinding& game, int simFrame)
	{
		// The tail of load_game_state (0x1c10c0 in 1.43) without the restore; sounds then match by this frame.
		host.WriteValue(game.netplaySimFrame, simFrame);
		host.WriteValue(game.soundRollbackActive, uint32_t{ 1 });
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
