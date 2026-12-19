#pragma once

#include "Core/Config.h"
#include "Domain/SpectatorStream.h"
#include "Infra/GameOffsets.h"
#include "Infra/GgpoAbi.h"
#include "Session/SessionContext.h"

#include <Addons/AddonApi.h>

#include <cstddef>
#include <cstdint>

namespace GekkoAddon::Session
{
	struct ReadoutState;

	class HybridSpectatorSession
	{
	public:
		// Constructed in-place inside the game's SpectatorBackend allocation.
		const void* m_vtable = nullptr;

		HybridSpectatorSession(
			const SessionDependencies& deps,
			const Infra::GgpoCallbacks& callbacks,
			const PendingSessionContext& ctx);
		~HybridSpectatorSession();

		bool QueryStatus(Uni2NetSessionStatus& out) const;
		bool ReadReadout(ReadoutState& out) const;
		bool HasFramesFromHost() const { return m_buffer.ContiguousFrame() >= 0; }
		int PlayFrame() const { return m_buffer.PlayFrame(); }
		int BufferedFrames() const { return m_buffer.BufferedFrames(); }

	private:
		using AdvanceBattleFrameFn = bool (__cdecl*)(int);

		void SendControl(Domain::SpectatorPacketKind kind, int frame) const;
		bool PollSpectator();
		bool StepSync(uint32_t nowMs);
		bool IsWaitingOnVsScreen() const;
		bool IsOnWinDemoScreen() const;
		bool CanRunTurboStep() const;
		void RunTurboCatchUp();
		void MarkRunning();
		void BeginAbortBeforeSync(const char* reason);
		void MarkDisconnected(const char* reason);

		static void ReturnToGameBackend(HybridSpectatorSession* self);

		static bool __stdcall PresentSkipPredicate(void* user);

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
		uint64_t m_localSteamId = 0;
		uint64_t m_hostSteamId = 0;

		Domain::SpectatorViewerBuffer m_buffer;
		bool m_synchronizing = true;
		bool m_abortAfterSync = false;
		bool m_hostDisconnected = false;
		const char* m_abortReason = nullptr;
		int m_disconnectTimeout = 8000;
		uint32_t m_createdMs = 0;
		uint32_t m_syncWaitStartMs = 0;
		uint32_t m_lastJoinReqMs = 0;
		uint32_t m_lastPacketMs = 0;
		uint32_t m_hostLeftMs = 0;
		uint32_t m_abortStartedMs = 0;
		int m_playedFrames = 0;
		int m_skippedPresents = 0;
		AdvanceBattleFrameFn m_fnAdvanceFrame = nullptr;
		bool m_inTurboAdvance = false;
		uint8_t m_rxBuf[2048] = {};
		uint8_t m_description[Core::kMaxDescriptionBytes] = {};
	};

	static_assert(offsetof(HybridSpectatorSession, m_vtable) == 0,
		"HybridSpectatorSession m_vtable must be at offset 0");
	static_assert(sizeof(HybridSpectatorSession) <= Infra::GameOffsets::kSpectatorBackendAllocationBytes,
		"HybridSpectatorSession exceeds SpectatorBackend size");
	static_assert(sizeof(HybridSpectatorSession) <= Infra::MbtlOffsets::kSpectatorBackendAllocationBytes,
		"HybridSpectatorSession exceeds MBTL's SpectatorBackend size");
}
