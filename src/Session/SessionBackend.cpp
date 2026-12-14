#include "Session/SessionBackend.h"

#include "Core/ConfigReader.h"
#include "Domain/NegotiationProtocol.h"
#include "Infra/GameMemory.h"
#include "Infra/GameOffsets.h"
#include "Session/HybridSpectatorSession.h"
#include "Session/SessionContext.h"
#ifdef GEKKONET_ENABLE_LOOPBACK
#include "Infra/LoopbackTransport.h"
#include "Session/LoopbackLauncher.h"
#include "Session/LoopbackPeer.h"
#endif

#include <Windows.h>

#include <cstring>
#include <new>

namespace
{
	constexpr uint32_t kPresenceRefreshMs = 1000;

	GekkoAddon::Session::SessionRegistry g_registry;
	GekkoAddon::Session::SessionDependencies g_deps = {};
	GekkoAddon::Session::PendingSessionContext g_pending = {};
	GekkoAddon::Infra::ITransport* g_primaryTransport = nullptr;
#ifdef GEKKONET_ENABLE_LOOPBACK
	GekkoAddon::Infra::LoopbackTransport g_loopbackTransport;
	GekkoAddon::Session::LoopbackPeer g_loopbackPeer;
	GekkoAddon::Session::LoopbackLauncher g_loopbackLauncher;
#endif

	GekkoAddon::Infra::StartSessionFn g_origStartSession = nullptr;
	void* g_startSessionTarget = nullptr;
	void* g_peer2PeerCtorTarget = nullptr;

	bool g_presenceEnabled = true;
	uint32_t g_presenceReadMs = 0;

	void DeclineRoomWithSpectators(const GekkoAddon::Core::Config& config, uint64_t localSteamId,
		uint64_t remoteSteamId)
	{
		g_deps.transport->SetPeer(remoteSteamId);
		g_deps.transport->SendNegotiation(
			GekkoAddon::Domain::NegotiationProtocol::MakeDecline(localSteamId, remoteSteamId));
		g_deps.transport->SetPeer(0);

		g_deps.host->Log(UNI2_LOG_INFO, "GekkoNet: room has a vanilla spectator, using GGPO");
		g_deps.host->ShowToast(config.showToast, UNI2_TOAST_INFO, "Using GGPO: %s",
			GekkoAddon::Core::FallbackReasonText(GekkoAddon::Core::FallbackReason::RoomSpectators));
	}

	bool AllRoomSpectatorsHaveGekkoNet(uint64_t lobbyId, const GekkoAddon::Infra::SessionDescription& desc)
	{
		if (desc.spectatorCount <= 0)
			return true;

		if (desc.validSpectatorIds < desc.spectatorCount)
			return false;

		for (int i = 0; i < desc.validSpectatorIds; ++i)
		{
			if (g_deps.transport->QueryLobbyPeer(lobbyId, desc.spectatorSteamIds[i]) !=
				GekkoAddon::Domain::LobbyPeerKnowledge::HasGekkoNet)
			{
				return false;
			}
		}

		return true;
	}

#ifdef GEKKONET_ENABLE_LOOPBACK
	void StopLoopbackTransport()
	{
		g_loopbackPeer.Stop();
		g_loopbackTransport.Close();
		if (g_primaryTransport != nullptr)
			g_deps.transport = g_primaryTransport;
	}

	void ActivateTransportFor(const GekkoAddon::Core::Config& config)
	{
		if (config.loopbackMode == GekkoAddon::Core::LoopbackMode::Off)
		{
			StopLoopbackTransport();
			return;
		}

		if (g_loopbackPeer.Start(config, g_loopbackTransport))
		{
			g_deps.transport = &g_loopbackTransport;
			g_deps.host->Log(UNI2_LOG_INFO,
				"GekkoNet: loopback test active (mode %d, rtt=%dms, jitter=%dms, loss=%d%%, drift=%dppm)",
				static_cast<int>(config.loopbackMode), config.loopbackRttMs, config.loopbackJitterMs,
				config.loopbackLossPct, config.loopbackDriftPpm);
		}
		else
		{
			g_deps.transport = g_primaryTransport;
		}
	}
#endif

