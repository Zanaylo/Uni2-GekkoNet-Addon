#include "Domain/SpectatorStream.h"

#include <algorithm>
#include <climits>
#include <cstring>

namespace
{
	constexpr uint16_t kUnknownTuningNibble = 0xFu;

	uint16_t PackTuningNibble(int8_t value)
	{
		return (value >= 0 && value <= 14) ? static_cast<uint16_t>(value) : kUnknownTuningNibble;
	}

	int8_t UnpackTuningNibble(uint16_t nibble)
	{
		return nibble < kUnknownTuningNibble ? static_cast<int8_t>(nibble) : static_cast<int8_t>(-1);
	}

	void DeltaEncode(const uint8_t* src, size_t bytes, size_t stride, std::vector<uint8_t>& out)
	{
		out.resize(bytes);
		for (size_t i = 0; i < bytes; ++i)
			out[i] = i < stride ? src[i] : static_cast<uint8_t>(src[i] ^ src[i - stride]);
	}

	void DeltaDecode(const uint8_t* src, size_t bytes, size_t stride, std::vector<uint8_t>& out)
	{
		out.resize(bytes);
		for (size_t i = 0; i < bytes; ++i)
			out[i] = i < stride ? src[i] : static_cast<uint8_t>(src[i] ^ out[i - stride]);
	}

	void RleEncode(const uint8_t* src, size_t bytes, std::vector<uint8_t>& out)
	{
		out.clear();
		out.reserve(bytes);
		size_t i = 0;
		while (i < bytes)
		{
			uint8_t run = 1;
			while (run < 255 && i + 1 < bytes && src[i] == src[i + 1])
			{
				++i;
				++run;
			}
			out.push_back(run);
			out.push_back(src[i]);
			++i;
		}
	}

	bool RleDecode(const uint8_t* src, size_t bytes, size_t expectedBytes, std::vector<uint8_t>& out)
	{
		if ((bytes % 2) != 0)
			return false;

		out.clear();
		out.reserve(expectedBytes);
		for (size_t i = 0; i + 1 < bytes; i += 2)
		{
			const uint8_t run = src[i];
			const uint8_t val = src[i + 1];
			if (run == 0 || out.size() + run > expectedBytes)
				return false;
			out.insert(out.end(), run, val);
		}
		return out.size() == expectedBytes;
	}
}

namespace GekkoAddon::Domain
{
	SpectatorHeader SpectatorCodec::MakeControl(SpectatorPacketKind kind, uint64_t senderSteamId, int frame)
	{
		SpectatorHeader h = {};
		h.magic = kMagic;
		h.version = kVersion;
		h.kind = static_cast<uint8_t>(kind);
		h.senderSteamId = senderSteamId;
		h.startFrame = frame;
		return h;
	}

	SpectatorHeader SpectatorCodec::MakePeerTuning(uint64_t senderSteamId, int8_t delay, int8_t runahead)
	{
		SpectatorHeader h = MakeControl(SpectatorPacketKind::PeerTuning, senderSteamId, 0);
		h.flags = kSpectatorFlagHasTuning;
		h.frameCount = static_cast<uint16_t>(PackTuningNibble(delay) | (PackTuningNibble(runahead) << 4));
		return h;
	}

	bool SpectatorCodec::ParsePeerTuning(const void* data, size_t size, uint64_t& outSender,
		int8_t& outDelay, int8_t& outRunahead)
	{
		SpectatorHeader h = {};
		if (!ParseHeader(data, size, h) ||
			h.kind != static_cast<uint8_t>(SpectatorPacketKind::PeerTuning) ||
			(h.flags & kSpectatorFlagHasTuning) == 0)
		{
			return false;
		}

		const int8_t delay = UnpackTuningNibble(h.frameCount & 0xFu);
		if (delay < 0)
			return false;

		outSender = h.senderSteamId;
		outDelay = delay;
		outRunahead = UnpackTuningNibble((h.frameCount >> 4) & 0xFu);
		return true;
	}

	uint16_t SpectatorCodec::PackMatchTuning(const SpectatorMatchTuning& tuning)
	{
		return static_cast<uint16_t>(
			PackTuningNibble(tuning.p1Delay) |
			(PackTuningNibble(tuning.p1Runahead) << 4) |
			(PackTuningNibble(tuning.p2Delay) << 8) |
			(PackTuningNibble(tuning.p2Runahead) << 12));
	}

