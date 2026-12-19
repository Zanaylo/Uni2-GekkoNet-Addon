#include "Infra/DualPathTransport.h"

#include <cstring>

namespace GekkoAddon::Infra
{
	DualPathTransport& DualPathTransport::Instance()
	{
		static DualPathTransport instance;
		return instance;
	}

	void DualPathTransport::UseGame(const GameProfile& game)
	{
		m_ggpoWire = game.ggpoWire;
		SteamTransport::Instance().UseGame(game);
	}

	bool DualPathTransport::Initialize()
	{
		if (m_ready)
			return true;

		if (!SteamTransport::Instance().Initialize())
			return false;

		if (!m_sdr.Initialize() && m_ggpoWire == GgpoWire::NetworkingMessages)
			return false;

		m_adapter.send_data = &DualPathTransport::AdapterSend;
		m_adapter.receive_data = &DualPathTransport::AdapterReceive;
		m_adapter.free_data = &DualPathTransport::AdapterFree;
		m_ready = true;
		return true;
	}

	void DualPathTransport::PublishLobbyPresence(uint64_t lobbyId, bool enabled)
	{
		SteamTransport::Instance().PublishLobbyPresence(lobbyId, enabled);
	}

	Domain::LobbyPeerKnowledge DualPathTransport::QueryLobbyPeer(uint64_t lobbyId, uint64_t peerSteamId)
	{
		return SteamTransport::Instance().QueryLobbyPeer(lobbyId, peerSteamId);
	}

	bool DualPathTransport::IsLobbyMember(uint64_t lobbyId, uint64_t steamId)
	{
		return SteamTransport::Instance().IsLobbyMember(lobbyId, steamId);
	}

	void DualPathTransport::SetPeer(uint64_t steamId)
	{
		m_peer = steamId;
		m_dedup.Reset();
		SteamTransport::Instance().SetPeer(steamId);
	}

	bool DualPathTransport::SendNegotiation(const Domain::WirePacket& packet)
	{
		if (m_ggpoWire == GgpoWire::NetworkingMessages)
		{
			return m_sdr.Send(m_peer, &packet, static_cast<uint32_t>(sizeof(packet)),
				SteamMessagesTransport::kNegotiationChannel);
		}

		return SteamTransport::Instance().SendNegotiation(packet);
	}

	bool DualPathTransport::ReceiveNegotiation(Domain::WirePacket& outPacket, uint64_t& outSender)
	{
		if (m_ggpoWire == GgpoWire::NetworkingMessages)
			return ReceiveNegotiationMessage(outPacket, outSender);

		return SteamTransport::Instance().ReceiveNegotiation(outPacket, outSender);
	}

	bool DualPathTransport::ReceiveNegotiationMessage(Domain::WirePacket& outPacket, uint64_t& outSender)
	{
		SteamMessagesTransport::ReceivedMessage message;
		while (m_sdr.Receive(SteamMessagesTransport::kNegotiationChannel, &message, 1) > 0)
		{
			if (message.senderSteamId != m_peer ||
				!Domain::NegotiationProtocol::Parse(message.payload, static_cast<int>(message.size), outPacket))
			{
				continue;
			}

			outSender = message.senderSteamId;
			return true;
		}

		return false;
	}

	void DualPathTransport::DrainSessionChannels()
	{
		SteamTransport::Instance().DrainSessionChannels();
		if (m_sdr.IsReady())
		{
			m_sdr.Drain(SteamMessagesTransport::kGekkoChannel);
			m_sdr.Drain(SteamMessagesTransport::kSpectatorChannel);
		}

		if (m_ggpoWire == GgpoWire::NetworkingMessages)
		{
			m_sdr.Drain(SteamMessagesTransport::kNegotiationChannel);
			m_sdr.Drain(SteamMessagesTransport::kGgpoChannel);
		}
	}

	bool DualPathTransport::SendSpectator(uint64_t targetSteamId, const void* data, int length)
	{
		if (m_sdr.IsReady() && m_sdr.Send(targetSteamId, data, static_cast<uint32_t>(length),
			SteamMessagesTransport::kSpectatorChannel))
		{
			return true;
		}
		return SteamTransport::Instance().SendSpectator(targetSteamId, data, length);
	}

	bool DualPathTransport::ReceiveSpectator(void* buffer, uint32_t capacity, uint32_t& outSize, uint64_t& outSender)
	{
		if (buffer == nullptr || capacity == 0)
			return false;

		if (m_sdr.IsReady())
		{
			SteamMessagesTransport::ReceivedMessage msg = {};
			if (m_sdr.Receive(SteamMessagesTransport::kSpectatorChannel, &msg, 1) > 0 && msg.size <= capacity)
			{
				memcpy(buffer, msg.payload, msg.size);
				outSize = msg.size;
				outSender = msg.senderSteamId;
				return true;
			}
		}

		return SteamTransport::Instance().ReceiveSpectator(buffer, capacity, outSize, outSender);
	}

