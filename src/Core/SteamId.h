#pragma once

#include <cstdint>

namespace GekkoAddon::Core
{
	inline uint64_t CombineSteamId(uint32_t low, uint32_t high)
	{
		return (static_cast<uint64_t>(high) << 32) | static_cast<uint64_t>(low);
	}

	inline bool IsLobbySteamId(uint64_t id)
	{
		return ((id >> 56) & 0xffu) == 1u && ((id >> 52) & 0x0fu) == 8u;
	}

	inline bool IsIndividualSteamId(uint64_t id)
	{
		return (id >> 32) == 0x01100001u && (id & 0xffffffffu) != 0u;
	}
}
