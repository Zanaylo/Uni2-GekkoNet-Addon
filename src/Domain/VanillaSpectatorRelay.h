#pragma once

#include "Core/Config.h"
#include "Core/InputHistory.h"

#include <cstdint>
#include <vector>

namespace GekkoAddon::Domain
{
	class VanillaSpectatorRelay
	{
	public:
		struct OutPacket
		{
			uint64_t targetSteamId = 0;
			std::vector<uint8_t> bytes;
		};

		static constexpr int kMaxSpectators = Core::kMaxRoomSpectators;
		static constexpr int kSyncRepliesRequired = 5;
		static constexpr int kMaxPendingFrames = 256;
		static constexpr int kMaxBatchFrames = 32;
		static constexpr uint32_t kResendIntervalMs = 50;
		static constexpr uint32_t kTimeoutMs = 8000;
		static constexpr size_t kInputHeaderBytes = 52;
		static constexpr size_t kMaxPayloadBytes = 1024;

		void Reset(uint16_t localMagic, const uint64_t* steamIds, int count, uint32_t nowMs);
		bool Empty() const { return m_count == 0; }
		int ActiveCount() const;
		bool Tracks(uint64_t steamId) const;

		void OnPacket(uint64_t senderSteamId, const uint8_t* data, size_t size, uint32_t nowMs,
			std::vector<OutPacket>& out);
		void Pump(const Core::InputHistory& history, int confirmedFrame, uint32_t nowMs,
			std::vector<OutPacket>& out);
		void BuildDisconnects(std::vector<OutPacket>& out);

	private:
		struct Peer
		{
			uint64_t steamId = 0;
			uint16_t nextSeq = 1;
			uint16_t remoteMagic = 0;
			int syncReplies = 0;
			int nextQueuedFrame = 0;
			int ackedFrame = -1;
			uint32_t lastRecvMs = 0;
			uint32_t lastSendMs = 0;
			bool running = false;
			bool disconnected = false;
			uint8_t lastAckedInput[Core::kTotalInputBytes] = {};
		};

		Peer* Find(uint64_t steamId);
		const Peer* Find(uint64_t steamId) const;
		void PushSimpleReply(Peer& peer, uint8_t type, const uint8_t* fourBytes, std::vector<OutPacket>& out);
		void PushInputPacket(Peer& peer, const Core::InputHistory& history, int confirmedFrame,
			bool disconnectRequested, std::vector<OutPacket>& out);

		uint16_t m_localMagic = 0x474Bu;
		Peer m_peers[kMaxSpectators] = {};
		int m_count = 0;
	};
}
