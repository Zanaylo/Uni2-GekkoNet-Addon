#include "Infra/Clock.h"

#include <Windows.h>

namespace GekkoAddon::Infra::Clock
{
	uint32_t NowMs()
	{
		static const int64_t frequency = []
		{
			LARGE_INTEGER value = {};
			QueryPerformanceFrequency(&value);
			return value.QuadPart;
		}();

		LARGE_INTEGER now = {};
		QueryPerformanceCounter(&now);
		return static_cast<uint32_t>(now.QuadPart * 1000 / frequency);
	}
}
