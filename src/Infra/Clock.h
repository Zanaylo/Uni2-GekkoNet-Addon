#pragma once

#include <cstdint>

namespace GekkoAddon::Infra::Clock
{
	uint32_t NowMs();
	int64_t NowUs();

	// ticks * 1000000 overflows 64 bits once a PC has been on for 10.7 days (10 MHz counter) and the session clock stops.
	constexpr int64_t TicksToMicros(int64_t ticks, int64_t frequency)
	{
		constexpr int64_t kMicrosPerSecond = 1000000;
		return ticks / frequency * kMicrosPerSecond + ticks % frequency * kMicrosPerSecond / frequency;
	}
}
