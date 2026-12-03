#pragma once

#include <cstddef>
#include <cstdint>

namespace GekkoAddon::Core
{
	constexpr const char* kAddonId = "gekkonet";
	constexpr const char* kConfigSection = "Addon.gekkonet";
	constexpr const char* kKeyEnabled = "Enabled";
	constexpr const char* kKeyShowToast = "ShowToast";
	constexpr const char* kKeyDevUiTest = "DevUiTest";

	constexpr uint32_t kProtocolVersion = 1;
	constexpr uint32_t kWireMagic = 0x544E4B47u;

	constexpr int kMaxSpectators = 7;
	constexpr int kMaxGgpoPlayers = 2 + kMaxSpectators;
	constexpr size_t kInputBytesPerPlayer = 16;
	constexpr size_t kTotalInputBytes = 32;
	constexpr uint32_t kStateBufferBytes = 0x80000;

	struct Config
	{
		bool enabled = true;
		int maxPrediction = 15;
		int inputDelayOverride = -1;
		int runahead = 0;
		// UNI2's 512 KB state buffer contains local-only pointers/fields that always differ at frame 0.
		bool desyncCheck = false;
		bool smoothPacing = true;
		int handshakeTimeoutMs = 1500;
		bool showToast = true;
	};

	enum class FallbackReason : uint8_t
	{
		None = 0,
		Disabled,
		OfflineOrSpectator,
		RoomSpectators,
		LobbyPeerMissingAddon,
		Channel1GgpoTraffic,
		PeerDeclined,
		ProtocolMismatch,
		Timeout,
		InitFailed
	};

	enum class BackendMode : uint8_t
	{
		Idle = 0,
		Negotiating,
		GekkoNet,
		FallbackGgpo
	};

	inline const char* FallbackReasonText(FallbackReason reason)
	{
		switch (reason)
		{
		case FallbackReason::Disabled:
			return "GekkoNet disabled";
		case FallbackReason::OfflineOrSpectator:
			return "offline or spectator";
		case FallbackReason::RoomSpectators:
			return "room spectators present";
		case FallbackReason::LobbyPeerMissingAddon:
			return "opponent does not have GekkoNet";
		case FallbackReason::Channel1GgpoTraffic:
			return "opponent using vanilla GGPO";
		case FallbackReason::PeerDeclined:
			return "opponent declined GekkoNet";
		case FallbackReason::ProtocolMismatch:
			return "GekkoNet version mismatch";
		case FallbackReason::Timeout:
			return "handshake timed out";
		case FallbackReason::InitFailed:
			return "GekkoNet initialization failed";
		default:
			return "none";
		}
	}
}
