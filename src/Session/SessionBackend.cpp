#include "Session/SessionBackend.h"

#include "Core/SteamId.h"
#include "Domain/NegotiationProtocol.h"
#include "Infra/GameMemory.h"
#include "Infra/GameOffsets.h"
#include "Infra/GgpoAbi.h"
#include "Session/GekkoHelpers.h"
#include "Session/HybridSession.h"
#include "Session/HybridSpectatorSession.h"
#include "Session/SessionContext.h"

#include <algorithm>
#include <cstring>
#include <new>

namespace
{
	GekkoAddon::Core::Config g_config = {};
	GekkoAddon::Session::SessionRegistry g_registry;
	GekkoAddon::Session::SessionDependencies g_deps = {};
	GekkoAddon::Session::PendingSessionContext g_pending = {};

	GekkoAddon::Infra::StartSessionFn g_origStartSession = nullptr;
	void* g_origSpectatorFactory = nullptr;
	void* g_startSessionTarget = nullptr;
	void* g_peer2PeerCtorTarget = nullptr;
	void* g_spectatorFactoryTarget = nullptr;

	// 0x09e840 takes (ecx=outSession, edx=callbacks, 8 stack args) and returns with plain ret (caller cleans stack).
	__declspec(naked) int __cdecl CallOrigSpectatorFactory(
		void** outSession,
		GekkoAddon::Infra::GgpoCallbacks* callbacks,
		const char* game,
		uint32_t numPlayers,
		uint32_t inputSize,
		uint32_t localPort,
		const char* hostIp,
		uint32_t hostPort,
		uint32_t hostSteamLow,
		uint32_t hostSteamHigh)
	{
		__asm
		{
			push dword ptr [esp + 40]
			push dword ptr [esp + 40]
			push dword ptr [esp + 40]
			push dword ptr [esp + 40]
			push dword ptr [esp + 40]
			push dword ptr [esp + 40]
			push dword ptr [esp + 40]
			push dword ptr [esp + 40]
			mov ecx, dword ptr [esp + 36]
			mov edx, dword ptr [esp + 40]
			call dword ptr [g_origSpectatorFactory]
			add esp, 32
			ret
		}
	}

	bool CollectVerifiedSpectators(
		const GekkoAddon::Infra::SessionDescription& desc,
		uint64_t lobbyId,
		uint64_t (&outIds)[GekkoAddon::Core::kMaxSpectators],
		int& outCount)
	{
		outCount = 0;
		if (desc.localIndex != 0 || desc.spectatorCount <= 0)
			return true;

		const int count = (std::min)(desc.spectatorCount, GekkoAddon::Core::kMaxSpectators);
		for (int i = 0; i < count; ++i)
		{
			uint64_t specId = 0;
			if (!GekkoAddon::Infra::GameMemory::ReadSpectatorSteamId(*g_deps.host, desc.descriptorAddress, i, specId))
				return false;

			if (g_deps.transport->QueryLobbyPeer(lobbyId, specId) != GekkoAddon::Domain::LobbyPeerKnowledge::HasGekkoNet)
				return false;

			outIds[outCount++] = specId;
		}

		return true;
	}

