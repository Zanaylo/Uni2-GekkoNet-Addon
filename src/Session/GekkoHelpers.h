#pragma once

#include "Infra/GgpoAbi.h"

#include <gekkonet.h>

#include <cstddef>
#include <cstdint>

namespace GekkoAddon::Session
{
	void FireGgpoEvent(const Infra::GgpoCallbacks& callbacks, int code, int v0 = 0, int v1 = 0, int v2 = 0);
	void DestroyGekkoSession(GekkoSession*& session, int disconnectActorHandle);

	void ReadNetworkStats(GekkoSession* session, int actorHandle, int32_t& outPingMs, int32_t& outKbpsSent);
	void ReadFrameAdvantage(GekkoSession* session, int32_t& outLocalBehind, int32_t& outRemoteBehind);

	uint32_t HashStateBytes(const uint8_t* data, uint32_t length);
	uint32_t NextSessionNonce();

	void CopyBoundedInputs(void* dst, size_t dstSize, const void* src, size_t srcLen);
	int ClampInputDelay(int delay);
}
