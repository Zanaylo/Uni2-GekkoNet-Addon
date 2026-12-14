#include "Domain/ReadoutText.h"

#include <cstdio>

namespace GekkoAddon::Domain::ReadoutText
{
	bool Format(char* out, size_t size, int inputDelay, int rollbackFrames, int runaheadFrames)
	{
		if (out == nullptr || size == 0)
			return false;

		const int written = runaheadFrames > 0
			? snprintf(out, size, "GEKKONET  %dF (RA %d)  RB %d", inputDelay, runaheadFrames, rollbackFrames)
			: snprintf(out, size, "GEKKONET  %dF  RB %d", inputDelay, rollbackFrames);
		return written > 0 && static_cast<size_t>(written) < size;
	}
}