	void PreparePendingSession(void* holder)
	{
		if (!g_config.enabled || g_deps.host == nullptr || g_deps.transport == nullptr)
			return;

		GekkoAddon::Infra::SessionDescription desc = {};
		if (!GekkoAddon::Infra::GameMemory::ReadSessionDescription(*g_deps.host, holder, desc))
			return;

		const bool isOnlineP2P = desc.ggpoPath == 1 && desc.offlineFlag == 0 &&
			(desc.localIndex == 0 || desc.localIndex == 1) && desc.remoteSteamId != 0;
		if (!isOnlineP2P)
			return;

		const uint64_t localSteamId = g_deps.host->GetLocalSteamId();
		const uint64_t lobbyId = GekkoAddon::Infra::GameMemory::ReadLobbyId(*g_deps.host);

		uint64_t specIds[GekkoAddon::Core::kMaxSpectators] = {};
		int validSpectators = 0;
		if (!CollectVerifiedSpectators(desc, lobbyId, specIds, validSpectators))
		{
			const GekkoAddon::Domain::WirePacket decline = GekkoAddon::Domain::NegotiationProtocol::MakeDecline(
				localSteamId, desc.remoteSteamId, GekkoAddon::Session::NextSessionNonce());
			g_deps.transport->SendNegotiation(desc.remoteSteamId, decline);
			g_deps.host->Log(UNI2_LOG_INFO, "GekkoNet: room spectator lacks GekkoNet, using vanilla GGPO");
			g_deps.host->ShowToast(g_config.showToast, UNI2_TOAST_INFO,
				"Fallback to GGPO (spectator has no GekkoNet)");
			return;
		}

		const GekkoAddon::Domain::LobbyPeerKnowledge knowledge =
			g_deps.transport->QueryLobbyPeer(lobbyId, desc.remoteSteamId);
		if (knowledge == GekkoAddon::Domain::LobbyPeerKnowledge::MissingGekkoNet)
		{
			g_deps.host->Log(UNI2_LOG_INFO, "GekkoNet: lobby data shows %llu lacks GekkoNet, using vanilla GGPO",
				static_cast<unsigned long long>(desc.remoteSteamId));
			g_deps.host->ShowToast(g_config.showToast, UNI2_TOAST_INFO,
				"Fallback to GGPO (opponent has no GekkoNet)");
			return;
		}

		if (!g_deps.transport->Initialize())
			return;

		g_pending.armed = true;
		g_pending.localSteamId = localSteamId;
		g_pending.remoteSteamId = desc.remoteSteamId;
		g_pending.lobbyKnowledge = knowledge;
		g_pending.spectatorCount = validSpectators;

		for (int i = 0; i < validSpectators; ++i)
			g_pending.spectators[i] = specIds[i];
	}

	bool CanInterceptSpectator(
		void** outSession,
		GekkoAddon::Infra::GgpoCallbacks* callbacks,
		const char* game,
		uint32_t inputSize,
		uint64_t hostSteamId)
	{
		if (!g_config.enabled || g_deps.host == nullptr || g_deps.transport == nullptr)
			return false;

		if (g_deps.host->IsSpectatorStoreHeld())
			return false;

		if (outSession == nullptr || callbacks == nullptr || game == nullptr)
			return false;

		if (strcmp(game, "battle") != 0 || inputSize != GekkoAddon::Core::kInputBytesPerPlayer || hostSteamId == 0)
			return false;

		if (!g_deps.transport->Initialize())
			return false;

		const uint64_t lobbyId = GekkoAddon::Infra::GameMemory::ReadLobbyId(*g_deps.host);
		return g_deps.transport->QueryLobbyPeer(lobbyId, hostSteamId) ==
			GekkoAddon::Domain::LobbyPeerKnowledge::HasGekkoNet;
	}

	int __cdecl HandleSpectatorFactory(
		void** outSession,
		GekkoAddon::Infra::GgpoCallbacks* callbacks,
		const char* game,
		uint32_t numPlayers,
		uint32_t inputSize,
		uint32_t localPort,
		const char* hostIp,
		uint32_t hostPort,
		uint32_t hostSteamLow,
		uint32_t hostSteamHigh)
	{
		const uint64_t hostSteamId = GekkoAddon::Core::CombineSteamId(hostSteamLow, hostSteamHigh);

		if (CanInterceptSpectator(outSession, callbacks, game, inputSize, hostSteamId))
		{
			GekkoAddon::Session::SpectatorLaunchArgs args = {};
			args.outSessionSlot = outSession;
			args.callbacks = *callbacks;
			args.game = game;
			args.numPlayers = numPlayers;
			args.inputSize = inputSize;
			args.localPort = localPort;
			args.hostIp = hostIp;
			args.hostPort = hostPort;
			args.hostSteamLow = hostSteamLow;
			args.hostSteamHigh = hostSteamHigh;

			auto* const session = new (std::nothrow) GekkoAddon::Session::HybridSpectatorSession(g_deps, args);
			if (session != nullptr && session->IsValid())
			{
				*outSession = session;
				return GekkoAddon::Infra::kGgpoOk;
			}

			delete session;
		}

		return CallOrigSpectatorFactory(outSession, callbacks, game, numPlayers, inputSize, localPort,
			hostIp, hostPort, hostSteamLow, hostSteamHigh);
	}