	SpectatorMatchTuning SpectatorCodec::UnpackMatchTuning(uint16_t packed)
	{
		SpectatorMatchTuning tuning;
		tuning.p1Delay = UnpackTuningNibble(packed & 0xFu);
		tuning.p1Runahead = UnpackTuningNibble((packed >> 4) & 0xFu);
		tuning.p2Delay = UnpackTuningNibble((packed >> 8) & 0xFu);
		tuning.p2Runahead = UnpackTuningNibble((packed >> 12) & 0xFu);
		return tuning;
	}

	bool SpectatorCodec::ParseHeader(const void* data, size_t size, SpectatorHeader& outHeader)
	{
		if (data == nullptr || size < sizeof(SpectatorHeader))
			return false;

		memcpy(&outHeader, data, sizeof(SpectatorHeader));
		return outHeader.magic == kMagic && outHeader.version == kVersion;
	}

	bool SpectatorCodec::EncodeBatch(uint64_t senderSteamId, int startFrame, const Core::InputHistory& history,
		int maxConfirmedFrame, int maxFrames, std::vector<uint8_t>& outPacket, int& outEncodedFrames)
	{
		outPacket.clear();
		outEncodedFrames = 0;
		if (startFrame < 0 || startFrame > maxConfirmedFrame || maxFrames <= 0)
			return false;

		const int cap = (std::min)({ maxFrames, kMaxBatchFrames, maxConfirmedFrame - startFrame + 1 });
		std::vector<uint8_t> raw;
		raw.reserve(static_cast<size_t>(cap) * Core::kTotalInputBytes);

		int count = 0;
		uint8_t frameBytes[Core::kTotalInputBytes] = {};
		for (int i = 0; i < cap; ++i)
		{
			if (!history.Read(startFrame + i, maxConfirmedFrame, frameBytes))
				break;

			raw.insert(raw.end(), frameBytes, frameBytes + Core::kTotalInputBytes);
			++count;
		}

		if (count == 0)
			return false;

		std::vector<uint8_t> delta;
		std::vector<uint8_t> compressed;
		DeltaEncode(raw.data(), raw.size(), Core::kTotalInputBytes, delta);
		RleEncode(delta.data(), delta.size(), compressed);

		// Shrink frame count if compressed payload exceeds the datagram cap.
		while (count > 1 && sizeof(SpectatorHeader) + (std::min)(compressed.size(), raw.size()) > kMaxEncodedPacketBytes)
		{
			count /= 2;
			raw.resize(static_cast<size_t>(count) * Core::kTotalInputBytes);
			DeltaEncode(raw.data(), raw.size(), Core::kTotalInputBytes, delta);
			RleEncode(delta.data(), delta.size(), compressed);
		}

		const bool useCompressed = compressed.size() < raw.size();
		const std::vector<uint8_t>& payload = useCompressed ? compressed : raw;
		if (sizeof(SpectatorHeader) + payload.size() > kMaxEncodedPacketBytes)
			return false;

		SpectatorHeader header = MakeControl(SpectatorPacketKind::InputBatch, senderSteamId, startFrame);
		header.flags = useCompressed ? kSpectatorFlagCompressed : 0;
		header.frameCount = static_cast<uint16_t>(count);
		header.payloadBytes = static_cast<uint16_t>(payload.size());

		outPacket.resize(sizeof(SpectatorHeader) + payload.size());
		memcpy(outPacket.data(), &header, sizeof(SpectatorHeader));
		memcpy(outPacket.data() + sizeof(SpectatorHeader), payload.data(), payload.size());
		outEncodedFrames = count;
		return true;
	}

	bool SpectatorCodec::DecodeBatch(const void* data, size_t size, SpectatorHeader& outHeader,
		std::vector<uint8_t>& outRawInputs)
	{
		outRawInputs.clear();
		if (!ParseHeader(data, size, outHeader))
			return false;

		if (outHeader.kind != static_cast<uint8_t>(SpectatorPacketKind::InputBatch))
			return false;

		if (outHeader.frameCount == 0 || outHeader.frameCount > kMaxBatchFrames || outHeader.startFrame < 0 ||
			outHeader.startFrame > INT_MAX - static_cast<int>(outHeader.frameCount))
		{
			return false;
		}

		if (size < sizeof(SpectatorHeader) + outHeader.payloadBytes)
			return false;

		const auto* payload = static_cast<const uint8_t*>(data) + sizeof(SpectatorHeader);
		const size_t expectedRaw = static_cast<size_t>(outHeader.frameCount) * Core::kTotalInputBytes;

		if ((outHeader.flags & kSpectatorFlagCompressed) == 0)
		{
			if (outHeader.payloadBytes != expectedRaw)
				return false;

			outRawInputs.assign(payload, payload + expectedRaw);
			return true;
		}

		std::vector<uint8_t> delta;
		if (!RleDecode(payload, outHeader.payloadBytes, expectedRaw, delta))
			return false;

		DeltaDecode(delta.data(), delta.size(), Core::kTotalInputBytes, outRawInputs);
		return outRawInputs.size() == expectedRaw;
	}