	bool DualPathTransport::SendGgpo(uint64_t targetSteamId, const void* data, int length)
	{
		if (m_ggpoWire == GgpoWire::NetworkingMessages)
		{
			return length > 0 && m_sdr.IsReady() &&
				m_sdr.Send(targetSteamId, data, static_cast<uint32_t>(length), SteamMessagesTransport::kGgpoChannel);
		}

		return SteamTransport::Instance().SendGgpo(targetSteamId, data, length);
	}

	bool DualPathTransport::ReceiveGgpo(void* buffer, uint32_t capacity, uint32_t& outSize, uint64_t& outSender)
	{
		if (buffer == nullptr || capacity == 0)
			return false;

		if (m_ggpoWire == GgpoWire::NetworkingMessages)
		{
			if (!m_sdr.IsReady())
				return false;

			SteamMessagesTransport::ReceivedMessage msg = {};
			if (m_sdr.Receive(SteamMessagesTransport::kGgpoChannel, &msg, 1) > 0 && msg.size <= capacity)
			{
				memcpy(buffer, msg.payload, msg.size);
				outSize = msg.size;
				outSender = msg.senderSteamId;
				return true;
			}
			return false;
		}

		return SteamTransport::Instance().ReceiveGgpo(buffer, capacity, outSize, outSender);
	}

	int DualPathTransport::QueryMeasuredPingMs() const
	{
		return m_sdr.IsReady() ? m_sdr.QueryPingMs(m_peer) : -1;
	}

	int DualPathTransport::QueryPeerPingMs(uint64_t peerSteamId)
	{
		if (!m_ready && !Initialize())
			return -1;

		return m_sdr.IsReady() ? m_sdr.QueryPingMs(peerSteamId) : -1;
	}

	bool DualPathTransport::SendPresence(uint64_t peerSteamId, const void* data, int length)
	{
		if (peerSteamId == 0 || data == nullptr || length <= 0 || (!m_ready && !Initialize()))
			return false;

		// Dual-send opens the SDR session in the lobby while keeping older legacy-only peers reachable.
		const bool sdrOk = m_sdr.IsReady() &&
			m_sdr.Send(peerSteamId, data, static_cast<uint32_t>(length), SteamMessagesTransport::kPresenceChannel);
		const bool legacyOk = SteamTransport::Instance().SendChannel(
			peerSteamId, data, length, SteamTransport::kPresenceChannel);
		return sdrOk || legacyOk;
	}

	bool DualPathTransport::ReceivePresence(void* buffer, uint32_t capacity, uint32_t& outSize, uint64_t& outSender,
		int64_t& outRecvUs)
	{
		outSize = 0;
		outSender = 0;
		outRecvUs = 0;
		if (buffer == nullptr || capacity == 0 || (!m_ready && !Initialize()))
			return false;

		if (m_sdr.IsReady())
		{
			SteamMessagesTransport::ReceivedMessage msg = {};
			if (m_sdr.Receive(SteamMessagesTransport::kPresenceChannel, &msg, 1) > 0 && msg.size <= capacity)
			{
				memcpy(buffer, msg.payload, msg.size);
				outSize = msg.size;
				outSender = msg.senderSteamId;
				outRecvUs = msg.recvTimeUs;
				return true;
			}
		}

		bool usable = false;
		for (int n = 0; n < 8; ++n)
		{
			if (!SteamTransport::Instance().PopChannel(buffer, capacity, outSize, outSender, usable,
				SteamTransport::kPresenceChannel))
			{
				return false;
			}
			if (usable)
				return true;
		}
		return false;
	}

	int64_t DualPathTransport::NowUs() const
	{
		if (m_sdr.IsReady())
		{
			const int64_t ts = m_sdr.LocalTimestampUs();
			if (ts > 0)
				return ts;
		}

		return SteamTransport::Instance().NowUs();
	}

	void DualPathTransport::QueryPathStats(uint32_t& outPrimaryWins, uint32_t& outSecondaryWins,
		uint32_t& outDuplicates) const
	{
		outPrimaryWins = m_dedup.PrimaryWins();
		outSecondaryWins = m_dedup.SecondaryWins();
		outDuplicates = m_dedup.DuplicatesDropped();
	}

	bool DualPathTransport::HasGgpoTraffic()
	{
		return m_ggpoWire == GgpoWire::NetworkingMessages
			? m_sdr.TakeAnyFrom(m_peer, SteamMessagesTransport::kGgpoChannel)
			: SteamTransport::Instance().HasGgpoTraffic();
	}

