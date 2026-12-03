#include "Domain/NegotiationProtocol.h"

#include <algorithm>
#include <cstring>

namespace
{
	int ClampPrediction(int value)
	{
		return (std::max)(GekkoAddon::Domain::NegotiationProtocol::kMinPrediction,
			(std::min)(value, GekkoAddon::Domain::NegotiationProtocol::kMaxPrediction));
	}

	uint32_t ClampTimeout(int configuredMs, GekkoAddon::Domain::LobbyPeerKnowledge knowledge)
	{
		const uint32_t clamped = static_cast<uint32_t>(
			(std::max)(GekkoAddon::Domain::NegotiationProtocol::kMinTimeoutMs,
				(std::min)(configuredMs, GekkoAddon::Domain::NegotiationProtocol::kMaxTimeoutMs)));

		if (knowledge == GekkoAddon::Domain::LobbyPeerKnowledge::HasGekkoNet)
			return (std::max)(clamped, GekkoAddon::Domain::NegotiationProtocol::kLobbyKnownTimeoutMs);

		return clamped;
	}
}

namespace GekkoAddon::Domain
{
	void NegotiationProtocol::Begin(
		uint64_t localSteamId,
		uint64_t remoteSteamId,
		uint32_t nonce,
		const Core::Config& config,
		LobbyPeerKnowledge lobbyKnowledge,
		uint32_t nowMs)
	{
		Reset();

		m_localSteamId = localSteamId;
		m_remoteSteamId = remoteSteamId;
		m_nonce = nonce != 0 ? nonce : 1u;
		m_localMaxPrediction = ClampPrediction(config.maxPrediction);
		m_localDesyncCheck = config.desyncCheck;
		m_startedAtMs = nowMs;
		m_lastSendAtMs = nowMs;
		m_timeoutMs = ClampTimeout(config.handshakeTimeoutMs, lobbyKnowledge);

		if (!config.enabled)
		{
			Fail(Core::FallbackReason::Disabled);
			return;
		}

		if (remoteSteamId == 0)
		{
			Fail(Core::FallbackReason::OfflineOrSpectator);
			return;
		}

		if (lobbyKnowledge == LobbyPeerKnowledge::MissingGekkoNet)
		{
			Fail(Core::FallbackReason::LobbyPeerMissingAddon);
			return;
		}

		m_mode = Core::BackendMode::Negotiating;
	}

	void NegotiationProtocol::Reset()
	{
		m_mode = Core::BackendMode::Idle;
		m_fallbackReason = Core::FallbackReason::None;
		m_agreed = {};
		m_localSteamId = 0;
		m_remoteSteamId = 0;
		m_nonce = 0;
		m_startedAtMs = 0;
		m_lastSendAtMs = 0;
		m_sentInitial = false;
		m_heardHello = false;
		m_heardAccept = false;
	}

	bool NegotiationProtocol::IsValidPacket(const void* data, int size, WirePacket& out)
	{
		if (data == nullptr || size != static_cast<int>(sizeof(WirePacket)))
			return false;

		memcpy(&out, data, sizeof(out));
		return out.magic == Core::kWireMagic;
	}

	WirePacket NegotiationProtocol::MakeDecline(uint64_t localSteamId, uint64_t remoteSteamId, uint32_t nonce)
	{
		WirePacket packet = {};
		packet.magic = Core::kWireMagic;
		packet.version = static_cast<uint16_t>(Core::kProtocolVersion);
		packet.kind = static_cast<uint8_t>(WireKind::Decline);
		packet.senderSteamId = localSteamId;
		packet.targetSteamId = remoteSteamId;
		packet.nonce = nonce;
		return packet;
	}

	NegotiationStep NegotiationProtocol::CurrentStep() const
	{
		NegotiationStep step = {};
		step.mode = m_mode;
		step.fallbackReason = m_fallbackReason;
		step.agreed = m_agreed;
		return step;
	}

	WirePacket NegotiationProtocol::BuildPacket(WireKind kind) const
	{
		WirePacket packet = {};
		packet.magic = Core::kWireMagic;
		packet.version = static_cast<uint16_t>(Core::kProtocolVersion);
		packet.kind = static_cast<uint8_t>(kind);
		packet.maxPrediction = static_cast<uint8_t>(m_localMaxPrediction);
		packet.flags = m_localDesyncCheck ? kWireFlagDesyncCheck : 0;
		packet.senderSteamId = m_localSteamId;
		packet.targetSteamId = m_remoteSteamId;
		packet.nonce = m_nonce;
		return packet;
	}

