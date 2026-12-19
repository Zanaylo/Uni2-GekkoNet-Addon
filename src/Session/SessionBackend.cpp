#include "Session/SessionBackend.h"

#include "Core/ConfigReader.h"
#include "Infra/GameMemory.h"
#include "Infra/GameOffsets.h"
#include "Infra/SteamTransport.h"
#include "Session/HybridSpectatorSession.h"
#include "Session/SessionContext.h"
#include "Session/VsScreenSync.h"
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

	using IntroSkipHoldFn = void (__cdecl*)();

	void* g_startSessionTarget = nullptr;
	void* g_peer2PeerCtorTarget = nullptr;
	void* g_introSkipHoldTarget = nullptr;
	IntroSkipHoldFn g_origIntroSkipHold = nullptr;

	bool g_presenceEnabled = true;
	uint32_t g_presenceReadMs = 0;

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
		if (!GekkoAddon::Infra::GameMemory::ReadSessionDescription(*g_deps.host, g_deps.game, holder, desc))
			return;

		if (!g_deps.transport->Initialize())
			return;

#ifdef GEKKONET_ENABLE_LOOPBACK
		const bool loopbackActive = config.loopbackMode != GekkoAddon::Core::LoopbackMode::Off;
		uint64_t localSteamId = loopbackActive
			? GekkoAddon::Infra::LoopbackTransport::kLocalFakeId
			: g_deps.host->GetLocalSteamId();
#else
		const bool loopbackActive = false;
		uint64_t localSteamId = g_deps.host->GetLocalSteamId();