	void SpectatorHostStream::Reset(uint64_t localSteamId)
	{
		m_localSteamId = localSteamId;
		m_matchTuning = {};
		m_viewers.clear();
		m_bytesSent = 0;
	}

	void SpectatorHostStream::SetMatchTuning(const SpectatorMatchTuning& tuning)
	{
		if (m_matchTuning == tuning)
			return;

		m_matchTuning = tuning;
		for (Viewer& v : m_viewers)
			v.tuningDirty = true;
	}

	SpectatorHeader SpectatorHostStream::MakeJoinAccept(int confirmedFrame) const
	{
		SpectatorHeader accept = SpectatorCodec::MakeControl(
			SpectatorPacketKind::JoinAccept, m_localSteamId, confirmedFrame);
		if (m_matchTuning.HasAny())
		{
			accept.flags = kSpectatorFlagHasTuning;
			accept.frameCount = SpectatorCodec::PackMatchTuning(m_matchTuning);
			accept.payloadBytes = m_matchTuning.pingMs;
		}
		return accept;
	}

	SpectatorHostStream::Viewer* SpectatorHostStream::Find(uint64_t steamId)
	{
		for (Viewer& v : m_viewers)
		{
			if (v.steamId == steamId)
				return &v;
		}
		return nullptr;
	}

	void SpectatorHostStream::AddViewer(uint64_t steamId, uint32_t nowMs)
	{
		if (steamId == 0 || Find(steamId) != nullptr)
			return;

		if (static_cast<int>(m_viewers.size()) >= kMaxViewers)
			return;

		Viewer v;
		v.steamId = steamId;
		v.lastProgressMs = nowMs;
		v.lastRewindMs = nowMs;
		m_viewers.push_back(v);
	}

	void SpectatorHostStream::RemoveViewer(uint64_t steamId)
	{
		m_viewers.erase(std::remove_if(m_viewers.begin(), m_viewers.end(),
			[steamId](const Viewer& v) { return v.steamId == steamId; }), m_viewers.end());
	}

	std::vector<uint64_t> SpectatorHostStream::ViewerIds() const
	{
		std::vector<uint64_t> ids;
		ids.reserve(m_viewers.size());
		for (const Viewer& v : m_viewers)
			ids.push_back(v.steamId);
		return ids;
	}

	bool SpectatorHostStream::OnPacket(const void* data, size_t size, uint64_t fromSteamId, uint32_t nowMs,
		int confirmedFrame, std::vector<OutPacket>& outReplies)
	{
		SpectatorHeader h = {};
		if (!SpectatorCodec::ParseHeader(data, size, h) || fromSteamId == 0 ||
			(h.senderSteamId != 0 && h.senderSteamId != fromSteamId))
			return false;

		const auto kind = static_cast<SpectatorPacketKind>(h.kind);
		if (kind == SpectatorPacketKind::JoinRequest)
		{
			AddViewer(fromSteamId, nowMs);
			Viewer* const viewer = Find(fromSteamId);
			if (viewer == nullptr)
				return true;

			if (viewer->acceptSent && nowMs - viewer->lastAcceptMs < kJoinAcceptCooldownMs)
				return true;

			viewer->acceptSent = true;
			viewer->tuningDirty = false;
			viewer->lastAcceptMs = nowMs;

			const SpectatorHeader accept = MakeJoinAccept(confirmedFrame);
			OutPacket reply;
			reply.targetSteamId = fromSteamId;
			reply.bytes.resize(sizeof(accept));
			memcpy(reply.bytes.data(), &accept, sizeof(accept));
			outReplies.push_back(std::move(reply));
			return true;
		}

		if (kind == SpectatorPacketKind::Leave)
		{
			RemoveViewer(fromSteamId);
			return true;
		}

		if (kind == SpectatorPacketKind::Ack)
		{
			Viewer* const v = Find(fromSteamId);
			if (v == nullptr)
				return true;

			if (h.startFrame < -1)
				return true;

			const int clampedAck = confirmedFrame >= 0
				? (std::min)(h.startFrame, confirmedFrame)
				: (std::min)(h.startFrame, -1);
			if (clampedAck > v->ackedFrame || (confirmedFrame >= 0 && clampedAck >= confirmedFrame))
				v->lastProgressMs = nowMs;

			v->ackedFrame = (std::max)(v->ackedFrame, clampedAck);
			return true;
		}

		return false;
	}

