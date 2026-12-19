#include "Domain/NegotiationProtocol.h"

#include <algorithm>
#include <cstddef>
#include <cstring>

namespace
{
	constexpr int kMinParsedBytes = static_cast<int>(offsetof(GekkoAddon::Domain::WirePacket, kind) + 1);
	constexpr int kLargestWireMs = 0xFFFF;
	constexpr int kLargestWireSamples = 0xFF;

	uint16_t ToWireMs(int ms)
	{
		return static_cast<uint16_t>(std::clamp(ms, 0, kLargestWireMs));
	}
}

namespace GekkoAddon::Domain
{
	void Outbox::Push(const WirePacket& packet)
	{
		if (count >= kCapacity)
			return;

		packets[count++] = packet;
	}

	void NegotiationProtocol::Begin(uint64_t localSteamId, uint64_t remoteSteamId, bool enabled,
		LobbyPeerKnowledge knowledge, uint32_t nowMs)
	{
		*this = NegotiationProtocol{};
		m_localSteamId = localSteamId;
		m_remoteSteamId = remoteSteamId;
		m_startedAtMs = nowMs;
		m_knownPeer = knowledge == LobbyPeerKnowledge::HasGekkoNet;
		m_timeoutMs = m_knownPeer ? kKnownPeerTimeoutMs : kUnknownPeerTimeoutMs;

		if (!enabled)
		{
			Fail(Core::FallbackReason::Disabled);
			return;
		}

		if (remoteSteamId == 0)
		{
			Fail(Core::FallbackReason::NotOnlineMatch);
			return;
		}

		if (knowledge == LobbyPeerKnowledge::MissingGekkoNet)
		{
			Fail(Core::FallbackReason::LobbyPeerMissingAddon);
			return;
		}

		m_mode = Core::BackendMode::Negotiating;
	}

	void NegotiationProtocol::SeedMeasuredPing(int rttMs)
	{
		if (m_mode != Core::BackendMode::Negotiating || m_committed || rttMs <= 0 ||
			static_cast<uint32_t>(rttMs) > kMaxPlausibleRttMs)
		{
			return;
		}

		m_probe.Add(static_cast<uint32_t>(rttMs));
		m_seededPing = true;
	}

	bool NegotiationProtocol::Parse(const void* data, int size, WirePacket& out)
	{
		if (data == nullptr || size < kMinParsedBytes)
			return false;

		out = {};
		memcpy(&out, data, (std::min)(static_cast<size_t>(size), sizeof(out)));
		return out.magic == Core::kWireMagic;
	}

	WirePacket NegotiationProtocol::MakeDecline(uint64_t localSteamId, uint64_t remoteSteamId)
	{
		WirePacket packet = {};
		packet.magic = Core::kWireMagic;
		packet.version = static_cast<uint16_t>(Core::kProtocolVersion);
		packet.kind = static_cast<uint8_t>(WireKind::Decline);
		packet.senderSteamId = localSteamId;
		packet.targetSteamId = remoteSteamId;
		return packet;
	}

	WirePacket NegotiationProtocol::Build(WireKind kind) const
	{
		WirePacket packet = MakeDecline(m_localSteamId, m_remoteSteamId);
		packet.kind = static_cast<uint8_t>(kind);
		return packet;
	}

	WirePacket NegotiationProtocol::BuildCommit() const
	{
		const LinkQuality link = m_probe.Measure();

		WirePacket packet = Build(WireKind::Commit);
		packet.flags = static_cast<uint8_t>((m_peerCommitted ? kWireFlagHaveYourCommit : 0) |
			kWireFlagCapSdr | kWireFlagCapDualPath | kWireFlagCapSubFramePhase | kWireFlagCapSpectatorStream);
		packet.rttMs = ToWireMs(link.rttMs);
		packet.jitterMs = ToWireMs(link.jitterMs);
		packet.samples = static_cast<uint8_t>((std::min)(link.samples, kLargestWireSamples));
		return packet;
	}

	bool NegotiationProtocol::IsFromPeer(const WirePacket& packet, uint64_t fromSteamId) const
	{
		if (fromSteamId != m_remoteSteamId)
			return false;

		// Steam authenticates fromSteamId; a peer whose host failed to read its own ID sends 0.
		if (packet.senderSteamId != 0 && packet.senderSteamId != fromSteamId)
			return false;

		return packet.targetSteamId == 0 || m_localSteamId == 0 || packet.targetSteamId == m_localSteamId;
	}

	bool NegotiationProtocol::IsProbing(uint32_t nowMs) const
	{
		return !m_committed && m_probe.Count() < kProbeSamples && nowMs - m_heardAtMs < kProbeWindowMs;
	}

	bool NegotiationProtocol::IsSendDue(uint32_t nowMs, uint32_t intervalMs) const
	{
		return !m_sentAny || nowMs - m_lastSendAtMs >= intervalMs;
	}

	void NegotiationProtocol::MarkSent(uint32_t nowMs)
	{
		m_sentAny = true;
		m_lastSendAtMs = nowMs;
	}

