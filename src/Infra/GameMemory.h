#pragma once

#include "Core/AddonHost.h"
#include "Core/Config.h"
#include "Infra/GameBinding.h"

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
		uint64_t spectatorSteamIds[Core::kMaxRoomSpectators] = {};
		int32_t validSpectatorIds = 0;

		bool IsOnlinePlayer() const
		{
			return ggpoPath == 1 && offlineFlag == 0 && (localIndex == 0 || localIndex == 1) && remoteSteamId != 0;
		}

		bool IsOnlineSpectator() const
		{
			return ggpoPath == 1 && offlineFlag == 0 && localIndex >= 2 && remoteSteamId != 0;
		}
	};

	struct FrameWaitClock
	{
		int64_t frequency = 0;
		int64_t startTicks = 0;
	};

	class GameMemory
	{
	public:
		static uint64_t ReadLobbyId(const Core::AddonHost& host, const GameBinding& game);
		static bool ReadSessionDescription(const Core::AddonHost& host, const GameBinding& game, void* holder,
			SessionDescription& outDesc);
		static bool CopySessionDescription(const Core::AddonHost& host, const GameBinding& game, void* holder,
			uint8_t (&out)[Core::kMaxDescriptionBytes]);
		static void* ReadGgpoSession(const Core::AddonHost& host, const GameBinding& game);
		static int ReadNetplayFrame(const Core::AddonHost& host, const GameBinding& game);
		static void CountSavedFrame(const Core::AddonHost& host, const GameBinding& game);
		static void OpenSoundRewind(const Core::AddonHost& host, const GameBinding& game, int simFrame);

		static bool ReadFrameWaitClock(const Core::AddonHost& host, FrameWaitClock& outClock);
		static void WriteFrameWaitStart(const Core::AddonHost& host, int64_t updatedTicks);
	};
}
