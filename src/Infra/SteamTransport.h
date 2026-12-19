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
		static constexpr int kSpectatorChannel = 0x474D;
		static constexpr int kPresenceChannel = 0x474E;

		void UseGame(const GameProfile& game) override { m_game = &game; }
		bool Initialize() override;

		void PublishLobbyPresence(uint64_t lobbyId, bool enabled) override;
		Domain::LobbyPeerKnowledge QueryLobbyPeer(uint64_t lobbyId, uint64_t peerSteamId) override;
		bool IsLobbyMember(uint64_t lobbyId, uint64_t steamId) override;

		void SetPeer(uint64_t steamId) override { m_peer = steamId; }

		bool SendNegotiation(const Domain::WirePacket& packet) override;
		bool ReceiveNegotiation(Domain::WirePacket& outPacket, uint64_t& outSender) override;
		void DrainSessionChannels() override;

		bool SendSpectator(uint64_t targetSteamId, const void* data, int length) override;
		bool ReceiveSpectator(void* buffer, uint32_t capacity, uint32_t& outSize, uint64_t& outSender) override;

		bool SendGgpo(uint64_t targetSteamId, const void* data, int length) override;
		bool ReceiveGgpo(void* buffer, uint32_t capacity, uint32_t& outSize, uint64_t& outSender) override;

		int64_t NowUs() const override;

		bool HasGgpoTraffic() override;
		GekkoNetAdapter* Adapter() override;

		bool SendChannel(uint64_t peerSteamId, const void* data, int length, int channel) const;
		bool PopChannel(void* buffer, uint32_t capacity, uint32_t& outSize, uint64_t& outSender,
			bool& outUsable, int channel) const;
		void DrainChannel(int channel) const;
		uint64_t QueryLocalSteamId();
		bool SearchLobbyOwnerHasGekko(uint64_t ownerSteamId, int lobbyCount);

		static SteamTransport& Instance();

	private:
		static constexpr int kMaxBatchPackets = 64;
		static constexpr int kMaxDrainPerPoll = 128;
		static constexpr uint32_t kMaxPacketBytes = 2048;

		struct PacketSlot
		{
			GekkoNetResult result;
			uint64_t steamId;
			uint8_t payload[kMaxPacketBytes];
		};

		static void AdapterSend(GekkoNetAddress* addr, const char* data, int length);
		static GekkoNetResult** AdapterReceive(int* length);
		static void AdapterFree(void* dataPtr);

		const GameProfile* m_game = &kUni2Profile;
		bool m_ready = false;
		uint64_t m_peer = 0;
		uint64_t m_publishedLobby = 0;
		int m_publishedState = -1;
		uint32_t m_lastPublishMs = 0;
		uint64_t m_publishedOwnerLobby = 0;
		int m_publishedOwnerState = -1;
		uint32_t m_lastOwnerPublishMs = 0;

		PacketSlot m_pool[kMaxBatchPackets] = {};
		GekkoNetResult* m_results[kMaxBatchPackets] = {};
		GekkoNetAdapter m_adapter = {};
	};
}
