#include "Domain/ReadoutText.h"

#include <cstdio>

namespace GekkoAddon::Domain::ReadoutText
{
	bool Format(char* out, size_t size, int inputDelay, int rollbackFrames, int runaheadFrames, int pingMs)
	{
		if (out == nullptr || size == 0)
			return false;

		char ping[16] = {};
		if (pingMs > 0)
			snprintf(ping, sizeof(ping), "  %dms", pingMs);

		const int written = runaheadFrames > 0
			? snprintf(out, size, "GEKKONET  %dF (RA %d)  RB %d%s", inputDelay, runaheadFrames, rollbackFrames, ping)
			: snprintf(out, size, "GEKKONET  %dF  RB %d%s", inputDelay, rollbackFrames, ping);
		return written > 0 && static_cast<size_t>(written) < size;
	}

	bool FormatSpectatorHeader(char* out, size_t size, int pingMs)
	{
		if (out == nullptr || size == 0)
			return false;

		const int written = pingMs > 0
			? snprintf(out, size, "GEKKONET  %dms", pingMs)
			: snprintf(out, size, "GEKKONET");
		return written > 0 && static_cast<size_t>(written) < size;
	}

	bool FormatSpectatorSide(char* out, size_t size, int delay, int runahead)
	{
		if (out == nullptr || size == 0 || delay < 0)
			return false;

		const int written = runahead >= 0
			? snprintf(out, size, "%dF (RA %d)", delay, runahead)
			: snprintf(out, size, "%dF", delay);
		return written > 0 && static_cast<size_t>(written) < size;
	}
}
