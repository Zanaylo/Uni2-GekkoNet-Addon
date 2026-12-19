#pragma once

#include <cstddef>
#include <cstdint>

namespace GekkoAddon::Core
{
	constexpr const char* kConfigSection = "Addon.gekkonet";
	constexpr const char* kKeyEnabled = "Enabled";
	constexpr const char* kKeyInputDelay = "InputDelay";
	constexpr const char* kKeyRunahead = "Runahead";
	constexpr const char* kKeySaveStride = "SaveStride";
	constexpr const char* kKeyTransportMode = "TransportMode";
	constexpr const char* kKeyPhaseAlign = "PhaseAlign";
	constexpr const char* kKeyRoundDelayAdapt = "RoundDelayAdapt";
	constexpr const char* kKeyShowReadout = "ShowReadout";
	constexpr const char* kKeyShowToast = "ShowToast";
	constexpr const char* kKeyLoopbackTest = "LoopbackTest";
	constexpr const char* kKeyLoopbackRttMs = "LoopbackRttMs";
	constexpr const char* kKeyLoopbackJitterMs = "LoopbackJitterMs";
	constexpr const char* kKeyLoopbackLossPct = "LoopbackLossPct";
	constexpr const char* kKeyLoopbackDriftPpm = "LoopbackDriftPpm";

	constexpr uint32_t kProtocolVersion = 3;
	constexpr uint32_t kWireMagic = 0x544E4B47u;

	constexpr int kMaxRoomSpectators = 7;
	constexpr int kMaxGgpoPlayers = 2 + kMaxRoomSpectators;
	constexpr size_t kMaxDescriptionBytes = 0x280;
	constexpr size_t kInputBytesPerPlayer = 16;
	constexpr size_t kTotalInputBytes = 32;
	// The game's own save_game_state hands the same serializer a 0x100000 buffer and never bounds it.
	constexpr uint32_t kStateBufferBytes = 0x100000;

	constexpr int kAutoInputDelay = -1;
	constexpr int kAutoMax2InputDelay = -2;
	constexpr int kDefaultRunahead = 2;
	constexpr int kAutoSaveStride = 0;
	constexpr int kDefaultSaveStride = 3;

	enum class TransportMode : uint8_t
	{
		Dual = 0,
		Sdr = 1,
		Legacy = 2
	};

	enum class LoopbackMode : uint8_t
	{
		Off = 0,
		Player = 1,
		SpectateHost = 2,
		SpectateViewer = 3
	};

	struct Config
	{
		bool enabled = true;
		int inputDelay = kAutoInputDelay;
		int runahead = kDefaultRunahead;
		bool runaheadAuto = true;
		int saveStride = kDefaultSaveStride;
		TransportMode transportMode = TransportMode::Dual;
		bool phaseAlign = true;
		bool roundDelayAdapt = true;
		bool showReadout = true;
		bool showToast = true;
		LoopbackMode loopbackMode = LoopbackMode::Off;
		int loopbackRttMs = 150;
		int loopbackJitterMs = 10;
		int loopbackLossPct = 1;
		int loopbackDriftPpm = 0;
	};

	enum class FallbackReason : uint8_t
	{
		None = 0,
		Disabled,
		NotOnlineMatch,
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
			return "GekkoNet is off";
		case FallbackReason::NotOnlineMatch:
			return "not an online match";
		case FallbackReason::RoomSpectators:
			return "room has vanilla spectator";
		case FallbackReason::LobbyPeerMissingAddon:
			return "opponent has no GekkoNet";
		case FallbackReason::Channel1GgpoTraffic:
			return "opponent is on GGPO";
		case FallbackReason::PeerDeclined:
			return "opponent declined";
		case FallbackReason::ProtocolMismatch:
			return "different GekkoNet version";
		case FallbackReason::Timeout:
			return "no answer from opponent";
		case FallbackReason::InitFailed:
			return "GekkoNet failed to start";
		default:
			return "none";
		}
	}
}
