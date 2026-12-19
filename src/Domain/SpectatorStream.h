#pragma once

#include "Core/Config.h"
#include "Core/InputHistory.h"

#include <cstdint>
#include <vector>

namespace GekkoAddon::Domain
{
	enum class SpectatorPacketKind : uint8_t
	{
		JoinRequest = 1,
		JoinAccept = 2,
		InputBatch = 3,
		Ack = 4,
		Leave = 5,
		PeerTuning = 6
	};

#pragma pack(push, 1)
	struct SpectatorHeader
	{
		uint32_t magic;
		uint16_t version;
		uint8_t kind;
		uint8_t flags;
		uint64_t senderSteamId;
		int32_t startFrame;
		uint16_t frameCount;
		uint16_t payloadBytes;
	};
#pragma pack(pop)

	enum SpectatorFlags : uint8_t
	{
		kSpectatorFlagCompressed = 1u << 0,
		kSpectatorFlagHasTuning = 1u << 1
	};

	struct SpectatorMatchTuning
	{
		int8_t p1Delay = -1;
		int8_t p1Runahead = -1;
		int8_t p2Delay = -1;
		int8_t p2Runahead = -1;
		uint16_t pingMs = 0;

		bool HasAny() const { return p1Delay >= 0 || p2Delay >= 0; }
		bool operator==(const SpectatorMatchTuning& other) const
		{
			return p1Delay == other.p1Delay && p1Runahead == other.p1Runahead &&
				p2Delay == other.p2Delay && p2Runahead == other.p2Runahead &&
				pingMs == other.pingMs;
		}
		bool operator!=(const SpectatorMatchTuning& other) const { return !(*this == other); }
	};

	class SpectatorCodec
	{
	public:
		static constexpr uint32_t kMagic = 0x50534B47u;
		static constexpr uint16_t kVersion = 1;
		static constexpr int kMaxBatchFrames = 120;
		// Steam splits an unreliable message above its ~1200 byte MTU and drops it whole when one piece is lost.
		static constexpr size_t kMaxEncodedPacketBytes = 1150;

		static bool EncodeBatch(uint64_t senderSteamId, int startFrame, const Core::InputHistory& history,
			int maxConfirmedFrame, int maxFrames, std::vector<uint8_t>& outPacket, int& outEncodedFrames);

		static bool DecodeBatch(const void* data, size_t size, SpectatorHeader& outHeader,
			std::vector<uint8_t>& outRawInputs);

		static SpectatorHeader MakeControl(SpectatorPacketKind kind, uint64_t senderSteamId, int frame);
		static SpectatorHeader MakePeerTuning(uint64_t senderSteamId, int8_t delay, int8_t runahead);
		static bool ParsePeerTuning(const void* data, size_t size, uint64_t& outSender,
			int8_t& outDelay, int8_t& outRunahead);
		static uint16_t PackMatchTuning(const SpectatorMatchTuning& tuning);
		static SpectatorMatchTuning UnpackMatchTuning(uint16_t packed);
		static bool ParseHeader(const void* data, size_t size, SpectatorHeader& outHeader);
	};

	class SpectatorHostStream
	{
	public:
		static constexpr int kMaxViewers = 7;
		static constexpr int kMaxWindowFrames = 1200;
		static constexpr uint32_t kCatchUpIntervalMs = 20;
		static constexpr uint32_t kLiveIntervalMs = 33;
		static constexpr uint32_t kKeepaliveIntervalMs = 3000;
		static constexpr uint32_t kRewindTimeoutMs = 500;
		static constexpr uint32_t kDropTimeoutMs = 15000;
		static constexpr uint32_t kJoinAcceptCooldownMs = 200;

		struct OutPacket
		{
			uint64_t targetSteamId = 0;
			std::vector<uint8_t> bytes;
		};

		void Reset(uint64_t localSteamId);
		void SetMatchTuning(const SpectatorMatchTuning& tuning);
		void AddViewer(uint64_t steamId, uint32_t nowMs);
		void RemoveViewer(uint64_t steamId);
		bool OnPacket(const void* data, size_t size, uint64_t fromSteamId, uint32_t nowMs,
			int confirmedFrame, std::vector<OutPacket>& outReplies);
		void Pump(const Core::InputHistory& history, int confirmedFrame, uint32_t nowMs,
			std::vector<OutPacket>& outPackets);

		int ViewerCount() const { return static_cast<int>(m_viewers.size()); }
		std::vector<uint64_t> ViewerIds() const;
		uint64_t BytesSent() const { return m_bytesSent; }

	private:
		struct Viewer
		{
			uint64_t steamId = 0;
			int ackedFrame = -1;
			int sentThrough = -1;
			uint32_t lastProgressMs = 0;
			uint32_t lastSendMs = 0;
			uint32_t lastRewindMs = 0;
			uint32_t lastAcceptMs = 0;
			bool acceptSent = false;
			bool tuningDirty = false;
		};

		Viewer* Find(uint64_t steamId);
		SpectatorHeader MakeJoinAccept(int confirmedFrame) const;
		static void RewindIfStalled(Viewer& viewer, uint32_t nowMs);

		uint64_t m_localSteamId = 0;
		SpectatorMatchTuning m_matchTuning;
		std::vector<Viewer> m_viewers;
		uint64_t m_bytesSent = 0;
	};

	class SpectatorViewerBuffer
	{
	public:
		static constexpr int kLiveBufferTarget = 10;
		static constexpr int kCatchUpStartBuffer = 24;
		static constexpr int kCatchUpStopBuffer = 10;
		static constexpr int kPresentSkipLead = 30;
		static constexpr uint32_t kAckIntervalMs = 150;

		void Reset(uint64_t localSteamId);
		bool OnPacket(const void* data, size_t size, uint64_t fromSteamId);
		bool PopNextFrame(uint8_t* out32, int& outFrame);
		bool BuildAckIfDue(uint32_t nowMs, SpectatorHeader& outAck);

		bool ReadyToPlay() const;
		bool ShouldCatchUp() const;
		bool ShouldSkipPresent() const;
		int BufferedFrames() const;
		int CatchUpReportFrames() const;
		int ContiguousFrame() const { return m_contiguous; }
		int PlayFrame() const { return m_playFrame; }
		bool HostAccepted() const { return m_accepted; }
		bool HostLeft() const { return m_hostLeft; }
		const SpectatorMatchTuning& MatchTuning() const { return m_matchTuning; }

	private:
		void AdvanceContiguous();

		uint64_t m_localSteamId = 0;
		Core::InputHistory m_history;
		SpectatorMatchTuning m_matchTuning;
		int m_contiguous = -1;
		int m_playFrame = 0;
		int m_hostConfirmed = -1;
		bool m_accepted = false;
		bool m_hostLeft = false;
		bool m_playing = false;
		bool m_catchingUp = false;
		uint32_t m_lastAckMs = 0;
		int m_lastAckedContiguous = -2;
	};
}
