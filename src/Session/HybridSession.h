#pragma once

#include "Core/Config.h"
#include "Core/InputHistory.h"
#include "Domain/NegotiationProtocol.h"
#include "Infra/GameOffsets.h"
#include "Infra/GgpoAbi.h"
#include "Session/SessionContext.h"

#include <Addons/AddonApi.h>
#include <gekkonet.h>

#include <cstddef>
#include <cstdint>

namespace GekkoAddon::Session
{
	class HybridSession
	{
	public:
		// Constructed in-place inside UNI2's 0x5d890 Peer2PeerBackend allocation so fallback can construct stock Peer2PeerBackend in-place.
		const Infra::GgpoSessionVTable* m_vtable = nullptr;

		HybridSession(
			const SessionDependencies& deps,
			const Infra::GgpoCallbacks& callbacks,
			const char* game,
			uint32_t localPort,
			uint32_t numPlayers,
			uint32_t inputSize,
			const PendingSessionContext& ctx);
		~HybridSession();

		int GetConfirmedFrame() const;
		bool ReadConfirmedInput(int frame, uint8_t* out32) const;
		bool QueryStatus(Uni2NetSessionStatus& out) const;

	private:
		bool ActivateGekkoNet(const Domain::NegotiatedParams& agreed);
		void AddActivePlayers();
		void AddSpectators();
		void ApplyInitialGekkoSettings();

		int ResolveLocalGekkoHandle(int ggpoHandle) const;
		int ResolveRemoteGekkoHandle(int ggpoHandle) const;
		int ResolveDisconnectGekkoHandle(int ggpoHandle) const;

		void ProcessSessionEvents(bool fromUpdateSession);
		void HandleSessionEvent(const GekkoSessionEvent& ev);
		void HandlePlayerConnected(int connectedHandle);
		void HandleSessionStarted();
		void HandlePlayerDisconnected(int disconnectedHandle);

		void ExecuteSave(const GekkoGameEvent::GekkoEventData::GekkoSave& save);
		void ExecuteLoad(const GekkoGameEvent::GekkoEventData::GekkoLoad& load);
		void RunResimAdvance(const GekkoGameEvent::GekkoEventData::GekkoAdvance& adv);
		void ApplySmoothPacing();
		void PumpNegotiationTraffic();
		bool TickNegotiation();

		static void FallbackToPeer2Peer(HybridSession* self, Core::FallbackReason reason);

		static void* __fastcall ThunkDtor(void* raw, void*, uint32_t flags);
		static int __fastcall ThunkDoPoll(void* raw, void*, int timeout, int extra);
		static int __fastcall ThunkAddPlayer(void* raw, void*, const Infra::GgpoPlayer* player, int* handle);
		static int __fastcall ThunkAddLocalInput(void* raw, void*, int handle, void* values, int size);
		static int __fastcall ThunkSyncInput(void* raw, void*, void* values, int size, int* disconnectFlags);
		static int __fastcall ThunkIncrementFrame(void* raw, void*);
		static int __fastcall ThunkChat(void*, void*, const char*);
		static int __fastcall ThunkDisconnectPlayer(void* raw, void*, int handle);
		static int __fastcall ThunkGetNetworkStats(void* raw, void*, int handle, Infra::GgpoNetworkStats* stats);
		static int __fastcall ThunkLogv(void*, void*, const char*, void*);
		static int __fastcall ThunkSetFrameDelay(void* raw, void*, int handle, int delay);
		static int __fastcall ThunkSetDisconnectTimeout(void* raw, void*, int timeout);
		static int __fastcall ThunkSetDisconnectNotifyStart(void* raw, void*, int timeout);
		static int __fastcall ThunkSetExtraTimeout(void* raw, void*, int timeout);
		static bool __fastcall ThunkIsSynchronizing(void* raw, void*);
		static void __fastcall ThunkOnLoopPoll(void*, void*, void*);

		static const Infra::GgpoSessionVTable kVTable;

		const SessionDependencies* m_deps = nullptr;
		Infra::GgpoCallbacks m_callbacks = {};
		char m_gameName[32] = {};
		uint32_t m_localPort = 0;
		uint32_t m_numPlayers = 2;
		uint32_t m_inputSize = Core::kInputBytesPerPlayer;

		uint64_t m_localSteamId = 0;
		uint64_t m_remoteSteamId = 0;
		uint32_t m_nonce = 0;

		Infra::GgpoPlayer m_players[Core::kMaxGgpoPlayers] = {};
		int m_playerCount = 0;
		int m_spectatorCount = 0;
		int m_delayHandle = 0;
		int m_frameDelay = 0;
		int m_disconnectTimeout = 8000;
		int m_disconnectNotifyStart = 1000;
		int m_extraTimeout = 3000;

		Core::BackendMode m_mode = Core::BackendMode::Negotiating;
		Domain::NegotiationProtocol m_negotiation = {};
		Domain::NegotiatedParams m_agreed = {};
		GekkoSession* m_gekko = nullptr;
		int m_localGekkoHandle = -1;
		int m_remoteGekkoHandle = -1;
		int m_localGgpoHandle = -1;
		int m_remoteGgpoHandle = -1;

		bool m_synchronizing = true;
		bool m_remoteConnectedNotified = false;
		bool m_remoteDisconnected = false;
		int m_processedPollEvents = 0;
		int m_disconnectFlags = 0;
		int m_desyncCount = 0;
		uint32_t m_lastStallMs = 0;

		Core::InputHistory m_history;

		GekkoGameEvent** m_events = nullptr;
		int m_eventCount = 0;
		int m_nextEventIndex = 0;
		bool m_hasLiveInputs = false;
		bool m_inResimAdvance = false;
		uint8_t m_liveInputs[Core::kTotalInputBytes] = {};
		uint8_t m_resimInputs[Core::kTotalInputBytes] = {};
	};

	static_assert(offsetof(HybridSession, m_vtable) == 0, "HybridSession m_vtable must be at offset 0");
	static_assert(sizeof(HybridSession) <= Infra::GameOffsets::kPeer2PeerAllocationBytes,
		"HybridSession exceeds Peer2PeerBackend size");
}
