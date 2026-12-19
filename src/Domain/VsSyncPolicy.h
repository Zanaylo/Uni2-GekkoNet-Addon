#pragma once

#include <cstdint>

namespace GekkoAddon::Domain
{
	enum class VsSyncAction : uint8_t
	{
		None = 0,
		EnterRoomBarrier,
		BuildRoomSession,
		PollRoomSession,
		BuildRankedSession,
		PollRankedSession
	};

	struct VsSyncSnapshot
	{
		bool enabled = false;
		int32_t sceneId = 0;
		bool onlineMatch = false;
		bool replay = false;
		int32_t initFlag = 0;
		int32_t battleStartState = 0;
		int32_t matchKind = 0;
		int32_t localSide = -1;
		int32_t roomTask = 0;
		int32_t roomTaskStarting = 0x16;
		int32_t roomTaskBattle = 0x18;
		int32_t roomSessionStep = 0;
		int32_t rankedSessionStep = 0;
	};

	namespace VsSyncPolicy
	{
		constexpr int32_t kSceneBattleStart = 0x0f;
		constexpr int32_t kStateVsScreen = 2;
		constexpr int32_t kStateFadeBegin = 3;
		constexpr int32_t kStateSync = 6;
		constexpr int32_t kMatchKindRank = 1;
		constexpr int32_t kMatchKindRoom = 2;
		constexpr int32_t kRoomTaskStarting = 0x16;
		constexpr int32_t kRoomTaskBattle = 0x18;

		inline VsSyncAction Evaluate(const VsSyncSnapshot& s)
		{
			if (!s.enabled || !s.onlineMatch || s.sceneId != kSceneBattleStart || s.initFlag != 0)
				return VsSyncAction::None;

			if (s.battleStartState < kStateVsScreen || s.battleStartState >= kStateSync)
				return VsSyncAction::None;

			if (s.matchKind == kMatchKindRoom)
			{
				if (s.replay)
					return VsSyncAction::None;

				if (s.roomTask == s.roomTaskStarting)
					return VsSyncAction::EnterRoomBarrier;

				if (s.roomTask != s.roomTaskBattle)
					return VsSyncAction::None;

				if (s.roomSessionStep == 1)
					return VsSyncAction::BuildRoomSession;

				if (s.roomSessionStep == 2 || s.roomSessionStep == 3)
					return VsSyncAction::PollRoomSession;

				return VsSyncAction::None;
			}

			if (s.matchKind == kMatchKindRank)
			{
				// Ranked has no room barrier, so wait until both peers finish the VS screen (fade-out) to stay safe against vanilla peers.
				if (s.localSide < 0 || s.battleStartState < kStateFadeBegin)
					return VsSyncAction::None;

				if (s.rankedSessionStep == 1)
					return VsSyncAction::BuildRankedSession;

				if (s.rankedSessionStep == 2 || s.rankedSessionStep == 3)
					return VsSyncAction::PollRankedSession;
			}

			return VsSyncAction::None;
		}
	}
}
