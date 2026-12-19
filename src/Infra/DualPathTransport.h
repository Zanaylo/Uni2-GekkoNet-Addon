#pragma once

#include "Domain/PacketDeduplicator.h"
#include "Infra/ITransport.h"
#include "Infra/SteamMessagesTransport.h"
#include "Infra/SteamTransport.h"

namespace GekkoAddon::Infra
{
	class DualPathTransport final : public ITransport
	{
	public:
		void UseGame(const GameProfile& game) override;
		bool Initialize() override;

		void PublishLobbyPresence(uint64_t lobbyId, bool enabled) override;
		Domain::LobbyPeerKnowledge QueryLobbyPeer(uint64_t lobbyId, uint64_t peerSteamId) override;
		bool IsLobbyMember(uint64_t lobbyId, uint64_t steamId) override;

		void SetPeer(uint64_t steamId) override;
		void SetTransportMode(Core::TransportMode mode) override { m_mode = mode; }

		bool SendNegotiation(const Domain::WirePacket& packet) override;
		bool ReceiveNegotiation(Domain::WirePacket& outPacket, uint64_t& outSender) override;
		void DrainSessionChannels() override;

		bool SendSpectator(uint64_t targetSteamId, const void* data, int length) override;
		bool ReceiveSpectator(void* buffer, uint32_t capacity, uint32_t& outSize, uint64_t& outSender) override;

		bool SendGgpo(uint64_t targetSteamId, const void* data, int length) override;
		bool ReceiveGgpo(void* buffer, uint32_t capacity, uint32_t& outSize, uint64_t& outSender) override;

		int QueryMeasuredPingMs() const override;
		int QueryPeerPingMs(uint64_t peerSteamId);
		bool SendPresence(uint64_t peerSteamId, const void* data, int length);
		bool ReceivePresence(void* buffer, uint32_t capacity, uint32_t& outSize, uint64_t& outSender,
			int64_t& outRecvUs);
		int64_t NowUs() const override;
		void QueryPathStats(uint32_t& outPrimaryWins, uint32_t& outSecondaryWins,
			uint32_t& outDuplicates) const override;

		bool HasGgpoTraffic() override;
		GekkoNetAdapter* Adapter() override;

		static DualPathTransport& Instance();

	private:
		static constexpr int kMaxBatchPackets = 64;
		static constexpr uint32_t kMaxPacketBytes = 2048;
		static constexpr size_t kEnvelopeBytes = 2;

		struct PacketSlot
		{
			GekkoNetResult result;
			uint64_t steamId;
			uint8_t payload[kMaxPacketBytes];
		};

		static void AdapterSend(GekkoNetAddress* addr, const char* data, int length);
		static GekkoNetResult** AdapterReceive(int* length);
		static void AdapterFree(void* dataPtr);

		bool UsePrimary() const { return m_mode == Core::TransportMode::Dual || m_mode == Core::TransportMode::Legacy; }
		bool UseSecondary() const
		{
			return m_sdr.IsReady() && (m_mode == Core::TransportMode::Dual || m_mode == Core::TransportMode::Sdr);
		}
		bool UseEnvelope() const { return m_mode == Core::TransportMode::Dual; }

		bool ReceiveNegotiationMessage(Domain::WirePacket& outPacket, uint64_t& outSender);

		GgpoWire m_ggpoWire = GgpoWire::LegacyP2P;
		bool m_ready = false;
		uint64_t m_peer = 0;
		Core::TransportMode m_mode = Core::TransportMode::Dual;
		SteamMessagesTransport m_sdr;
		SteamMessagesTransport::ReceivedMessage m_sdrBatch[32] = {};
		Domain::PacketDeduplicator m_dedup;

		PacketSlot m_pool[kMaxBatchPackets] = {};
		GekkoNetResult* m_results[kMaxBatchPackets] = {};
		GekkoNetAdapter m_adapter = {};
	};
}