	void NegotiationProtocol::ComputeAgreed(uint8_t remoteMaxPrediction, uint8_t remoteFlags)
	{
		const int remoteClamped = ClampPrediction(static_cast<int>(remoteMaxPrediction));
		m_agreed.maxPrediction = (std::min)(m_localMaxPrediction, remoteClamped);
		m_agreed.desyncCheck = m_localDesyncCheck && ((remoteFlags & kWireFlagDesyncCheck) != 0);
	}

	NegotiationStep NegotiationProtocol::Fail(Core::FallbackReason reason)
	{
		m_mode = Core::BackendMode::FallbackGgpo;
		m_fallbackReason = reason;
		return CurrentStep();
	}

	NegotiationStep NegotiationProtocol::HandleHello(const WirePacket& packet, uint32_t nowMs)
	{
		m_heardHello = true;
		ComputeAgreed(packet.maxPrediction, packet.flags);
		m_lastSendAtMs = nowMs;

		if (m_heardAccept)
			m_mode = Core::BackendMode::GekkoNet;

		NegotiationStep step = CurrentStep();
		step.sendPacket = true;
		step.packet = BuildPacket(WireKind::Accept);
		return step;
	}

	NegotiationStep NegotiationProtocol::HandleAccept(const WirePacket& packet)
	{
		m_heardAccept = true;
		ComputeAgreed(packet.maxPrediction, packet.flags);

		const bool needsReply = !m_heardHello;
		m_heardHello = true;
		m_mode = Core::BackendMode::GekkoNet;

		NegotiationStep step = CurrentStep();
		if (needsReply)
		{
			step.sendPacket = true;
			step.packet = BuildPacket(WireKind::Accept);
		}
		return step;
	}

	NegotiationStep NegotiationProtocol::OnPacket(const WirePacket& packet, uint64_t fromSteamId, uint32_t nowMs)
	{
		NegotiationStep step = CurrentStep();

		if (m_mode != Core::BackendMode::Negotiating && m_mode != Core::BackendMode::GekkoNet)
			return step;

		if (fromSteamId != m_remoteSteamId || packet.senderSteamId != fromSteamId)
			return step;

		if (packet.targetSteamId != 0 && m_localSteamId != 0 && packet.targetSteamId != m_localSteamId)
			return step;

		if (packet.version != static_cast<uint16_t>(Core::kProtocolVersion))
			return m_mode == Core::BackendMode::Negotiating ? Fail(Core::FallbackReason::ProtocolMismatch) : step;

		const auto kind = static_cast<WireKind>(packet.kind);

		if (kind == WireKind::Decline)
			return m_mode == Core::BackendMode::Negotiating ? Fail(Core::FallbackReason::PeerDeclined) : step;

		if (m_mode == Core::BackendMode::GekkoNet)
		{
			if (kind == WireKind::Hello)
			{
				step.sendPacket = true;
				step.packet = BuildPacket(WireKind::Accept);
			}
			return step;
		}

		if (kind == WireKind::Hello)
			return HandleHello(packet, nowMs);

		if (kind == WireKind::Accept)
			return HandleAccept(packet);

		return step;
	}

	NegotiationStep NegotiationProtocol::Tick(uint32_t nowMs, bool channel1HasTraffic)
	{
		NegotiationStep step = CurrentStep();

		if (m_mode != Core::BackendMode::Negotiating)
			return step;

		if (channel1HasTraffic)
			return Fail(Core::FallbackReason::Channel1GgpoTraffic);

		if (nowMs - m_startedAtMs >= m_timeoutMs)
			return Fail(Core::FallbackReason::Timeout);

		if (m_sentInitial && nowMs - m_lastSendAtMs < kResendIntervalMs)
			return step;

		m_sentInitial = true;
		m_lastSendAtMs = nowMs;
		step.sendPacket = true;
		step.packet = BuildPacket(m_heardHello ? WireKind::Accept : WireKind::Hello);
		return step;
	}
}