#endif
		if (!loopbackActive && localSteamId == 0)
			localSteamId = GekkoAddon::Infra::SteamTransport::Instance().QueryLocalSteamId();
		const uint64_t lobbyId = GekkoAddon::Infra::GameMemory::ReadLobbyId(*g_deps.host, g_deps.game);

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

			if (!GekkoAddon::Infra::GameMemory::CopySessionDescription(*g_deps.host, g_deps.game, holder,
				g_pending.description))
			{
				return;
			}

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
		g_pending.spectatorCount = 0;
		g_pending.vanillaSpectatorCount = 0;
		for (int i = 0; i < desc.validSpectatorIds; ++i)
		{
			const uint64_t specId = desc.spectatorSteamIds[i];
			const bool hasGekko = loopbackActive ||
				g_deps.transport->QueryLobbyPeer(lobbyId, specId) ==
					GekkoAddon::Domain::LobbyPeerKnowledge::HasGekkoNet;
			if (hasGekko)
				g_pending.spectatorSteamIds[g_pending.spectatorCount++] = specId;
			else
				g_pending.vanillaSpectatorSteamIds[g_pending.vanillaSpectatorCount++] = specId;
		}
	}

	void ReplaceSpectatorSessionInPlace(const GekkoAddon::Session::PendingSessionContext& ctx)
	{
		void* const session = GekkoAddon::Infra::GameMemory::ReadGgpoSession(*g_deps.host, g_deps.game);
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

		// flags = 0 runs ~SpectatorBackend without freeing the block, which the game still owns.
		vt->scalarDeletingDtor(session, nullptr, 0);
		std::memset(session, 0, sizeof(GekkoAddon::Session::HybridSpectatorSession));
		new (session) GekkoAddon::Session::HybridSpectatorSession(g_deps, callbacks, ctx);
	}

	void __fastcall HookedStartSession(void* holder, void* edx)
	{
		g_pending = {};
		PreparePendingSession(holder);
		g_deps.origStartSession(holder, edx);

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

	bool HasActiveGekkoSession()
	{
		GekkoAddon::Session::SharedLock lock(g_registry);
		const GekkoAddon::Session::HybridSession* const active = g_registry.Active();
		return (active != nullptr && active->IsGekkoActive()) || g_registry.ActiveSpectator() != nullptr;
	}

	bool MatchesIntroSkipHoldPrologue(const GekkoAddon::Core::AddonHost& host, uintptr_t targetAddr)
	{
		static constexpr uint8_t kHead[11] = {
			0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8, 0x83, 0xEC, 0x08, 0x80, 0x3D
		};
		uint8_t bytes[16] = {};
		const uintptr_t armedAddr = host.RvaToAddress(GekkoAddon::Infra::GameOffsets::kIntroSkipHoldArmed);
		if (targetAddr == 0 || armedAddr == 0 || !host.ReadMemory(bytes, targetAddr, sizeof(bytes)))
			return false;

		if (std::memcmp(bytes, kHead, sizeof(kHead)) != 0 || bytes[15] != 0x00)
			return false;

		uint32_t encodedAddr = 0;
		std::memcpy(&encodedAddr, bytes + sizeof(kHead), sizeof(encodedAddr));
		return encodedAddr == static_cast<uint32_t>(armedAddr);
	}

	// UNI2 pads online intro-skip fast-forward to a 0.5s black screen; runahead re-triggers it (runahead + 1) times.
	void __cdecl HookedIntroSkipHold()
	{
		if (g_deps.host != nullptr && HasActiveGekkoSession())
		{
			const uint8_t zero = 0;
			g_deps.host->WriteValue(
				g_deps.host->RvaToAddress(GekkoAddon::Infra::GameOffsets::kIntroSkipHoldArmed), zero);
			g_deps.host->WriteValue(
				g_deps.host->RvaToAddress(GekkoAddon::Infra::GameOffsets::kIntroSkipHoldActive), zero);
			return;
		}

		if (g_origIntroSkipHold != nullptr)
			g_origIntroSkipHold();
	}

	void InstallIntroSkipHoldHook(const GekkoAddon::Core::AddonHost& host, const GekkoAddon::Infra::GameBinding& game)
	{
		if (game.profile != &GekkoAddon::Infra::kUni2Profile)
			return;

		const uintptr_t targetAddr = host.RvaToAddress(GekkoAddon::Infra::GameOffsets::kFnIntroSkipHold);
		if (!MatchesIntroSkipHoldPrologue(host, targetAddr))
			return;

		void* const target = reinterpret_cast<void*>(targetAddr);
		if (host.CreateHook(target, reinterpret_cast<void*>(&HookedIntroSkipHold),
			reinterpret_cast<void**>(&g_origIntroSkipHold), "GekkoNet::IntroSkipHold"))
		{
			g_introSkipHoldTarget = target;
		}
	}

	void DisableHooks()
	{
		g_deps.host->SetHookEnabled(g_introSkipHoldTarget, false);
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

		const Infra::GameBinding game = Infra::GameBinding::Resolve(host);
		if (!game.IsComplete())
		{
			host.Log(UNI2_LOG_ERROR,
				"GekkoNet: game signatures did not resolve for %s (start=0x%x ctor=0x%x delete=0x%x session=0x%x)",
				host.GameId(), static_cast<unsigned>(game.startSession), static_cast<unsigned>(game.peer2PeerCtor),
				static_cast<unsigned>(game.operatorDelete), static_cast<unsigned>(game.ggpoSession));
			return false;
		}

		g_deps.game = game;
		g_deps.fnOperatorDelete = reinterpret_cast<Infra::OperatorDeleteSizedFn>(game.operatorDelete);
		g_deps.fnSerializeState = reinterpret_cast<Infra::SerializeBattleStateFn>(game.serializeState);
		g_startSessionTarget = reinterpret_cast<void*>(game.startSession);
		g_peer2PeerCtorTarget = reinterpret_cast<void*>(game.peer2PeerCtor);
		transport.UseGame(*game.profile);

		if (!host.CreateHook(g_startSessionTarget, reinterpret_cast<void*>(&HookedStartSession),
			reinterpret_cast<void**>(&g_deps.origStartSession), "GekkoNet::StartSession"))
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
		InstallIntroSkipHoldHook(host, g_deps.game);
		VsScreenSync::Initialize(host, g_deps.game);
#ifdef GEKKONET_ENABLE_LOOPBACK
		if (game.profile == &Infra::kUni2Profile)
			g_loopbackLauncher.Initialize(host, g_deps.game, &StopLoopbackTransport);
#endif

		host.Log(UNI2_LOG_INFO, "GekkoNet: hooks installed for %s (direct state save %s, game text %s)", host.GameId(),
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

		g_deps.transport->PublishLobbyPresence(
			Infra::GameMemory::ReadLobbyId(*g_deps.host, g_deps.game), g_presenceEnabled);
		VsScreenSync::OnFrame(*g_deps.host, g_deps.game, g_presenceEnabled);
#ifdef GEKKONET_ENABLE_LOOPBACK
		g_loopbackLauncher.OnFrame();
#endif
	}

	void SessionBackend::Shutdown()
	{
		VsScreenSync::Shutdown();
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
		g_startSessionTarget = nullptr;
		g_peer2PeerCtorTarget = nullptr;
		g_introSkipHoldTarget = nullptr;
		g_origIntroSkipHold = nullptr;
	}

	bool SessionBackend::ReadReadout(ReadoutState& out)
	{
		SharedLock lock(g_registry);
		HybridSession* const active = g_registry.Active();
		if (active != nullptr)
			return active->ReadReadout(out);

		HybridSpectatorSession* const spectator = g_registry.ActiveSpectator();
		return spectator != nullptr && spectator->ReadReadout(out);
	}

	bool SessionBackend::HasActiveGekkoSession()
	{
		SharedLock lock(g_registry);
		const HybridSession* const active = g_registry.Active();
		return active != nullptr && active->IsGekkoActive();
	}

	bool SessionBackend::HasSpectatorFrames()
	{
		SharedLock lock(g_registry);
		const HybridSpectatorSession* const spectator = g_registry.ActiveSpectator();
		return spectator != nullptr && spectator->HasFramesFromHost();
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
