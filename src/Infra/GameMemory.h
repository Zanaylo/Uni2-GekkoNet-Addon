#pragma once

#include "Core/AddonHost.h"
#include "Core/Config.h"

#include <cstdint>

namespace GekkoAddon::Infra
{
	struct SessionDescription
	{
		uint32_t ggpoPath = 0;
		uint8_t offlineFlag = 1;
		int32_t localIndex = -1;
		uint64_t remoteSteamId = 0;
		int32_t spectatorCount = 0;
		uintptr_t descriptorAddress = 0;
	};

	struct FrameWaitClock
	{
		int64_t frequency = 0;
		int64_t startTicks = 0;
	};

	class GameMemory
	{
	public:
		static uint64_t ReadLobbyId(const Core::AddonHost& host);
		static bool ReadOnlineFlag(const Core::AddonHost& host);
		static bool ReadLobbySlotSteamId(const Core::AddonHost& host, int entryIndex, uint64_t& outSteamId);

		static bool ReadSessionDescription(const Core::AddonHost& host, void* holder, SessionDescription& outDesc);
		static bool ReadSpectatorSteamId(
			const Core::AddonHost& host,
			uintptr_t descriptorAddress,
			int index,
			uint64_t& outSteamId);

		static bool ReadFrameWaitClock(const Core::AddonHost& host, FrameWaitClock& outClock);
		static void WriteFrameWaitStart(const Core::AddonHost& host, int64_t updatedTicks);
		static void TriggerTimeSyncStall(const Core::AddonHost& host);
	};
}
