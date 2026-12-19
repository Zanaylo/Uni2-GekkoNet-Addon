#pragma once

#include "Core/Config.h"
#include "Domain/LinkProbe.h"

#include <cstdint>

namespace GekkoAddon::Domain
{
	enum class WireKind : uint8_t
	{
		Hello = 1,
		Decline = 3,
		Ping = 4,
		Pong = 5,
		Commit = 6
	};

#pragma pack(push, 1)
	struct WirePacket
	{
		uint32_t magic;
		uint16_t version;
		uint8_t kind;
		uint8_t flags;
		uint64_t senderSteamId;
		uint64_t targetSteamId;
		uint32_t stamp;
		uint16_t rttMs;
		uint16_t jitterMs;
		uint8_t samples;
		uint8_t reserved[3];
	};
#pragma pack(pop)

	enum WireFlags : uint8_t
	{
		kWireFlagHaveYourCommit = 1u << 0,
		kWireFlagCapSdr = 1u << 1,
		kWireFlagCapDualPath = 1u << 2,
		kWireFlagCapSubFramePhase = 1u << 3,
		kWireFlagCapSpectatorStream = 1u << 4
	};

	enum class LobbyPeerKnowledge : uint8_t
	{
		Unknown = 0,
		HasGekkoNet,
		MissingGekkoNet
	};

	struct Outbox
	{
		static constexpr int kCapacity = 2;

		int count = 0;
		WirePacket packets[kCapacity] = {};

		void Push(const WirePacket& packet);
	};

	class NegotiationProtocol
	{
	public:
		static constexpr uint32_t kHelloIntervalMs = 50;
		static constexpr uint32_t kPingIntervalMs = 16;
		static constexpr uint32_t kCommitIntervalMs = 50;
		static constexpr int kProbeSamples = 3;
		static constexpr uint32_t kProbeWindowMs = 500;
		static constexpr uint32_t kUnknownPeerTimeoutMs = 2000;
		static constexpr uint32_t kKnownPeerTimeoutMs = 5000;
		static constexpr uint32_t kMaxPlausibleRttMs = 2000;

		void Begin(uint64_t localSteamId, uint64_t remoteSteamId, bool enabled, LobbyPeerKnowledge knowledge,
			uint32_t nowMs);
		void SeedMeasuredPing(int rttMs);

		Outbox OnPacket(const WirePacket& packet, uint64_t fromSteamId, uint32_t nowMs);
		Outbox Tick(uint32_t nowMs, bool channel1HasTraffic);

		Core::BackendMode Mode() const { return m_mode; }
		Core::FallbackReason Reason() const { return m_reason; }
		bool HeardPeer() const { return m_heardPeer; }
		uint8_t PeerCaps() const { return m_peerCaps; }
		LinkQuality LocalLink() const { return m_probe.Measure(); }
		LinkQuality AgreedLink() const { return WorstOf(m_probe.Measure(), m_peerLink); }

		static bool Parse(const void* data, int size, WirePacket& out);
		static WirePacket MakeDecline(uint64_t localSteamId, uint64_t remoteSteamId);

	private:
		bool IsFromPeer(const WirePacket& packet, uint64_t fromSteamId) const;
		bool IsProbing(uint32_t nowMs) const;
		bool IsSendDue(uint32_t nowMs, uint32_t intervalMs) const;
		void MarkSent(uint32_t nowMs);
		void Fail(Core::FallbackReason reason);
		void OnPong(const WirePacket& packet, uint32_t nowMs);
		void OnCommit(const WirePacket& packet);
		void TryFinish();
		WirePacket Build(WireKind kind) const;
		WirePacket BuildCommit() const;

		Core::BackendMode m_mode = Core::BackendMode::Idle;
		Core::FallbackReason m_reason = Core::FallbackReason::None;
		uint64_t m_localSteamId = 0;
		uint64_t m_remoteSteamId = 0;
		uint32_t m_startedAtMs = 0;
		uint32_t m_timeoutMs = kUnknownPeerTimeoutMs;
		uint32_t m_heardAtMs = 0;
		uint32_t m_lastSendAtMs = 0;
		bool m_sentAny = false;
		bool m_heardPeer = false;
		bool m_knownPeer = false;
		bool m_seededPing = false;
		bool m_committed = false;
		bool m_peerCommitted = false;
		LinkProbe m_probe;
		LinkQuality m_peerLink;
		uint8_t m_peerCaps = 0;
	};
}
