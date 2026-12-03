#pragma once

#include "Core/Config.h"
#include "Infra/GgpoAbi.h"
#include "Session/SessionContext.h"

#include <Addons/AddonApi.h>
#include <gekkonet.h>

#include <cstddef>
#include <cstdint>

namespace GekkoAddon::Session
{
	struct SpectatorLaunchArgs
	{
		void** outSessionSlot = nullptr;
		Infra::GgpoCallbacks callbacks = {};
		const char* game = nullptr;
		uint32_t numPlayers = 2;
		uint32_t inputSize = Core::kInputBytesPerPlayer;
		uint32_t localPort = 0;
		const char* hostIp = nullptr;
		uint32_t hostPort = 0;
		uint32_t hostSteamLow = 0;
		uint32_t hostSteamHigh = 0;
	};

	class HybridSpectatorSession
	{
	public:
		static constexpr uint32_t kFallbackTimeoutMs = 3500;
		static constexpr unsigned char kBufferFrames = 4;

		const Infra::GgpoSessionVTable* m_vtable = nullptr;

		HybridSpectatorSession(const SessionDependencies& deps, const SpectatorLaunchArgs& args);
		~HybridSpectatorSession();

		bool IsValid() const { return m_gekko != nullptr && m_hostGekkoHandle >= 0; }
		bool QueryStatus(Uni2NetSessionStatus& out) const;

	private:
		void InitializeGekko();
		void ProcessEvents(bool fromUpdate);
		void HandleEvent(const GekkoSessionEvent& ev);
		void FallbackToStockSpectator(const char* reason);

		static void* __fastcall ThunkDtor(void* raw, void*, uint32_t flags);
		static int __fastcall ThunkDoPoll(void* raw, void*, int timeout, int extra);
		static int __fastcall ThunkAddPlayer(void* raw, void*, const Infra::GgpoPlayer* player, int* handle);
		static int __fastcall ThunkAddLocalInput(void* raw, void*, int handle, void* values, int size);
		static int __fastcall ThunkSyncInput(void* raw, void*, void* values, int size, int* disconnectFlags);
		static int __fastcall ThunkIncrementFrame(void* raw, void*);
		static int __fastcall ThunkChat(void* raw, void*, const char* text);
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
		void** m_outSessionSlot = nullptr;
		void* m_fallbackStock = nullptr;
		Infra::GgpoCallbacks m_callbacks = {};
		char m_gameName[32] = {};
		char m_hostIp[64] = {};
		uint32_t m_numPlayers = 2;
		uint32_t m_inputSize = Core::kInputBytesPerPlayer;
		uint32_t m_localPort = 0;
		uint32_t m_hostPort = 0;
		uint32_t m_hostSteamLow = 0;
		uint32_t m_hostSteamHigh = 0;
		uint64_t m_hostSteamId = 0;
		uint32_t m_startedAtMs = 0;

		int m_disconnectTimeout = 8000;
		int m_extraTimeout = 0;
		GekkoSession* m_gekko = nullptr;
		int m_hostGekkoHandle = -1;
		bool m_synchronizing = true;
		bool m_disconnected = false;
		int m_processedPollEvents = 0;
	};

	static_assert(offsetof(HybridSpectatorSession, m_vtable) == 0,
		"HybridSpectatorSession m_vtable must be at offset 0");
}