	__declspec(naked) void HookedSpectatorFactory()
	{
		__asm
		{
			push dword ptr [esp + 32]
			push dword ptr [esp + 32]
			push dword ptr [esp + 32]
			push dword ptr [esp + 32]
			push dword ptr [esp + 32]
			push dword ptr [esp + 32]
			push dword ptr [esp + 32]
			push dword ptr [esp + 32]
			push edx
			push ecx
			call HandleSpectatorFactory
			add esp, 40
			ret
		}
	}

	void __fastcall HookedStartSession(void* holder, void* edx)
	{
		g_pending = {};
		PreparePendingSession(holder);
		g_origStartSession(holder, edx);
		g_pending = {};
	}

	void* __fastcall HookedPeer2PeerCtor(
		void* self,
		void* edx,
		GekkoAddon::Infra::GgpoCallbacks* callbacks,
		const char* game,
		uint32_t localPort,
		uint32_t numPlayers,
		uint32_t inputSize)
	{
		if (!g_pending.armed || self == nullptr || callbacks == nullptr ||
			inputSize != GekkoAddon::Core::kInputBytesPerPlayer)
		{
			return g_deps.origPeer2PeerCtor(self, edx, callbacks, game, localPort, numPlayers, inputSize);
		}

		const GekkoAddon::Session::PendingSessionContext ctx = g_pending;
		g_pending.armed = false;

		return new (self) GekkoAddon::Session::HybridSession(
			g_deps, *callbacks, game, localPort, numPlayers, inputSize, ctx);
	}
}

namespace GekkoAddon::Session
{
	bool SessionBackend::Install(Core::AddonHost& host, Infra::ITransport& transport, const Core::Config& config)
	{
		if (!host.IsBound())
			return false;

		g_config = config;
		g_deps = {};
		g_deps.host = &host;
		g_deps.transport = &transport;
		g_deps.config = &g_config;
		g_deps.registry = &g_registry;
		g_deps.callOrigSpectatorFactory = &CallOrigSpectatorFactory;

		const uintptr_t startSessionAddr = host.SignatureAddress(Infra::GameOffsets::kFnStartSessionFromDescription);
		const uintptr_t ctorAddr = host.SignatureAddress(Infra::GameOffsets::kFnPeer2PeerCtor);
		const uintptr_t spectatorAddr = host.SignatureAddress(Infra::GameOffsets::kFnSpectatorFactory);
		const uintptr_t deleteAddr = host.SignatureAddress(Infra::GameOffsets::kFnOperatorDeleteSized);
		const uintptr_t serializeAddr = host.SignatureAddress(Infra::GameOffsets::kFnSerializeBattleState);

		if (startSessionAddr == 0 || ctorAddr == 0 || deleteAddr == 0)
		{
			host.Log(UNI2_LOG_ERROR, "GekkoNet: required game signatures did not resolve (start=0x%x ctor=0x%x del=0x%x)",
				static_cast<unsigned>(startSessionAddr), static_cast<unsigned>(ctorAddr), static_cast<unsigned>(deleteAddr));
			return false;
		}

		g_deps.fnOperatorDelete = reinterpret_cast<Infra::OperatorDeleteSizedFn>(deleteAddr);
		g_deps.fnSerializeState = reinterpret_cast<Infra::SerializeBattleStateFn>(serializeAddr);
		g_startSessionTarget = reinterpret_cast<void*>(startSessionAddr);
		g_peer2PeerCtorTarget = reinterpret_cast<void*>(ctorAddr);
		g_spectatorFactoryTarget = reinterpret_cast<void*>(spectatorAddr);

		if (!host.CreateHook(g_startSessionTarget, reinterpret_cast<void*>(&HookedStartSession),
			reinterpret_cast<void**>(&g_origStartSession), "GekkoNet::StartSession"))
		{
			host.Log(UNI2_LOG_ERROR, "GekkoNet: failed to hook StartSessionFromDescription");
			return false;
		}

		if (!host.CreateHook(g_peer2PeerCtorTarget, reinterpret_cast<void*>(&HookedPeer2PeerCtor),
			reinterpret_cast<void**>(&g_deps.origPeer2PeerCtor), "GekkoNet::Peer2PeerCtor"))
		{
			host.SetHookEnabled(g_startSessionTarget, false);
			host.Log(UNI2_LOG_ERROR, "GekkoNet: failed to hook Peer2PeerBackend::ctor");
			return false;
		}

		bool spectatorHooked = false;
		if (g_spectatorFactoryTarget != nullptr)
		{
			spectatorHooked = host.CreateHook(g_spectatorFactoryTarget, reinterpret_cast<void*>(&HookedSpectatorFactory),
				&g_origSpectatorFactory, "GekkoNet::SpectatorFactory");
			g_deps.origSpectatorFactoryPtr = g_origSpectatorFactory;
		}

		host.RegisterNetSessionProvider(&SessionBackend::QueryNetSession, nullptr);
		host.RegisterConfirmedInputProvider(
			&SessionBackend::QueryConfirmedFrame,
			&SessionBackend::ReadConfirmedInput,
			nullptr);

		host.Log(UNI2_LOG_INFO, "GekkoNet: hooks installed (zero-copy state=%s, spectator=%s)",
			g_deps.fnSerializeState != nullptr ? "on" : "fallback",
			spectatorHooked ? "on" : "off");
		return true;
	}

