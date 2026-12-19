#include "Domain/VanillaSpectatorRelay.h"

#include <algorithm>
#include <cstring>

namespace
{
	constexpr uint8_t kTypeSyncRequest = 1;
	constexpr uint8_t kTypeSyncReply = 2;
	constexpr uint8_t kTypeInput = 3;
	constexpr uint8_t kTypeQualityReport = 4;
	constexpr uint8_t kTypeQualityReply = 5;
	constexpr uint8_t kTypeKeepAlive = 6;
	constexpr uint8_t kTypeInputAck = 7;

	constexpr size_t kHeaderBytes = 5;
	constexpr size_t kSyncRequestBytes = 12;
	constexpr size_t kSimpleReplyBytes = 9;
	constexpr size_t kQualityReportBytes = 10;
	constexpr size_t kInputAckBytes = 9;
	constexpr int kBitsPerInput = static_cast<int>(GekkoAddon::Core::kTotalInputBytes) * 8;
	constexpr int kBitsPerDiff = 18;

	uint16_t ReadBe16(const uint8_t* p)
	{
		return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
	}

	uint32_t ReadBe32(const uint8_t* p)
	{
		return (static_cast<uint32_t>(p[0]) << 24) |
			(static_cast<uint32_t>(p[1]) << 16) |
			(static_cast<uint32_t>(p[2]) << 8) |
			static_cast<uint32_t>(p[3]);
	}

	void WriteBe16(uint8_t* p, uint16_t v)
	{
		p[0] = static_cast<uint8_t>(v >> 8);
		p[1] = static_cast<uint8_t>(v & 0xFFu);
	}

