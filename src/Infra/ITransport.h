#pragma once

#include "Domain/NegotiationProtocol.h"

#include <gekkonet.h>

#include <cstdint>

namespace GekkoAddon::Infra
{
	class ITransport
	{
	public:
		virtual ~ITransport() = default;

		virtual bool Initialize() = 0;
		virtual bool IsReady() const = 0;

		virtual void PublishLobbyPresence(uint64_t lobbyId, bool enabled) = 0;
		virtual Domain::LobbyPeerKnowledge QueryLobbyPeer(uint64_t lobbyId, uint64_t peerSteamId) = 0;

		virtual void ClearAllowedPeers() = 0;
		virtual void AddAllowedPeer(uint64_t steamId) = 0;
		virtual bool IsPeerAllowed(uint64_t steamId) const = 0;

		virtual bool SendNegotiation(uint64_t peerSteamId, const Domain::WirePacket& packet) = 0;
		virtual bool ReceiveNegotiation(Domain::WirePacket& outPacket, uint64_t& outSender) = 0;
		virtual void DrainNegotiation() = 0;

		virtual bool HasChannel1Packet() = 0;

		virtual void DrainGekkoChannel() = 0;
		virtual GekkoNetAdapter* Adapter() = 0;
	};
}