	void SessionBackend::UpdateConfig(const Core::Config& config)
	{
		g_config = config;
	}

	void SessionBackend::OnFrame()
	{
		if (g_deps.host == nullptr || g_deps.transport == nullptr)
			return;

		const uint64_t lobbyId = Infra::GameMemory::ReadLobbyId(*g_deps.host);
		g_deps.transport->PublishLobbyPresence(lobbyId, g_config.enabled);
	}

	void SessionBackend::Shutdown()
	{
		if (g_deps.host != nullptr)
		{
			g_deps.host->RegisterNetSessionProvider(nullptr, nullptr);
			g_deps.host->RegisterConfirmedInputProvider(nullptr, nullptr, nullptr);
			g_deps.host->SetHookEnabled(g_spectatorFactoryTarget, false);
			g_deps.host->SetHookEnabled(g_peer2PeerCtorTarget, false);
			g_deps.host->SetHookEnabled(g_startSessionTarget, false);
		}

		g_registry.ClearAll();
		g_deps = {};
		g_pending = {};
		g_origStartSession = nullptr;
		g_origSpectatorFactory = nullptr;
		g_startSessionTarget = nullptr;
		g_peer2PeerCtorTarget = nullptr;
		g_spectatorFactoryTarget = nullptr;
	}

	bool __stdcall SessionBackend::QueryNetSession(uintptr_t sessionPtr, Uni2NetSessionStatus* outStatus, void*)
	{
		if (outStatus == nullptr || sessionPtr == 0)
			return false;

		g_registry.LockShared();
		bool ok = false;

		HybridSession* const active = g_registry.ActiveP2P();
		if (active != nullptr && reinterpret_cast<uintptr_t>(active) == sessionPtr)
		{
			ok = active->QueryStatus(*outStatus);
			g_registry.UnlockShared();
			return ok;
		}

		HybridSpectatorSession* const spec = g_registry.ActiveSpectator();
		if (spec != nullptr && reinterpret_cast<uintptr_t>(spec) == sessionPtr)
			ok = spec->QueryStatus(*outStatus);

		g_registry.UnlockShared();
		return ok;
	}

	int __stdcall SessionBackend::QueryConfirmedFrame(uintptr_t sessionPtr, void*)
	{
		if (sessionPtr == 0)
			return -1;

		g_registry.LockShared();
		int frame = -1;

		HybridSession* const active = g_registry.ActiveP2P();
		if (active != nullptr && reinterpret_cast<uintptr_t>(active) == sessionPtr)
			frame = active->GetConfirmedFrame();

		g_registry.UnlockShared();
		return frame;
	}

	bool __stdcall SessionBackend::ReadConfirmedInput(uintptr_t sessionPtr, int frame, uint8_t* out32, void*)
	{
		if (sessionPtr == 0 || out32 == nullptr)
			return false;

		g_registry.LockShared();
		bool ok = false;

		HybridSession* const active = g_registry.ActiveP2P();
		if (active != nullptr && reinterpret_cast<uintptr_t>(active) == sessionPtr)
			ok = active->ReadConfirmedInput(frame, out32);

		g_registry.UnlockShared();
		return ok;
	}
}
