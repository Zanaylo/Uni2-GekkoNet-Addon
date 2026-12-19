#pragma once

#include <cstddef>
#include <cstdint>

namespace GekkoAddon::Infra
{
	enum class GgpoWire : uint8_t
	{
		LegacyP2P = 0,
		NetworkingMessages
	};

	struct DescriptionLayout
	{
		uintptr_t remoteSteamId;
		uintptr_t spectatorSteamId;
		uintptr_t spectatorCount;
		size_t bytes;
	};

	struct GameProfile
	{
		const char* id;
		const char* lobbyGekkoKey;
		const char* lobbyModKey;
		const char* lobbyOwnerKey;
		GgpoWire ggpoWire;
		bool addPlayerTakesSteamId;
		size_t peer2PeerAllocationBytes;
		size_t spectatorAllocationBytes;
		DescriptionLayout description;
	};

	extern const GameProfile kUni2Profile;
	extern const GameProfile kMbtlProfile;

	const GameProfile* FindGameProfile(const char* gameId);
}