	void WriteBe32(uint8_t* p, uint32_t v)
	{
		p[0] = static_cast<uint8_t>(v >> 24);
		p[1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
		p[2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
		p[3] = static_cast<uint8_t>(v & 0xFFu);
	}

	bool GetBit(const uint8_t* data, int bit)
	{
		return (data[bit >> 3] & static_cast<uint8_t>(1u << (bit & 7))) != 0;
	}

	void WriteBit(uint8_t* dst, int& bitPos, bool value)
	{
		if (value)
			dst[bitPos >> 3] |= static_cast<uint8_t>(1u << (bitPos & 7));
		else
			dst[bitPos >> 3] &= static_cast<uint8_t>(~(1u << (bitPos & 7)));
		++bitPos;
	}

	int CountChangedBits(const uint8_t* a, const uint8_t* b)
	{
		int changes = 0;
		for (int bit = 0; bit < kBitsPerInput; ++bit)
		{
			if (GetBit(a, bit) != GetBit(b, bit))
				++changes;
		}
		return changes;
	}
}

namespace GekkoAddon::Domain
{
	void VanillaSpectatorRelay::Reset(uint16_t localMagic, const uint64_t* steamIds, int count, uint32_t nowMs)
	{
		m_localMagic = localMagic != 0 ? localMagic : 0x474Bu;
		m_count = 0;

		if (steamIds == nullptr || count <= 0)
			return;

		const int limit = (std::min)(count, kMaxSpectators);
		for (int i = 0; i < limit; ++i)
		{
			const uint64_t id = steamIds[i];
			if (id == 0 || Tracks(id))
				continue;

			Peer& peer = m_peers[m_count++];
			peer = {};
			peer.steamId = id;
			peer.lastRecvMs = nowMs;
		}
	}

	int VanillaSpectatorRelay::ActiveCount() const
	{
		int active = 0;
		for (int i = 0; i < m_count; ++i)
		{
			if (!m_peers[i].disconnected)
				++active;
		}
		return active;
	}

	bool VanillaSpectatorRelay::Tracks(uint64_t steamId) const
	{
		return Find(steamId) != nullptr;
	}

	VanillaSpectatorRelay::Peer* VanillaSpectatorRelay::Find(uint64_t steamId)
	{
		if (steamId == 0)
			return nullptr;

		for (int i = 0; i < m_count; ++i)
		{
			if (m_peers[i].steamId == steamId)
				return &m_peers[i];
		}
		return nullptr;
	}

	const VanillaSpectatorRelay::Peer* VanillaSpectatorRelay::Find(uint64_t steamId) const
	{
		if (steamId == 0)
			return nullptr;

		for (int i = 0; i < m_count; ++i)
		{
			if (m_peers[i].steamId == steamId)
				return &m_peers[i];
		}
		return nullptr;
	}

	void VanillaSpectatorRelay::PushSimpleReply(Peer& peer, uint8_t type, const uint8_t* fourBytes,
		std::vector<OutPacket>& out)
	{
		OutPacket pkt;
		pkt.targetSteamId = peer.steamId;
		pkt.bytes.resize(kSimpleReplyBytes, 0);
		WriteBe16(pkt.bytes.data(), m_localMagic);
		WriteBe16(pkt.bytes.data() + 2, peer.nextSeq++);
		pkt.bytes[4] = type;
		memcpy(pkt.bytes.data() + 5, fourBytes, 4);
		out.push_back(std::move(pkt));
	}

	void VanillaSpectatorRelay::OnPacket(uint64_t senderSteamId, const uint8_t* data, size_t size, uint32_t nowMs,
		std::vector<OutPacket>& out)
	{
		if (data == nullptr || size < kHeaderBytes)
			return;

		Peer* const peer = Find(senderSteamId);
		if (peer == nullptr || peer->disconnected)
			return;

		const uint16_t magic = ReadBe16(data);
		const uint8_t type = data[4];

		if (type == kTypeSyncRequest)
		{
			if (size < kSyncRequestBytes)
				return;

			if (peer->remoteMagic == 0)
				peer->remoteMagic = magic;
			else if (magic != peer->remoteMagic)
				return;

			peer->lastRecvMs = nowMs;
			if (peer->syncReplies < kSyncRepliesRequired)
				++peer->syncReplies;
			if (peer->syncReplies >= kSyncRepliesRequired)
				peer->running = true;

			PushSimpleReply(*peer, kTypeSyncReply, data + 5, out);
			return;
		}

		if (peer->remoteMagic != 0 && magic != peer->remoteMagic)
			return;

		peer->lastRecvMs = nowMs;

		if (type == kTypeQualityReport && size >= kQualityReportBytes)
		{
			PushSimpleReply(*peer, kTypeQualityReply, data + 6, out);
			return;
		}

		if (type == kTypeKeepAlive)
			return;

		if (type == kTypeInputAck && size >= kInputAckBytes)
		{
			const int ackFrame = static_cast<int>(ReadBe32(data + 5) & 0x7FFFFFFFu);
			if (ackFrame > peer->ackedFrame && ackFrame <= peer->nextQueuedFrame + kMaxPendingFrames)
				peer->ackedFrame = ackFrame;
			peer->running = true;
		}
	}

	void VanillaSpectatorRelay::PushInputPacket(Peer& peer, const Core::InputHistory& history, int confirmedFrame,
		bool disconnectRequested, std::vector<OutPacket>& out)
	{
		// Sync lastAckedInput to the newest frame the spectator confirmed before encoding deltas from ackedFrame + 1.
		if (peer.ackedFrame >= 0)
		{
			uint8_t acked[Core::kTotalInputBytes] = {};
			if (history.Read(peer.ackedFrame, confirmedFrame, acked))
				memcpy(peer.lastAckedInput, acked, sizeof(acked));
		}

		const int startFrame = peer.ackedFrame + 1;
		uint8_t payload[kMaxPayloadBytes] = {};
		int bitPos = 0;
		const int maxBits = static_cast<int>(kMaxPayloadBytes) * 8;

		uint8_t prev[Core::kTotalInputBytes] = {};
		memcpy(prev, peer.lastAckedInput, sizeof(prev));

		int encoded = 0;
		if (!disconnectRequested && confirmedFrame >= startFrame)
		{
			const int endFrame = (std::min)(confirmedFrame, startFrame + kMaxBatchFrames - 1);
			for (int frame = startFrame; frame <= endFrame; ++frame)
			{
				uint8_t cur[Core::kTotalInputBytes] = {};
				if (!history.Read(frame, confirmedFrame, cur))
					break;

				const int neededBits = CountChangedBits(prev, cur) * kBitsPerDiff + 1;
				if (bitPos + neededBits > maxBits)
					break;

				for (int bit = 0; bit < kBitsPerInput; ++bit)
				{
					const bool curBit = GetBit(cur, bit);
					if (curBit == GetBit(prev, bit))
						continue;

					WriteBit(payload, bitPos, true);
					WriteBit(payload, bitPos, curBit);
					for (int i = 0; i < 16; ++i)
						WriteBit(payload, bitPos, ((bit >> i) & 1) != 0);
				}

				WriteBit(payload, bitPos, false);
				memcpy(prev, cur, sizeof(prev));
				++encoded;
			}
		}

		if (!disconnectRequested && encoded == 0)
			return;

		const size_t payloadBytes = static_cast<size_t>((bitPos + 7) >> 3);
		OutPacket pkt;
		pkt.targetSteamId = peer.steamId;
		pkt.bytes.resize(kInputHeaderBytes + payloadBytes, 0);

		uint8_t* const buf = pkt.bytes.data();
		WriteBe16(buf + 0, m_localMagic);
		WriteBe16(buf + 2, peer.nextSeq++);
		buf[4] = kTypeInput;

		for (int i = 0; i < 4; ++i)
			WriteBe32(buf + 9 + i * 8, 0xFFFFFFFFu);

		WriteBe32(buf + 37, static_cast<uint32_t>(startFrame));
		WriteBe32(buf + 41, disconnectRequested ? 0xFFFFFFFFu : 0u);
		WriteBe32(buf + 45, 0xFFFFFFFFu);
		WriteBe16(buf + 49, static_cast<uint16_t>(bitPos));
		buf[51] = static_cast<uint8_t>(Core::kTotalInputBytes);
		if (payloadBytes > 0)
			memcpy(buf + kInputHeaderBytes, payload, payloadBytes);

		out.push_back(std::move(pkt));
	}

	void VanillaSpectatorRelay::Pump(const Core::InputHistory& history, int confirmedFrame, uint32_t nowMs,
		std::vector<OutPacket>& out)
	{
		if (confirmedFrame < 0)
			return;

		for (int i = 0; i < m_count; ++i)
		{
			Peer& peer = m_peers[i];
			if (peer.disconnected)
				continue;

			if (nowMs - peer.lastRecvMs >= kTimeoutMs)
			{
				peer.disconnected = true;
				continue;
			}

			if (!peer.running)
				continue;

			const int pending = confirmedFrame - peer.ackedFrame;
			if (pending > kMaxPendingFrames)
			{
				peer.disconnected = true;
				continue;
			}

			if (pending <= 0)
				continue;

			const bool hasNew = confirmedFrame >= peer.nextQueuedFrame;
			const bool resendDue = peer.lastSendMs == 0 || nowMs - peer.lastSendMs >= kResendIntervalMs;
			if (!hasNew && !resendDue)
				continue;

			PushInputPacket(peer, history, confirmedFrame, false, out);
			peer.nextQueuedFrame = confirmedFrame + 1;
			peer.lastSendMs = nowMs;
		}
	}

	void VanillaSpectatorRelay::BuildDisconnects(std::vector<OutPacket>& out)
	{
		Core::InputHistory empty;
		for (int i = 0; i < m_count; ++i)
		{
			Peer& peer = m_peers[i];
			if (peer.disconnected || !peer.running)
				continue;

			PushInputPacket(peer, empty, -1, true, out);
		}
	}
}
