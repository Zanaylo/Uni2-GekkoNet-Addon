#include "Session/GekkoHelpers.h"

#include "Core/Config.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace
{
	constexpr float kAveragePingFloor = 0.5f;
}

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
		outPingMs = net.avg_ping > kAveragePingFloor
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

	void RecordConfirmedInputs(GekkoSession* session, Core::InputHistory& history)
	{
		if (session == nullptr || !history.IsAllocated())
			return;

		const int confirmed = gekko_confirmed_frame(session);
		uint8_t inputs[Core::kTotalInputBytes] = {};
		for (int frame = history.MaxRecordedFrame() + 1; frame <= confirmed; ++frame)
		{
			if (!gekko_confirmed_inputs(session, frame, inputs))
				return;

			history.Record(frame, inputs, sizeof(inputs));
		}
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
}
