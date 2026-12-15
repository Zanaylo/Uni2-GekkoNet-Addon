#include "Infra/GgpoPlayers.h"

#include "Core/SteamId.h"

#include <cstring>

namespace GekkoAddon::Infra
{
	GgpoPlayer ToGgpoPlayer(const MbtlGgpoPlayer& player, const uint64_t* steamId)
	{
		GgpoPlayer out = {};
		out.size = static_cast<int32_t>(sizeof(out));
		out.type = player.type;
		out.playerNum = player.playerNum;
		std::memcpy(out.ipAddress, player.ipAddress, sizeof(out.ipAddress));
		out.port = player.port;

		if (steamId == nullptr)
			return out;

		out.steamLow = static_cast<uint32_t>(*steamId);
		out.steamHigh = static_cast<uint32_t>(*steamId >> 32);
		return out;
	}

	MbtlGgpoPlayer ToMbtlPlayer(const GgpoPlayer& player)
	{
		MbtlGgpoPlayer out = {};
		out.size = static_cast<int32_t>(sizeof(out));
		out.type = player.type;
		out.playerNum = player.playerNum;
		std::memcpy(out.ipAddress, player.ipAddress, sizeof(out.ipAddress));
		out.port = player.port;
		return out;
	}

	uint64_t SteamIdOf(const GgpoPlayer& player)
	{
		return Core::CombineSteamId(player.steamLow, player.steamHigh);
	}

	int AddPlayerToSession(void* session, const GgpoPlayer& player, bool takesSteamId, int* handle)
	{
		if (!takesSteamId)
		{
			const auto* const vtable = *static_cast<const GgpoSessionVTable* const*>(session);
			return vtable->addPlayer(session, nullptr, &player, handle);
		}

		const MbtlGgpoPlayer mbtlPlayer = ToMbtlPlayer(player);
		const uint64_t steamId = SteamIdOf(player);
		const auto* const vtable = *static_cast<const GgpoSessionVTableWithSteamId* const*>(session);
		return vtable->addPlayer(session, nullptr, &mbtlPlayer, handle, &steamId);
	}
}
