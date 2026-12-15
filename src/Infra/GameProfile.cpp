#include "Infra/GameProfile.h"

#include "Infra/GameOffsets.h"

#include <cstring>
#include <initializer_list>

namespace GekkoAddon::Infra
{
	const GameProfile kUni2Profile = {
		"uni2",
		"uni2_gekkonet",
		"uni2im",
		GgpoWire::LegacyP2P,
		false,
		GameOffsets::kPeer2PeerAllocationBytes,
		GameOffsets::kSpectatorBackendAllocationBytes,
		{
			GameOffsets::kDescRemoteSteamLow,
			GameOffsets::kDescSpectatorSteamLow,
			GameOffsets::kDescSpectatorCount
		}
	};

	// MBTL sends GGPO through ISteamNetworkingMessages channel 1 and never opens ISteamNetworking.
	const GameProfile kMbtlProfile = {
		"mbtl",
		"mbtl_gekkonet",
		"mbtlim",
		GgpoWire::NetworkingMessages,
		true,
		MbtlOffsets::kPeer2PeerAllocationBytes,
		MbtlOffsets::kSpectatorBackendAllocationBytes,
		{
			MbtlOffsets::kDescRemoteSteamId,
			MbtlOffsets::kDescSpectatorSteamId,
			MbtlOffsets::kDescSpectatorCount
		}
	};

	const GameProfile* FindGameProfile(const char* gameId)
	{
		if (gameId == nullptr)
			return nullptr;

		for (const GameProfile* profile : { &kUni2Profile, &kMbtlProfile })
		{
			if (std::strcmp(profile->id, gameId) == 0)
				return profile;
		}

		return nullptr;
	}
}
