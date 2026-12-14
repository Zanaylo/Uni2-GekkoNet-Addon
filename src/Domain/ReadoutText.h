#pragma once

#include <cstddef>

namespace GekkoAddon::Domain::ReadoutText
{
	bool Format(char* out, size_t size, int inputDelay, int rollbackFrames, int runaheadFrames = 0);
}