	void PreparePendingSession(void* holder)
	{
#ifdef GEKKONET_ENABLE_LOOPBACK
		const GekkoAddon::Core::Config* const overrideCfg = g_loopbackLauncher.ActiveConfigOverride();
		const GekkoAddon::Core::Config config = overrideCfg != nullptr
			? *overrideCfg
			: GekkoAddon::Core::ConfigReader::Read(*g_deps.host);
#else
		const GekkoAddon::Core::Config config = GekkoAddon::Core::ConfigReader::Read(*g_deps.host);
#endif
		if (!config.enabled)
			return;

#ifdef GEKKONET_ENABLE_LOOPBACK
		ActivateTransportFor(config);
#endif

		GekkoAddon::Infra::SessionDescription desc = {};
		if (!GekkoAddon::Infra::GameMemory::ReadSessionDescription(*g_deps.host, holder, desc))
			return;

		if (!g_deps.transport->Initialize())
			return;

#ifdef GEKKONET_ENABLE_LOOPBACK
		const bool loopbackActive = config.loopbackMode != GekkoAddon::Core::LoopbackMode::Off;
		const uint64_t localSteamId = loopbackActive
			? GekkoAddon::Infra::LoopbackTransport::kLocalFakeId
			: g_deps.host->GetLocalSteamId();
#else
		const bool loopbackActive = false;
		const uint64_t localSteamId = g_deps.host->GetLocalSteamId();
#endif
		const uint64_t lobbyId = GekkoAddon::Infra::GameMemory::ReadLobbyId(*g_deps.host);

		if (desc.IsOnlineSpectator())
		{
#ifdef GEKKONET_ENABLE_LOOPBACK
			const bool loopbackViewer = config.loopbackMode == GekkoAddon::Core::LoopbackMode::SpectateViewer;
			const GekkoAddon::Domain::LobbyPeerKnowledge hostKnowledge = loopbackViewer
				? GekkoAddon::Domain::LobbyPeerKnowledge::HasGekkoNet
				: g_deps.transport->QueryLobbyPeer(lobbyId, desc.remoteSteamId);
#else
			const GekkoAddon::Domain::LobbyPeerKnowledge hostKnowledge =
				g_deps.transport->QueryLobbyPeer(lobbyId, desc.remoteSteamId);
#endif
			if (hostKnowledge != GekkoAddon::Domain::LobbyPeerKnowledge::HasGekkoNet)
				return;

			g_pending.spectatorArmed = true;
			g_pending.localSteamId = localSteamId;
#ifdef GEKKONET_ENABLE_LOOPBACK
			g_pending.remoteSteamId = loopbackViewer
				? GekkoAddon::Infra::LoopbackTransport::kRemoteFakeId
				: desc.remoteSteamId;
#else
			g_pending.remoteSteamId = desc.remoteSteamId;
#endif
			g_pending.lobbyId = lobbyId;
			g_pending.lobbyKnowledge = hostKnowledge;
			g_pending.config = config;
			return;
		}

		if (!desc.IsOnlinePlayer())
			return;

		if (!loopbackActive && desc.spectatorCount > 0 && !AllRoomSpectatorsHaveGekkoNet(lobbyId, desc))
		{
			DeclineRoomWithSpectators(config, localSteamId, desc.remoteSteamId);
			return;
		}

#ifdef GEKKONET_ENABLE_LOOPBACK
		const uint64_t remoteSteamId = loopbackActive
			? GekkoAddon::Infra::LoopbackTransport::kRemoteFakeId
			: desc.remoteSteamId;
		const GekkoAddon::Domain::LobbyPeerKnowledge knowledge = loopbackActive
			? GekkoAddon::Domain::LobbyPeerKnowledge::HasGekkoNet
			: g_deps.transport->QueryLobbyPeer(lobbyId, remoteSteamId);
#else
		const uint64_t remoteSteamId = desc.remoteSteamId;
		const GekkoAddon::Domain::LobbyPeerKnowledge knowledge =
			g_deps.transport->QueryLobbyPeer(lobbyId, remoteSteamId);
#endif
		if (knowledge == GekkoAddon::Domain::LobbyPeerKnowledge::MissingGekkoNet)
		{
			g_deps.host->Log(UNI2_LOG_INFO, "GekkoNet: %llu has no GekkoNet, using GGPO",
				static_cast<unsigned long long>(remoteSteamId));
			g_deps.host->ShowToast(config.showToast, UNI2_TOAST_INFO, "Using GGPO: %s",
				GekkoAddon::Core::FallbackReasonText(GekkoAddon::Core::FallbackReason::LobbyPeerMissingAddon));
			return;
		}

		g_pending.armed = true;
		g_pending.localSteamId = localSteamId;
		g_pending.remoteSteamId = remoteSteamId;
		g_pending.lobbyId = lobbyId;
		g_pending.lobbyKnowledge = knowledge;
		g_pending.config = config;
		g_pending.spectatorCount = desc.validSpectatorIds;
		for (int i = 0; i < desc.validSpectatorIds; ++i)
			g_pending.spectatorSteamIds[i] = desc.spectatorSteamIds[i];
	}

