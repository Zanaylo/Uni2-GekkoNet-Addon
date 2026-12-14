#pragma once

#include "Infra/ITransport.h"

#include <Windows.h>
#include <winsock2.h>

#include <cstdint>
#include <vector>

namespace GekkoAddon::Infra
{
	struct LoopbackImpairment
	{
		int oneWayMs = 75;
		int jitterMs = 10;
		int lossPct = 1;
	};

	class LoopbackTransport final : public ITransport
	{
	public:
		static constexpr uint64_t kLocalFakeId = 0x011000010000A001ull;
		static constexpr uint64_t kRemoteFakeId = 0x011000010000A002ull;
		static constexpr uint64_t kSpectatorFakeId = 0x011000010000A003ull;

		LoopbackTransport();
		~LoopbackTransport() override;

		bool Bind(uint16_t localPort, uint16_t peerPort, const LoopbackImpairment& impairment);
		void Close();

		bool Initialize() override;
		void PublishLobbyPresence(uint64_t, bool) override {}
		Domain::LobbyPeerKnowledge QueryLobbyPeer(uint64_t, uint64_t) override
		{
			return Domain::LobbyPeerKnowledge::HasGekkoNet;
		}
		bool IsLobbyMember(uint64_t, uint64_t steamId) override
		{
			return steamId == kSpectatorFakeId;
		}

		void SetPeer(uint64_t steamId) override { m_peer = steamId; }
		bool SendNegotiation(const Domain::WirePacket& packet) override;
		bool ReceiveNegotiation(Domain::WirePacket& outPacket, uint64_t& outSender) override;
		void DrainSessionChannels() override;

		bool SendSpectator(uint64_t targetSteamId, const void* data, int length) override;
		bool ReceiveSpectator(void* buffer, uint32_t capacity, uint32_t& outSize, uint64_t& outSender) override;

		int QueryMeasuredPingMs() const override { return m_impairment.oneWayMs * 2; }
		int64_t NowUs() const override;
		bool HasGgpoTraffic() override { return false; }
		GekkoNetAdapter* Adapter() override;

		static LoopbackTransport* ActiveForAdapter();
		void SetActiveForAdapter();

	private:
		static constexpr int kMaxBatchPackets = 64;
		static constexpr uint32_t kMaxPacketBytes = 2048;

		enum class ChannelTag : uint8_t
		{
			Negotiation = 1,
			Gekko = 2,
			Spectator = 3
		};

		struct QueuedPacket
		{
			int64_t deliverAtUs = 0;
			uint64_t senderId = 0;
			ChannelTag tag = ChannelTag::Gekko;
			std::vector<uint8_t> payload;
		};

		struct PacketSlot
		{
			GekkoNetResult result;
			uint64_t steamId;
			uint8_t payload[kMaxPacketBytes];
		};

		bool SendTagged(ChannelTag tag, const void* data, int length);
		void PumpSocket();
		bool ShouldDrop();
		int64_t SampleDelayUs();
		uint64_t NextRng();

		static void AdapterSend(GekkoNetAddress* addr, const char* data, int length);
		static GekkoNetResult** AdapterReceive(int* length);
		static void AdapterFree(void*);

		SOCKET m_socket = INVALID_SOCKET;
		bool m_wsaStarted = false;
		uint16_t m_peerPort = 0;
		uint64_t m_peer = kRemoteFakeId;
		LoopbackImpairment m_impairment;
		uint64_t m_rngState = 0xD1B54A32D192ED03ull;
		bool m_inBurstLoss = false;
		SRWLOCK m_lock = SRWLOCK_INIT;
		std::vector<QueuedPacket> m_pending;

		PacketSlot m_pool[kMaxBatchPackets] = {};
		GekkoNetResult* m_results[kMaxBatchPackets] = {};
		GekkoNetAdapter m_adapter = {};
	};
}