	void SpectatorHostStream::RewindIfStalled(Viewer& viewer, uint32_t nowMs)
	{
		if (viewer.sentThrough <= viewer.ackedFrame || nowMs - viewer.lastProgressMs < kRewindTimeoutMs ||
			nowMs - viewer.lastRewindMs < kRewindTimeoutMs)
		{
			return;
		}

		viewer.sentThrough = viewer.ackedFrame;
		viewer.lastRewindMs = nowMs;
	}

	void SpectatorHostStream::Pump(const Core::InputHistory& history, int confirmedFrame, uint32_t nowMs,
		std::vector<OutPacket>& outPackets)
	{
		if (confirmedFrame < 0 || m_viewers.empty())
			return;

		m_viewers.erase(std::remove_if(m_viewers.begin(), m_viewers.end(),
			[nowMs](const Viewer& v) { return nowMs - v.lastProgressMs >= kDropTimeoutMs; }), m_viewers.end());

		for (Viewer& v : m_viewers)
		{
			RewindIfStalled(v, nowMs);

			if (v.tuningDirty && m_matchTuning.HasAny())
			{
				const SpectatorHeader accept = MakeJoinAccept(confirmedFrame);
				OutPacket pkt;
				pkt.targetSteamId = v.steamId;
				pkt.bytes.resize(sizeof(accept));
				memcpy(pkt.bytes.data(), &accept, sizeof(accept));
				m_bytesSent += pkt.bytes.size();
				v.tuningDirty = false;
				outPackets.push_back(std::move(pkt));
			}

			const bool catchingUp = (confirmedFrame - v.ackedFrame) > SpectatorCodec::kMaxBatchFrames;
			const uint32_t interval = catchingUp ? kCatchUpIntervalMs : kLiveIntervalMs;
			if (v.lastSendMs != 0 && nowMs - v.lastSendMs < interval)
				continue;

			const int windowEnd = (std::min)(confirmedFrame, v.ackedFrame + kMaxWindowFrames);
			// Sending each live frame once froze a viewer for the whole rewind timeout on one lost packet
			// (seen at 240 ms ping with 2-9% loss), so a live batch repeats everything not acknowledged yet.
			const int startFrame = (catchingUp ? v.sentThrough : v.ackedFrame) + 1;
			if (startFrame > windowEnd)
			{
				// Keep viewers alive while confirmedFrame pauses on post-match/rematch screens.
				if (v.lastSendMs != 0 && nowMs - v.lastSendMs >= kKeepaliveIntervalMs)
				{
					const SpectatorHeader keepalive = MakeJoinAccept(confirmedFrame);
					OutPacket pkt;
					pkt.targetSteamId = v.steamId;
					pkt.bytes.resize(sizeof(keepalive));
					memcpy(pkt.bytes.data(), &keepalive, sizeof(keepalive));
					m_bytesSent += pkt.bytes.size();
					v.lastSendMs = nowMs;
					v.tuningDirty = false;
					outPackets.push_back(std::move(pkt));
				}
				continue;
			}

			const int batches = catchingUp ? 2 : 1;
			int cursor = startFrame;
			for (int b = 0; b < batches && cursor <= windowEnd; ++b)
			{
				OutPacket pkt;
				pkt.targetSteamId = v.steamId;
				int encoded = 0;
				if (!SpectatorCodec::EncodeBatch(m_localSteamId, cursor, history, confirmedFrame,
					windowEnd - cursor + 1, pkt.bytes, encoded))
				{
					break;
				}

				m_bytesSent += pkt.bytes.size();
				v.sentThrough = cursor + encoded - 1;
				cursor += encoded;
				v.lastSendMs = nowMs;
				outPackets.push_back(std::move(pkt));
			}
		}
	}

	void SpectatorViewerBuffer::Reset(uint64_t localSteamId)
	{
		m_localSteamId = localSteamId;
		m_history.Allocate();
		m_matchTuning = {};
		m_contiguous = -1;
		m_playFrame = 0;
		m_hostConfirmed = -1;
		m_accepted = false;
		m_hostLeft = false;
		m_playing = false;
		m_catchingUp = false;
		m_lastAckMs = 0;
		m_lastAckedContiguous = -2;
	}