	void ReplaceSpectatorSessionInPlace(const GekkoAddon::Session::PendingSessionContext& ctx)
	{
		void* const session = GekkoAddon::Infra::GameMemory::ReadGgpoSession(*g_deps.host);
		if (session == nullptr)
			return;

		const GekkoAddon::Infra::GgpoSessionVTable* const vt = GekkoAddon::Infra::ReadSessionVTable(session);
		if (vt == nullptr || vt->scalarDeletingDtor == nullptr)
			return;

		GekkoAddon::Infra::GgpoCallbacks callbacks = {};
		uintptr_t onEventAddr = 0;
		if (!g_deps.host->ReadValue(
			reinterpret_cast<uintptr_t>(session) + GekkoAddon::Infra::GameOffsets::kSpectatorOnEvent, onEventAddr) ||
			onEventAddr == 0)
		{
			return;
		}

		callbacks.onEvent = reinterpret_cast<bool (__cdecl*)(GekkoAddon::Infra::GgpoEvent*)>(onEventAddr);

		// flags = 0 runs ~SpectatorBackend without freeing the 0x2f2c4 block owned by uni2.exe.
		vt->scalarDeletingDtor(session, nullptr, 0);
		std::memset(session, 0, sizeof(GekkoAddon::Session::HybridSpectatorSession));
		new (session) GekkoAddon::Session::HybridSpectatorSession(g_deps, callbacks, ctx);
	}

	void __fastcall HookedStartSession(void* holder, void* edx)
	{
		g_pending = {};
		PreparePendingSession(holder);
		g_origStartSession(holder, edx);

		if (g_pending.spectatorArmed)
		{
			const GekkoAddon::Session::PendingSessionContext ctx = g_pending;
			g_pending.spectatorArmed = false;
			ReplaceSpectatorSessionInPlace(ctx);
		}

		g_pending = {};
	}

	void* __fastcall HookedPeer2PeerCtor(void* self, void* edx, GekkoAddon::Infra::GgpoCallbacks* callbacks,
		const char* game, uint32_t localPort, uint32_t numPlayers, uint32_t inputSize)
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

	void DisableHooks()
	{
		g_deps.host->SetHookEnabled(g_peer2PeerCtorTarget, false);
		g_deps.host->SetHookEnabled(g_startSessionTarget, false);
	}
}

namespace GekkoAddon::Session
{
	bool SessionBackend::Install(Core::AddonHost& host, Infra::ITransport& transport)
	{
		if (!host.IsBound())
			return false;

		g_deps = {};
		g_deps.host = &host;
		g_deps.transport = &transport;
		g_deps.registry = &g_registry;
		g_primaryTransport = &transport;

		const uintptr_t startSessionAddr = host.SignatureAddress(Infra::GameOffsets::kFnStartSessionFromDescription);
		const uintptr_t ctorAddr = host.SignatureAddress(Infra::GameOffsets::kFnPeer2PeerCtor);
		const uintptr_t deleteAddr = host.SignatureAddress(Infra::GameOffsets::kFnOperatorDeleteSized);
		const uintptr_t serializeAddr = host.SignatureAddress(Infra::GameOffsets::kFnSerializeBattleState);

		if (startSessionAddr == 0 || ctorAddr == 0 || deleteAddr == 0)
		{
			host.Log(UNI2_LOG_ERROR, "GekkoNet: game signatures did not resolve (start=0x%x ctor=0x%x delete=0x%x)",
				static_cast<unsigned>(startSessionAddr), static_cast<unsigned>(ctorAddr),
				static_cast<unsigned>(deleteAddr));
			return false;
		}

		g_deps.fnOperatorDelete = reinterpret_cast<Infra::OperatorDeleteSizedFn>(deleteAddr);
		g_deps.fnSerializeState = reinterpret_cast<Infra::SerializeBattleStateFn>(serializeAddr);
		g_startSessionTarget = reinterpret_cast<void*>(startSessionAddr);
		g_peer2PeerCtorTarget = reinterpret_cast<void*>(ctorAddr);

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

		host.RegisterNetSessionProvider(&SessionBackend::QueryNetSession, nullptr);
		host.RegisterConfirmedInputProvider(&SessionBackend::QueryConfirmedFrame,
			&SessionBackend::ReadConfirmedInput, nullptr);
#ifdef GEKKONET_ENABLE_LOOPBACK
		g_loopbackLauncher.Initialize(host, &StopLoopbackTransport);
#endif

		host.Log(UNI2_LOG_INFO, "GekkoNet: hooks installed (direct state save %s, game text %s)",
			g_deps.fnSerializeState != nullptr ? "on" : "off", host.CanDrawGameText() ? "on" : "off");
		return true;
	}

