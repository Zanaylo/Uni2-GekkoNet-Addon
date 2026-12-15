#pragma once

#include "Infra/GgpoAbi.h"

#include <cstdint>

namespace GekkoAddon::Infra
{
	GgpoPlayer ToGgpoPlayer(const MbtlGgpoPlayer& player, const uint64_t* steamId);
	MbtlGgpoPlayer ToMbtlPlayer(const GgpoPlayer& player);
	uint64_t SteamIdOf(const GgpoPlayer& player);

	int AddPlayerToSession(void* session, const GgpoPlayer& player, bool takesSteamId, int* handle);
}
