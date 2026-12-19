#pragma once

#include <cstddef>

namespace GekkoAddon::Domain::ReadoutText
{
	bool Format(char* out, size_t size, int inputDelay, int rollbackFrames, int runaheadFrames = 0, int pingMs = 0);
	bool FormatSpectatorHeader(char* out, size_t size, int pingMs = 0);
	bool FormatSpectatorSide(char* out, size_t size, int delay, int runahead);
}