	void SessionBackend::OnFrame()
	{
		if (g_deps.host == nullptr)
			return;

		const uint32_t now = GetTickCount();
		if (g_presenceReadMs == 0 || now - g_presenceReadMs >= kPresenceRefreshMs)
		{
			g_presenceReadMs = now;
			g_presenceEnabled = g_deps.host->GetConfigInt(Core::kConfigSection, Core::kKeyEnabled, 1) != 0;
		}

		g_deps.transport->PublishLobbyPresence(Infra::GameMemory::ReadLobbyId(*g_deps.host), g_presenceEnabled);
#ifdef GEKKONET_ENABLE_LOOPBACK
		g_loopbackLauncher.OnFrame();
#endif
	}

	void SessionBackend::Shutdown()
	{
#ifdef GEKKONET_ENABLE_LOOPBACK
		g_loopbackLauncher.Shutdown();
		StopLoopbackTransport();
#endif

		if (g_deps.host != nullptr)
		{
			g_deps.host->SetDisplayPhaseOffsetNs(0);
			g_deps.host->SetCatchUp(nullptr, nullptr);
			g_deps.host->SetPresentSkip(nullptr, nullptr);
			g_deps.host->RegisterNetSessionProvider(nullptr, nullptr);
			g_deps.host->RegisterConfirmedInputProvider(nullptr, nullptr, nullptr);
			DisableHooks();
		}

		g_registry.LockExclusive();
		g_registry.SetActive(nullptr);
		g_registry.SetActiveSpectator(nullptr);
		g_registry.UnlockExclusive();

		g_deps = {};
		g_primaryTransport = nullptr;
		g_pending = {};
		g_origStartSession = nullptr;
		g_startSessionTarget = nullptr;
		g_peer2PeerCtorTarget = nullptr;
	}

	bool SessionBackend::ReadReadout(ReadoutState& out)
	{
		SharedLock lock(g_registry);
		HybridSession* const active = g_registry.Active();
		return active != nullptr && active->ReadReadout(out);
	}

	bool __stdcall SessionBackend::QueryNetSession(uintptr_t sessionPtr, Uni2NetSessionStatus* outStatus, void*)
	{
		if (outStatus == nullptr || sessionPtr == 0)
			return false;

		SharedLock lock(g_registry);
		HybridSession* const active = g_registry.ActiveMatching(sessionPtr);
		if (active != nullptr)
			return active->QueryStatus(*outStatus);

		HybridSpectatorSession* const spectator = g_registry.ActiveSpectatorMatching(sessionPtr);
		return spectator != nullptr && spectator->QueryStatus(*outStatus);
	}

	int __stdcall SessionBackend::QueryConfirmedFrame(uintptr_t sessionPtr, void*)
	{
		if (sessionPtr == 0)
			return -1;

		SharedLock lock(g_registry);
		HybridSession* const active = g_registry.ActiveMatching(sessionPtr);
		return active != nullptr ? active->GetConfirmedFrame() : -1;
	}

	bool __stdcall SessionBackend::ReadConfirmedInput(uintptr_t sessionPtr, int frame, uint8_t* out32, void*)
	{
		if (sessionPtr == 0 || out32 == nullptr)
			return false;

		SharedLock lock(g_registry);
		HybridSession* const active = g_registry.ActiveMatching(sessionPtr);
		return active != nullptr && active->ReadConfirmedInput(frame, out32);
	}
}
