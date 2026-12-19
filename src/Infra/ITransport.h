#pragma once

#include "Core/Config.h"
#include "Domain/NegotiationProtocol.h"
#include "Infra/GameProfile.h"

#include <gekkonet.h>

#include <cstdint>

namespace GekkoAddon::Infra
{
	class ITransport
	{
	public:
		virtual ~ITransport() = default;

		virtual void UseGame(const GameProfile&) {}
		virtual bool Initialize() = 0;

		virtual void PublishLobbyPresence(uint64_t lobbyId, bool enabled) = 0;
		virtual Domain::LobbyPeerKnowledge QueryLobbyPeer(uint64_t lobbyId, uint64_t peerSteamId) = 0;
		virtual bool IsLobbyMember(uint64_t, uint64_t) { return false; }

		virtual void SetPeer(uint64_t steamId) = 0;
		virtual void SetTransportMode(Core::TransportMode) {}

		virtual bool SendNegotiation(const Domain::WirePacket& packet) = 0;
		virtual bool ReceiveNegotiation(Domain::WirePacket& outPacket, uint64_t& outSender) = 0;
		virtual void DrainSessionChannels() = 0;

		virtual bool SendSpectator(uint64_t, const void*, int) { return false; }
		virtual bool ReceiveSpectator(void*, uint32_t, uint32_t&, uint64_t&) { return false; }

		virtual bool SendGgpo(uint64_t, const void*, int) { return false; }
		virtual bool ReceiveGgpo(void*, uint32_t, uint32_t&, uint64_t&) { return false; }

		virtual int QueryMeasuredPingMs() const { return -1; }
		virtual int64_t NowUs() const = 0;
		virtual void QueryPathStats(uint32_t& outPrimaryWins, uint32_t& outSecondaryWins,
			uint32_t& outDuplicates) const
		{
			outPrimaryWins = 0;
			outSecondaryWins = 0;
			outDuplicates = 0;
		}

		virtual bool HasGgpoTraffic() = 0;
		virtual GekkoNetAdapter* Adapter() = 0;
	};
}