	void NegotiationProtocol::Fail(Core::FallbackReason reason)
	{
		m_mode = Core::BackendMode::FallbackGgpo;
		m_reason = reason;
	}

	void NegotiationProtocol::TryFinish()
	{
		if (m_mode == Core::BackendMode::Negotiating && m_committed && m_peerCommitted)
			m_mode = Core::BackendMode::GekkoNet;
	}

	void NegotiationProtocol::OnPong(const WirePacket& packet, uint32_t nowMs)
	{
		if (m_mode != Core::BackendMode::Negotiating || m_committed)
			return;

		if (packet.stamp < m_startedAtMs || nowMs - packet.stamp > kMaxPlausibleRttMs)
			return;

		m_probe.Add(nowMs - packet.stamp);
	}

	void NegotiationProtocol::OnCommit(const WirePacket& packet)
	{
		m_peerLink.rttMs = static_cast<int>((std::min)(static_cast<uint32_t>(packet.rttMs), kMaxPlausibleRttMs));
		m_peerLink.jitterMs = static_cast<int>((std::min)(static_cast<uint32_t>(packet.jitterMs), kMaxPlausibleRttMs));
		m_peerLink.samples = packet.samples;
		m_peerCaps = static_cast<uint8_t>(packet.flags & ~kWireFlagHaveYourCommit);
		m_peerCommitted = true;
		TryFinish();
	}

	Outbox NegotiationProtocol::OnPacket(const WirePacket& packet, uint64_t fromSteamId, uint32_t nowMs)
	{
		Outbox out;

		if (m_mode != Core::BackendMode::Negotiating && m_mode != Core::BackendMode::GekkoNet)
			return out;

		if (fromSteamId != m_remoteSteamId)
			return out;

		const bool negotiating = m_mode == Core::BackendMode::Negotiating;

		// Check version before reading sender/target fields whose offsets shifted in v3.
		if (packet.version != static_cast<uint16_t>(Core::kProtocolVersion))
		{
			if (negotiating)
				Fail(Core::FallbackReason::ProtocolMismatch);
			return out;
		}

		if (!IsFromPeer(packet, fromSteamId))
			return out;

		const auto kind = static_cast<WireKind>(packet.kind);

		if (kind == WireKind::Decline)
		{
			if (negotiating)
				Fail(Core::FallbackReason::PeerDeclined);
			return out;
		}

		if (!m_heardPeer)
		{
			m_heardPeer = true;
			m_heardAtMs = nowMs;
		}

		switch (kind)
		{
		case WireKind::Ping:
		{
			WirePacket pong = Build(WireKind::Pong);
			pong.stamp = packet.stamp;
			out.Push(pong);
			return out;
		}

		case WireKind::Pong:
			OnPong(packet, nowMs);
			return out;

		case WireKind::Commit:
			OnCommit(packet);
			if (m_mode == Core::BackendMode::GekkoNet && (packet.flags & kWireFlagHaveYourCommit) == 0)
				out.Push(BuildCommit());
			return out;

		case WireKind::Hello:
			if (m_mode == Core::BackendMode::GekkoNet)
				out.Push(BuildCommit());
			return out;

		default:
			return out;
		}
	}

	Outbox NegotiationProtocol::Tick(uint32_t nowMs, bool channel1HasTraffic)
	{
		Outbox out;

		if (m_mode != Core::BackendMode::Negotiating)
			return out;

		if (channel1HasTraffic && !m_heardPeer)
		{
			Fail(Core::FallbackReason::Channel1GgpoTraffic);
			return out;
		}

		if (nowMs - m_startedAtMs >= m_timeoutMs)
		{
			Fail(Core::FallbackReason::Timeout);
			return out;
		}

		if (m_knownPeer && m_seededPing && !m_committed)
		{
			m_committed = true;
			out.Push(BuildCommit());
			MarkSent(nowMs);
			TryFinish();
			return out;
		}

		if (!m_committed && !m_heardPeer)
		{
			if (IsSendDue(nowMs, kHelloIntervalMs))
			{
				out.Push(Build(WireKind::Hello));
				if (m_probe.Count() < kProbeSamples)
				{
					WirePacket ping = Build(WireKind::Ping);
					ping.stamp = nowMs;
					out.Push(ping);
				}
				MarkSent(nowMs);
			}
			return out;
		}

		if (IsProbing(nowMs))
		{
			if (IsSendDue(nowMs, kPingIntervalMs))
			{
				WirePacket ping = Build(WireKind::Ping);
				ping.stamp = nowMs;
				out.Push(ping);
				MarkSent(nowMs);
			}
			return out;
		}

		if (!m_committed)
		{
			m_committed = true;
			out.Push(BuildCommit());
			MarkSent(nowMs);
			TryFinish();
			return out;
		}

		if (IsSendDue(nowMs, kCommitIntervalMs))
		{
			out.Push(BuildCommit());
			MarkSent(nowMs);
		}

		return out;
	}
}