	GekkoNetAdapter* DualPathTransport::Adapter()
	{
		return Initialize() ? &m_adapter : nullptr;
	}

	void DualPathTransport::AdapterSend(GekkoNetAddress* addr, const char* data, int length)
	{
		if (addr == nullptr || addr->data == nullptr || addr->size != sizeof(uint64_t) || data == nullptr || length <= 0)
			return;

		uint64_t peerSteamId = 0;
		memcpy(&peerSteamId, addr->data, sizeof(peerSteamId));

		DualPathTransport& self = Instance();
		if (peerSteamId != self.m_peer)
			return;

		const bool sendPrimary = self.UsePrimary();
		const bool sendSecondary = self.UseSecondary();

		if (self.UseEnvelope() && sendSecondary)
		{
			if (static_cast<size_t>(length) + kEnvelopeBytes > kMaxPacketBytes)
				return;

			uint8_t framed[kMaxPacketBytes] = {};
			const uint16_t seq = self.m_dedup.NextSequence();
			memcpy(framed, &seq, kEnvelopeBytes);
			memcpy(framed + kEnvelopeBytes, data, static_cast<size_t>(length));
			const uint32_t totalLen = static_cast<uint32_t>(length) + static_cast<uint32_t>(kEnvelopeBytes);

			if (sendPrimary)
				SteamTransport::Instance().SendChannel(peerSteamId, framed, static_cast<int>(totalLen), SteamTransport::kGekkoChannel);
			self.m_sdr.Send(peerSteamId, framed, totalLen, SteamMessagesTransport::kGekkoChannel);
			return;
		}

		if (sendSecondary)
		{
			self.m_sdr.Send(peerSteamId, data, static_cast<uint32_t>(length), SteamMessagesTransport::kGekkoChannel);
			return;
		}

		SteamTransport::Instance().SendChannel(peerSteamId, data, length, SteamTransport::kGekkoChannel);
	}

	GekkoNetResult** DualPathTransport::AdapterReceive(int* length)
	{
		DualPathTransport& self = Instance();
		int count = 0;
		const bool enveloped = self.UseEnvelope() && self.UseSecondary();

		auto pushPayload = [&](uint64_t sender, const uint8_t* raw, uint32_t rawLen, int64_t recvUs,
			Domain::PacketDeduplicator::Path path)
		{
			if (count >= kMaxBatchPackets || sender != self.m_peer || rawLen == 0)
				return;

			const uint8_t* payload = raw;
			uint32_t payloadLen = rawLen;

			if (enveloped)
			{
				if (rawLen <= kEnvelopeBytes)
					return;

				uint16_t seq = 0;
				memcpy(&seq, raw, kEnvelopeBytes);
				if (!self.m_dedup.Accept(seq, path))
					return;

				payload = raw + kEnvelopeBytes;
				payloadLen = rawLen - static_cast<uint32_t>(kEnvelopeBytes);
			}

			if (payloadLen == 0 || payloadLen > kMaxPacketBytes)
				return;

			PacketSlot& slot = self.m_pool[count];
			slot.steamId = sender;
			memcpy(slot.payload, payload, payloadLen);
			slot.result.addr.data = &slot.steamId;
			slot.result.addr.size = sizeof(slot.steamId);
			slot.result.data = slot.payload;
			slot.result.data_len = payloadLen;
			slot.result.recv_time_us = recvUs;
			self.m_results[count++] = &slot.result;
		};

		if (self.UseSecondary())
		{
			const int got = self.m_sdr.Receive(SteamMessagesTransport::kGekkoChannel, self.m_sdrBatch, 32);
			for (int i = 0; i < got; ++i)
				pushPayload(self.m_sdrBatch[i].senderSteamId, self.m_sdrBatch[i].payload, self.m_sdrBatch[i].size,
					self.m_sdrBatch[i].recvTimeUs, Domain::PacketDeduplicator::Path::Secondary);
		}

		if (self.UsePrimary() || !self.UseSecondary())
		{
			uint8_t buf[kMaxPacketBytes] = {};
			uint32_t got = 0;
			uint64_t sender = 0;
			bool usable = false;
			for (int i = 0; i < 64 && count < kMaxBatchPackets; ++i)
			{
				if (!SteamTransport::Instance().PopChannel(buf, sizeof(buf), got, sender, usable, SteamTransport::kGekkoChannel))
					break;
				if (usable)
					pushPayload(sender, buf, got, 0, Domain::PacketDeduplicator::Path::Primary);
			}
		}

		*length = count;
		return self.m_results;
	}

	void DualPathTransport::AdapterFree(void*)
	{
	}
}
