#pragma once

#include "Infra/ITransport.h"

namespace GekkoAddon::Infra
{
	class SteamTransport final : public ITransport
	{
	public:
		static constexpr int kGgpoChannel = 1;
		static constexpr int kNegotiationChannel = 0x474B;
		static constexpr int kGekkoChannel = 0x474C;
		static constexpr const char* kLobbyGekkoKey = "uni2_gekkonet";
		static constexpr const char* kLobbyModKey = "uni2im";

		bool Initialize() override;
		bool IsReady() const override { return m_ready; }

		void PublishLobbyPresence(uint64_t lobbyId, bool enabled) override;
		Domain::LobbyPeerKnowledge QueryLobbyPeer(uint64_t lobbyId, uint64_t peerSteamId) override;

		void ClearAllowedPeers() override;
		void AddAllowedPeer(uint64_t steamId) override;
		bool IsPeerAllowed(uint64_t steamId) const override;

		bool SendNegotiation(uint64_t peerSteamId, const Domain::WirePacket& packet) override;
		bool ReceiveNegotiation(Domain::WirePacket& outPacket, uint64_t& outSender) override;
		void DrainNegotiation() override;

		bool HasChannel1Packet() override;

		void DrainGekkoChannel() override;
		GekkoNetAdapter* Adapter() override;

		static SteamTransport& Instance();

	private:
		void* GetNetworking() const;
		void* GetMatchmaking() const;

		bool SendRaw(uint64_t peerSteamId, const void* data, int length, int channel) const;
		bool PopRaw(
			void* buffer,
			uint32_t capacity,
			uint32_t& outSize,
			uint64_t& outSender,
			bool& outOversized,
			int channel) const;
		void DrainChannel(int channel) const;

		static void AdapterSend(GekkoNetAddress* addr, const char* data, int length);
		static GekkoNetResult** AdapterReceive(int* length);
		static void AdapterFree(void* dataPtr);

		static constexpr int kMaxBatchPackets = 64;
		static constexpr int kMaxDrainPerPoll = 128;
		static constexpr int kMaxAllowedPeers = 16;
		static constexpr uint32_t kMaxPacketBytes = 2048;

		struct PacketSlot
		{
			GekkoNetResult result;
			uint64_t steamId;
			uint8_t payload[kMaxPacketBytes];
		};

		bool m_ready = false;
		uint64_t m_publishedLobby = 0;
		int m_publishedState = -1;
		uint32_t m_lastPublishMs = 0;

		uint64_t m_allowedPeers[kMaxAllowedPeers] = {};
		int m_allowedPeerCount = 0;

		PacketSlot m_pool[kMaxBatchPackets] = {};
		GekkoNetResult* m_results[kMaxBatchPackets] = {};
		GekkoNetAdapter m_adapter = {};
	};
}
