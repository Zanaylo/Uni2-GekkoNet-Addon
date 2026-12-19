#pragma once

#include <cstdint>

namespace GekkoAddon::Domain
{
	enum class SpectatorSyncAction : uint8_t
	{
		Wait = 0,
		Play,
		UseGameBackend,
		Abort
	};

	struct SpectatorSyncState
	{
		bool readyToPlay = false;
		bool hostAccepted = false;
		bool hostLeft = false;
		bool hostOnGgpo = false;
		uint32_t elapsedMs = 0;
	};

	class SpectatorSyncPolicy
	{
	public:
		// Stay well below UNI2's 900-frame (15 s) scene-15 sync timeout (0x4452CD), which sets
		// the fatal room-error byte [0x02157E99] = 1 and tears down the room.
		static constexpr uint32_t kAcceptTimeoutMs = 4000;
		static constexpr uint32_t kSyncTimeoutMs = 12000;

		static SpectatorSyncAction Next(const SpectatorSyncState& state);
	};
}
