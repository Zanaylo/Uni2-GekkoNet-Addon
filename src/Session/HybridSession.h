#pragma once

#include "Core/Config.h"
#include "Core/InputHistory.h"
#include "Domain/AdaptiveTuning.h"
#include "Domain/AutoTuning.h"
#include "Domain/MicroProfiler.h"
#include "Domain/NegotiationProtocol.h"
#include "Domain/PacingPolicy.h"
#include "Domain/PhaseAligner.h"
#include "Domain/RollbackWindow.h"
#include "Domain/SoundRewind.h"
#include "Domain/SpectatorStream.h"
#include "Domain/VanillaSpectatorRelay.h"
#include "Infra/GameOffsets.h"
#include "Infra/GgpoAbi.h"
#include "Session/SessionContext.h"

#include <Addons/AddonApi.h>
#include <gekkonet.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace GekkoAddon::Session
{
	struct ReadoutState
	{
		bool isSpectator = false;
		int inputDelay = 0;
		int rollbackFrames = 0;
		int runaheadFrames = 0;
		int p1Delay = -1;
		int p1Runahead = -1;
		int p2Delay = -1;
		int p2Runahead = -1;
		int matchPingMs = 0;
	};

	class HybridSession
	{
	public:
		// Constructed in-place inside the game's Peer2PeerBackend allocation so fallback can construct stock Peer2PeerBackend in-place.
		const void* m_vtable = nullptr;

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
		bool ReadReadout(ReadoutState& out) const;
		bool IsGekkoActive() const { return m_mode == Core::BackendMode::GekkoNet && m_gekko != nullptr; }

	private:
		struct Stats
		{
			int liveFrames = 0;
			int pacedFrames = 0;
		};

		struct NegotiationTally
		{
			int sent = 0;
			int refused = 0;
			int received = 0;
			uint16_t lastVersion = 0;
			uint8_t lastKind = 0;
			uint64_t lastSender = 0;
			uint64_t lastTarget = 0;
		};

		int PeerGgpoHandle() const;
		int GekkoHandleFor(int ggpoHandle) const;
		int QuerySdrPingMs() const;
		int CurrentMatchPingMs() const;

		void SendAll(const Domain::Outbox& outbox);
		void PumpNegotiation(uint32_t nowMs);
		bool TickNegotiation();
		bool ActivateGekkoNet();
		bool AddActors();
		void ApplyTuning();
		void PollGekko();
		bool IsAuthorizedSpectator(uint64_t senderSteamId) const;
		void SyncSpectatorTuning();
		void QueuePeerTuningBroadcast();
		void PumpGgpoChannel(uint32_t nowMs);
		void PumpSpectators();
		void UpdateAdaptiveState();
		void UpdatePhaseAlignment();

		void ProcessSessionEvents(bool fromUpdateSession);
		void HandleSessionEvent(const GekkoSessionEvent& ev);
		void NotifyPeerSynchronized();
		void MarkRunning();
		void HandlePeerDisconnected();

		bool RunGameEvents(bool stopAtLiveAdvance);
		void CloseSoundRewind();
		uint32_t SerializeState(unsigned char* buffer, int frame) const;
		void ExecuteSave(const GekkoGameEvent::GekkoEventData::GekkoSave& save);
		void ExecuteLoad(const GekkoGameEvent::GekkoEventData::GekkoLoad& load);
		void RunResimAdvance(const GekkoGameEvent::GekkoEventData::GekkoAdvance& adv);
		void TrackRollbacks();
		void LogSummary() const;
		void LogNegotiation() const;

		static void FallbackToPeer2Peer(HybridSession* self, Core::FallbackReason reason);

		static void* __fastcall ThunkDtor(void* raw, void*, uint32_t flags);
		static int __fastcall ThunkDoPoll(void* raw, void*, int timeout, int extra);
		static int __fastcall ThunkAddPlayer(void* raw, void*, const Infra::GgpoPlayer* player, int* handle);
		static int __fastcall ThunkAddPlayerWithSteamId(void* raw, void* edx, const Infra::MbtlGgpoPlayer* player,
			int* handle, const uint64_t* steamId);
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

		template <typename AddPlayer>
		static constexpr Infra::SessionVTableOf<AddPlayer> MakeVTable(AddPlayer addPlayer);
		static const void* VTableFor(const Infra::GameProfile& profile);

		static const Infra::GgpoSessionVTable kVTable;
		static const Infra::GgpoSessionVTableWithSteamId kVTableWithSteamId;

		const SessionDependencies* m_deps = nullptr;
		Core::Config m_config;
		Infra::GgpoCallbacks m_callbacks = {};
		char m_gameName[32] = {};
		uint32_t m_localPort = 0;
		uint32_t m_numPlayers = 2;
		uint32_t m_inputSize = Core::kInputBytesPerPlayer;

		uint64_t m_localSteamId = 0;
		uint64_t m_remoteSteamId = 0;
		uint64_t m_lobbyId = 0;
		uint64_t m_initialSpectators[Core::kMaxRoomSpectators] = {};
		int m_initialSpectatorCount = 0;

		Infra::GgpoPlayer m_players[Core::kMaxGgpoPlayers] = {};
		int m_playerCount = 0;
		int m_delayHandle = 0;
		int m_frameDelay = 0;
		int m_disconnectTimeout = 8000;
		int m_disconnectNotifyStart = 1000;
		int m_extraTimeout = 3000;

		Core::BackendMode m_mode = Core::BackendMode::Negotiating;
		Domain::NegotiationProtocol m_negotiation;
		NegotiationTally m_negotiationTally;
		uint32_t m_createdMs = 0;
		Domain::LinkQuality m_link;
		Domain::Tuning m_tuning;
		int m_effectiveDelay = 0;
		int m_runahead = 0;
		int m_inputDelay = 0;
		int m_saveStride = Core::kDefaultSaveStride;
		uint32_t m_lastRttSampleSeq = 0;
		int m_lastStrideCheckFrame = 0;

		GekkoSession* m_gekko = nullptr;
		int m_localGekkoHandle = -1;
		int m_remoteGekkoHandle = -1;
		int m_localGgpoHandle = -1;
		int m_remoteGgpoHandle = -1;

		bool m_synchronizing = true;
		bool m_peerNotified = false;
		bool m_remoteDisconnected = false;
		bool m_sawOpponentGgpo = false;
		int m_processedPollEvents = 0;
		int m_disconnectFlags = 0;

		uint32_t m_lastRollbackCount = 0;
		uint32_t m_lastStallCount = 0;
		Domain::RollbackWindow m_rollbacks;
		Domain::SoundRewind m_soundRewind;
		Domain::PacingPolicy m_pacer;
		Domain::PhaseAligner m_phaseAligner;
		Domain::AdaptiveTuning m_adaptive;
		Domain::SpectatorHostStream m_spectators;
		std::unique_ptr<Domain::VanillaSpectatorRelay> m_vanillaSpectators;
		mutable Domain::SessionProfile m_profile;
		Stats m_stats;
		Core::InputHistory m_history;
		int m_lastLiveFrame = -1;
		int8_t m_remoteDelay = -1;
		int8_t m_remoteRunahead = -1;
		int m_peerTuningSendsLeft = 0;
		uint32_t m_lastPeerTuningSendMs = 0;
		uint32_t m_lastSpectatorPingSyncMs = 0;
		uint8_t m_spectatorRxBuf[2048] = {};
		std::vector<Domain::SpectatorHostStream::OutPacket> m_spectatorOut;
		std::vector<Domain::VanillaSpectatorRelay::OutPacket> m_vanillaOut;

		GekkoGameEvent** m_events = nullptr;
		int m_eventCount = 0;
		int m_nextEventIndex = 0;
		bool m_hasLiveInputs = false;
		bool m_inResimAdvance = false;
		const unsigned char* m_lastSavedBuffer = nullptr;
		uint32_t m_lastSavedLength = 0;
		uint8_t m_liveInputs[Core::kTotalInputBytes] = {};
		uint8_t m_resimInputs[Core::kTotalInputBytes] = {};
	};

	static_assert(offsetof(HybridSession, m_vtable) == 0, "HybridSession m_vtable must be at offset 0");
	static_assert(sizeof(HybridSession) <= Infra::GameOffsets::kPeer2PeerAllocationBytes,
		"HybridSession exceeds Peer2PeerBackend size");
	static_assert(sizeof(HybridSession) <= Infra::MbtlOffsets::kPeer2PeerAllocationBytes,
		"HybridSession exceeds MBTL's Peer2PeerBackend size");
}
