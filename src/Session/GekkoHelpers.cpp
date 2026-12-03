#include "Session/GekkoHelpers.h"

#include "Core/Config.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <random>

namespace GekkoAddon::Session
{
	void FireGgpoEvent(const Infra::GgpoCallbacks& callbacks, int code, int v0, int v1, int v2)
	{
		if (callbacks.onEvent == nullptr)
			return;

		Infra::GgpoEvent ev = {};
		ev.code = code;
		ev.values[0] = v0;
		ev.values[1] = v1;
		ev.values[2] = v2;
		callbacks.onEvent(&ev);
	}

	void DestroyGekkoSession(GekkoSession*& session, int disconnectActorHandle)
	{
		if (session == nullptr)
			return;

		try
		{
			if (disconnectActorHandle >= 0)
				gekko_disconnect_actor(session, disconnectActorHandle);

			gekko_destroy(&session);
		}
		catch (...)
		{
		}

		session = nullptr;
	}

	void ReadNetworkStats(GekkoSession* session, int actorHandle, int32_t& outPingMs, int32_t& outKbpsSent)
	{
		outPingMs = 0;
		outKbpsSent = 0;

		if (session == nullptr || actorHandle < 0)
			return;

		GekkoNetworkStats net = {};
		gekko_network_stats(session, actorHandle, &net);
		outPingMs = net.avg_ping > 0.5f
			? static_cast<int32_t>(std::lround(net.avg_ping))
			: static_cast<int32_t>(net.last_ping);
		outKbpsSent = static_cast<int32_t>(std::lround(net.kb_sent));
	}

	void ReadFrameAdvantage(GekkoSession* session, int32_t& outLocalBehind, int32_t& outRemoteBehind)
	{
		outLocalBehind = 0;
		outRemoteBehind = 0;

		if (session == nullptr)
			return;

		const float ahead = gekko_frames_ahead(session);
		outLocalBehind = ahead < 0.0f ? static_cast<int32_t>(std::lround(-ahead)) : 0;
		outRemoteBehind = ahead > 0.0f ? static_cast<int32_t>(std::lround(ahead)) : 0;
	}

	uint32_t HashStateBytes(const uint8_t* data, uint32_t length)
	{
		uint32_t hash = 2166136261u;
		uint32_t i = 0;

		for (; i + 4 <= length; i += 4)
		{
			uint32_t word = 0;
			memcpy(&word, data + i, sizeof(word));
			hash ^= word;
			hash *= 16777619u;
			hash = (hash << 13) | (hash >> 19);
		}

		for (; i < length; ++i)
		{
			hash ^= data[i];
			hash *= 16777619u;
		}

		return hash;
	}

	uint32_t NextSessionNonce()
	{
		std::random_device rd;
		const uint32_t value = rd();
		return value != 0 ? value : 1u;
	}

	void CopyBoundedInputs(void* dst, size_t dstSize, const void* src, size_t srcLen)
	{
		if (dst == nullptr || dstSize == 0)
			return;

		memset(dst, 0, dstSize);
		if (src == nullptr || srcLen == 0)
			return;

		const size_t copyBytes = (std::min)(dstSize, (std::min)(srcLen, Core::kTotalInputBytes));
		memcpy(dst, src, copyBytes);
	}

	int ClampInputDelay(int delay)
	{
		return (std::max)(0, (std::min)(delay, 10));
	}
}
