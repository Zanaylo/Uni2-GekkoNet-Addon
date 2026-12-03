#pragma once

#include "Core/AddonHost.h"
#include "Infra/GameOffsets.h"

#include <cstdint>

namespace GekkoAddon::Ui
{
	struct DrawnLobbySlot
	{
		float iconX = 0.0f;
		float iconY = 0.0f;
		uint64_t steamId = 0;
		uint32_t frame = 0;
	};

	class LobbySlotTracker
	{
	public:
		static constexpr float kIconOffsetX = 76.0f;
		static constexpr float kRowBaseY = 120.0f;
		static constexpr float kRowStepY = 60.0f;

		bool Install(const Core::AddonHost& host);
		void Shutdown();

		uint32_t AdvanceRenderFrame();
		void Snapshot(DrawnLobbySlot (&outSlots)[Infra::GameOffsets::kLobbySlotCount]) const;
	};
}
