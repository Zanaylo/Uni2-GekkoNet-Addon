#pragma once

#include "Core/Config.h"

#include <cstdint>

namespace GekkoAddon::Domain
{
	enum class WireKind : uint8_t
	{
		Hello = 1,
		Accept = 2,
		Decline = 3
	};

	enum WireFlags : uint8_t
	{
		kWireFlagDesyncCheck = 1u << 0
	};

#pragma pack(push, 1)
	struct WirePacket
	{
		uint32_t magic;
		uint16_t version;
		uint8_t kind;
		uint8_t maxPrediction;
		uint8_t flags;
		uint8_t reserved[3];
		uint64_t senderSteamId;
		uint64_t targetSteamId;
		uint32_t nonce;
	};
#pragma pack(pop)

	enum class LobbyPeerKnowledge : uint8_t
	{
		Unknown = 0,
		HasGekkoNet,
		MissingGekkoNet
	};

	struct NegotiatedParams
	{
		int maxPrediction = 8;
		bool desyncCheck = false;
	};

	struct NegotiationStep
	{
		bool sendPacket = false;
		WirePacket packet = {};
		Core::BackendMode mode = Core::BackendMode::Negotiating;
		Core::FallbackReason fallbackReason = Core::FallbackReason::None;
		NegotiatedParams agreed = {};
	};

	class NegotiationProtocol
	{
	public:
		static constexpr uint32_t kResendIntervalMs = 100;
		static constexpr uint32_t kLobbyKnownTimeoutMs = 4500;
		static constexpr int kMinPrediction = 4;
		static constexpr int kMaxPrediction = 15;
		static constexpr int kMinTimeoutMs = 400;
		static constexpr int kMaxTimeoutMs = 5000;

		void Begin(
			uint64_t localSteamId,
			uint64_t remoteSteamId,
			uint32_t nonce,
			const Core::Config& config,
			LobbyPeerKnowledge lobbyKnowledge,
			uint32_t nowMs);

		void Reset();

		NegotiationStep OnPacket(const WirePacket& packet, uint64_t fromSteamId, uint32_t nowMs);
		NegotiationStep Tick(uint32_t nowMs, bool channel1HasTraffic);

		Core::BackendMode Mode() const { return m_mode; }
		Core::FallbackReason Reason() const { return m_fallbackReason; }
		const NegotiatedParams& Agreed() const { return m_agreed; }

		static bool IsValidPacket(const void* data, int size, WirePacket& out);
		static WirePacket MakeDecline(uint64_t localSteamId, uint64_t remoteSteamId, uint32_t nonce);

	private:
		NegotiationStep CurrentStep() const;
		NegotiationStep Fail(Core::FallbackReason reason);
		NegotiationStep HandleHello(const WirePacket& packet, uint32_t nowMs);
		NegotiationStep HandleAccept(const WirePacket& packet);
		WirePacket BuildPacket(WireKind kind) const;
		void ComputeAgreed(uint8_t remoteMaxPrediction, uint8_t remoteFlags);

		Core::BackendMode m_mode = Core::BackendMode::Idle;
		Core::FallbackReason m_fallbackReason = Core::FallbackReason::None;
		NegotiatedParams m_agreed = {};
		uint64_t m_localSteamId = 0;
		uint64_t m_remoteSteamId = 0;
		uint32_t m_nonce = 0;
		int m_localMaxPrediction = 8;
		bool m_localDesyncCheck = false;
		uint32_t m_startedAtMs = 0;
		uint32_t m_lastSendAtMs = 0;
		uint32_t m_timeoutMs = 1500;
		bool m_sentInitial = false;
		bool m_heardHello = false;
		bool m_heardAccept = false;
	};
}
