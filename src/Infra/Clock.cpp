#include "Infra/Clock.h"

#include <Windows.h>

namespace GekkoAddon::Infra::Clock
{
	namespace
	{
		int64_t Frequency()
		{
			static const int64_t frequency = []
			{
				LARGE_INTEGER value = {};
				QueryPerformanceFrequency(&value);
				return value.QuadPart;
			}();

			return frequency;
		}

		int64_t Ticks()
		{
			LARGE_INTEGER now = {};
			QueryPerformanceCounter(&now);
			return now.QuadPart;
		}
	}

	uint32_t NowMs()
	{
		return static_cast<uint32_t>(Ticks() * 1000 / Frequency());
	}

	int64_t NowUs()
	{
		return TicksToMicros(Ticks(), Frequency());
	}
}