	bool SpectatorViewerBuffer::OnPacket(const void* data, size_t size, uint64_t fromSteamId)
	{
		SpectatorHeader h = {};
		if (!SpectatorCodec::ParseHeader(data, size, h) || fromSteamId == 0 ||
			(h.senderSteamId != 0 && h.senderSteamId != fromSteamId))
			return false;

		const auto kind = static_cast<SpectatorPacketKind>(h.kind);
		if (kind == SpectatorPacketKind::JoinAccept)
		{
			m_accepted = true;
			m_hostConfirmed = (std::max)(m_hostConfirmed, h.startFrame);
			if ((h.flags & kSpectatorFlagHasTuning) != 0)
			{
				m_matchTuning = SpectatorCodec::UnpackMatchTuning(h.frameCount);
				m_matchTuning.pingMs = h.payloadBytes;
			}
			return true;
		}

		if (kind == SpectatorPacketKind::Leave)
		{
			m_hostLeft = true;
			return true;
		}

		if (kind == SpectatorPacketKind::InputBatch)
		{
			std::vector<uint8_t> raw;
			if (!SpectatorCodec::DecodeBatch(data, size, h, raw))
				return false;

			constexpr int kMaxUnplayedLead = Core::InputHistory::kSlotCount - 256;
			if (h.startFrame > m_playFrame + kMaxUnplayedLead)
				return false;

			m_accepted = true;
			const int endFrame = h.startFrame + static_cast<int>(h.frameCount);
			if (endFrame <= m_playFrame)
				return true;

			for (uint16_t i = 0; i < h.frameCount; ++i)
			{
				const int frame = h.startFrame + static_cast<int>(i);
				if (frame < m_playFrame)
					continue;
				m_history.Record(frame, raw.data() + static_cast<size_t>(i) * Core::kTotalInputBytes,
					Core::kTotalInputBytes);
			}
			AdvanceContiguous();
			return true;
		}

		return false;
	}

	void SpectatorViewerBuffer::AdvanceContiguous()
	{
		uint8_t dummy[Core::kTotalInputBytes] = {};
		const int maxRecorded = m_history.MaxRecordedFrame();
		while (m_contiguous + 1 <= maxRecorded && m_history.Read(m_contiguous + 1, maxRecorded, dummy))
			++m_contiguous;

		if (!m_catchingUp && BufferedFrames() >= kCatchUpStartBuffer)
			m_catchingUp = true;
	}

	int SpectatorViewerBuffer::BufferedFrames() const
	{
		return m_contiguous >= m_playFrame ? (m_contiguous - m_playFrame + 1) : 0;
	}

	int SpectatorViewerBuffer::CatchUpReportFrames() const
	{
		// Host SpectatorCatchUp hurries at >= 8 frames behind and drains down to 2; expose backlog
		// only while this buffer's own hysteresis wants catch-up so the jitter cushion stays intact.
		if (!m_catchingUp)
			return 0;

		return (std::max)(8, BufferedFrames());
	}

	bool SpectatorViewerBuffer::ReadyToPlay() const
	{
		if (m_playing)
			return BufferedFrames() > 0;

		if (m_hostLeft)
			return BufferedFrames() > 0;

		return BufferedFrames() >= kLiveBufferTarget;
	}

	bool SpectatorViewerBuffer::ShouldCatchUp() const
	{
		return m_catchingUp;
	}

	bool SpectatorViewerBuffer::ShouldSkipPresent() const
	{
		return m_catchingUp && BufferedFrames() >= kPresentSkipLead;
	}

	bool SpectatorViewerBuffer::PopNextFrame(uint8_t* out32, int& outFrame)
	{
		if (out32 == nullptr || !ReadyToPlay())
			return false;

		m_playing = true;
		if (!m_history.Read(m_playFrame, m_contiguous, out32))
			return false;

		outFrame = m_playFrame++;
		const int remaining = BufferedFrames();
		if (!m_catchingUp && remaining >= kCatchUpStartBuffer)
			m_catchingUp = true;
		else if (m_catchingUp && remaining <= kCatchUpStopBuffer)
			m_catchingUp = false;

		return true;
	}

	bool SpectatorViewerBuffer::BuildAckIfDue(uint32_t nowMs, SpectatorHeader& outAck)
	{
		const bool changed = m_contiguous != m_lastAckedContiguous;
		if (!changed && m_lastAckMs != 0 && nowMs - m_lastAckMs < kAckIntervalMs)
			return false;

		const uint32_t minAckSpacingMs = m_catchingUp ? 20u : 40u;
		if (m_lastAckMs != 0 && nowMs - m_lastAckMs < minAckSpacingMs)
			return false;

		m_lastAckMs = nowMs;
		m_lastAckedContiguous = m_contiguous;
		outAck = SpectatorCodec::MakeControl(SpectatorPacketKind::Ack, m_localSteamId, m_contiguous);
		return true;
	}
}
