#pragma once

#include <cstdint>

namespace GekkoAddon::Infra
{
	class SteamMessagesTransport
	{
	public:
		static constexpr int kGekkoChannel = 0x474C;
		static constexpr int kSpectatorChannel = 0x474D;
		static constexpr int kNegotiationChannel = 0x474B;
		static constexpr int kPresenceChannel = 0x474E;
		static constexpr int kGgpoChannel = 1;

		struct ReceivedMessage
		{
			uint64_t senderSteamId = 0;
			int64_t recvTimeUs = 0;
			uint32_t size = 0;
			uint8_t payload[2048] = {};
		};

		bool Initialize();
		bool IsReady() const { return m_ready; }

		bool Send(uint64_t peerSteamId, const void* data, uint32_t length, int channel) const;
		int Receive(int channel, ReceivedMessage* outMessages, int maxMessages) const;
		void Drain(int channel) const;
		bool TakeAnyFrom(uint64_t peerSteamId, int channel) const;

		int QueryPingMs(uint64_t peerSteamId) const;
		int64_t LocalTimestampUs() const;

	private:
		bool m_ready = false;
	};
}
