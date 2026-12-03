#include "Session/HybridSession.h"

#include "Core/SteamId.h"
#include "Domain/PacingPolicy.h"
#include "Infra/GameMemory.h"
#include "Session/GekkoHelpers.h"

#include <Windows.h>

#include <algorithm>
#include <cstring>

namespace GekkoAddon::Session
{
	const Infra::GgpoSessionVTable HybridSession::kVTable = {
		&HybridSession::ThunkDtor,
		&HybridSession::ThunkDoPoll,
		&HybridSession::ThunkAddPlayer,
		&HybridSession::ThunkAddLocalInput,
		&HybridSession::ThunkSyncInput,
		&HybridSession::ThunkIncrementFrame,
		&HybridSession::ThunkChat,
		&HybridSession::ThunkDisconnectPlayer,
		&HybridSession::ThunkGetNetworkStats,
		&HybridSession::ThunkLogv,
		&HybridSession::ThunkSetFrameDelay,
		&HybridSession::ThunkSetDisconnectTimeout,
		&HybridSession::ThunkSetDisconnectNotifyStart,
		&HybridSession::ThunkSetExtraTimeout,
		&HybridSession::ThunkIsSynchronizing,
		&HybridSession::ThunkOnLoopPoll
	};

	HybridSession::HybridSession(
		const SessionDependencies& deps,
		const Infra::GgpoCallbacks& callbacks,
		const char* game,
		uint32_t localPort,
		uint32_t numPlayers,
		uint32_t inputSize,
		const PendingSessionContext& ctx)
		: m_vtable(&kVTable)
		, m_deps(&deps)
		, m_callbacks(callbacks)
		, m_localPort(localPort)
		, m_numPlayers(numPlayers)
		, m_inputSize(inputSize)
		, m_localSteamId(ctx.localSteamId)
		, m_remoteSteamId(ctx.remoteSteamId)
	{
		strncpy_s(m_gameName, game != nullptr ? game : "battle", _TRUNCATE);

		Infra::ITransport& transport = *m_deps->transport;
		transport.ClearAllowedPeers();
		transport.AddAllowedPeer(m_remoteSteamId);

		for (int i = 0; i < ctx.spectatorCount && i < Core::kMaxSpectators; ++i)
			transport.AddAllowedPeer(ctx.spectators[i]);

		transport.DrainNegotiation();
		transport.DrainGekkoChannel();

		m_nonce = NextSessionNonce();
		m_negotiation.Begin(
			m_localSteamId,
			m_remoteSteamId,
			m_nonce,
			*m_deps->config,
			ctx.lobbyKnowledge,
			GetTickCount());

		if (m_callbacks.beginGame != nullptr)
			m_callbacks.beginGame(m_gameName);

		m_deps->registry->SetActiveP2P(this);
		m_deps->host->Log(UNI2_LOG_INFO, "GekkoNet: negotiating session with %llu (lobby=%d, spectators=%d)",
			static_cast<unsigned long long>(m_remoteSteamId), static_cast<int>(ctx.lobbyKnowledge),
			ctx.spectatorCount);
	}

	HybridSession::~HybridSession()
	{
		m_deps->registry->LockExclusive();
		m_deps->registry->ClearActiveP2PIfMatches(this);
		DestroyGekkoSession(m_gekko, m_localGekkoHandle);
		m_deps->registry->UnlockExclusive();

		m_deps->transport->ClearAllowedPeers();
	}

	int HybridSession::GetConfirmedFrame() const
	{
		if (m_mode != Core::BackendMode::GekkoNet || m_gekko == nullptr || !m_history.IsAllocated())
			return -1;

		const int confirmed = gekko_confirmed_frame(m_gekko);
		return (std::min)(confirmed, m_history.MaxRecordedFrame());
	}

	bool HybridSession::ReadConfirmedInput(int frame, uint8_t* out32) const
	{
		return m_history.Read(frame, GetConfirmedFrame(), out32);
	}

	bool HybridSession::QueryStatus(Uni2NetSessionStatus& out) const
	{
		out = {};
		out.peerSteamId = m_remoteSteamId;
		out.players = 2;
		out.spectators = m_spectatorCount;
		out.synchronizing = m_synchronizing;
		out.isSpectator = false;

		if (m_mode != Core::BackendMode::GekkoNet || m_gekko == nullptr || m_remoteGekkoHandle < 0)
		{
			out.peerState = Infra::kPeerStateSyncing;
			return true;
		}

		out.peerState = m_remoteDisconnected
			? Infra::kPeerStateDisconnected
			: (m_synchronizing ? Infra::kPeerStateSyncing : Infra::kPeerStateRunning);

		ReadNetworkStats(m_gekko, m_remoteGekkoHandle, out.pingMs, out.kbpsSent);
		ReadFrameAdvantage(m_gekko, out.localFramesBehind, out.remoteFramesBehind);
		return true;
	}

	void HybridSession::AddActivePlayers()
	{
		// Add active players in strict playerNum order (1 -> handle 0, 2 -> handle 1)
		// so P1/P2 input slots always match UNI2 regardless of addPlayer() call order.
		int orderedPlayers[2] = { -1, -1 };
		for (int i = 0; i < m_playerCount; ++i)
		{
			const Infra::GgpoPlayer& p = m_players[i];
			if (p.type == Infra::kGgpoPlayerTypeSpectator)
				continue;

			const int slot = (p.playerNum == 1) ? 0 : (p.playerNum == 2 ? 1 : -1);
			if (slot >= 0 && orderedPlayers[slot] < 0)
				orderedPlayers[slot] = i;
		}

		for (int slot = 0; slot < 2; ++slot)
		{
			const int idx = orderedPlayers[slot];
			if (idx < 0)
				continue;

			const Infra::GgpoPlayer& p = m_players[idx];
			if (p.type == Infra::kGgpoPlayerTypeLocal)
			{
				m_localGekkoHandle = gekko_add_actor(m_gekko, GekkoLocalPlayer, nullptr);
				m_localGgpoHandle = p.playerNum;
				continue;
			}

			uint64_t peerId = Core::CombineSteamId(p.steamLow, p.steamHigh);
			if (peerId == 0)
				peerId = m_remoteSteamId;

			m_deps->transport->AddAllowedPeer(peerId);
			GekkoNetAddress addr = {};
			addr.data = &peerId;
			addr.size = sizeof(peerId);
			m_remoteGekkoHandle = gekko_add_actor(m_gekko, GekkoRemotePlayer, &addr);
			m_remoteGgpoHandle = p.playerNum;
		}
	}

	void HybridSession::AddSpectators()
	{
		for (int i = 0; i < m_playerCount; ++i)
		{
			const Infra::GgpoPlayer& p = m_players[i];
			if (p.type != Infra::kGgpoPlayerTypeSpectator)
				continue;

			const uint64_t peerId = Core::CombineSteamId(p.steamLow, p.steamHigh);
			if (peerId == 0)
				continue;

			m_deps->transport->AddAllowedPeer(peerId);
			GekkoNetAddress specAddr = {};
			specAddr.data = const_cast<uint64_t*>(&peerId);
			specAddr.size = sizeof(peerId);

			if (gekko_add_actor(m_gekko, GekkoSpectator, &specAddr) >= 0)
				++m_spectatorCount;
		}
	}

	void HybridSession::ApplyInitialGekkoSettings()
	{
		const Core::Config& config = *m_deps->config;
		const int effectiveDelay = config.inputDelayOverride >= 0 ? config.inputDelayOverride : m_frameDelay;
		const int clampedDelay = ClampInputDelay(effectiveDelay);
		gekko_set_local_delay(m_gekko, m_localGekkoHandle, static_cast<unsigned char>(clampedDelay));

		if (config.runahead > 0)
		{
			const int clampedRunahead = (std::min)(config.runahead, 2);
			gekko_set_runahead(m_gekko, static_cast<unsigned char>(clampedRunahead));
		}

		const unsigned int timeout = static_cast<unsigned int>(m_disconnectTimeout > 0 ? m_disconnectTimeout : 8000);
		gekko_set_disconnect_timeout(m_gekko, timeout);

		m_deps->host->Log(UNI2_LOG_INFO,
			"GekkoNet: active vs %llu (delay=%df, maxRB=%df, runahead=%df, desync=%d, spectators=%d)",
			static_cast<unsigned long long>(m_remoteSteamId), clampedDelay, m_agreed.maxPrediction,
			config.runahead, m_agreed.desyncCheck ? 1 : 0, m_spectatorCount);
		m_deps->host->ShowToast(config.showToast, UNI2_TOAST_SUCCESS,
			"Active (delay %df, max RB %df)", clampedDelay, m_agreed.maxPrediction);
	}

	bool HybridSession::ActivateGekkoNet(const Domain::NegotiatedParams& agreed)
	{
		GekkoNetAdapter* const adapter = m_deps->transport->Adapter();
		if (adapter == nullptr || !gekko_create(&m_gekko, GekkoGameSession) || m_gekko == nullptr)
			return false;

		m_agreed = agreed;

		GekkoConfig cfg = {};
		cfg.num_players = 2;
		cfg.max_spectators = Core::kMaxSpectators;
		cfg.max_input_prediction_window = static_cast<unsigned char>(agreed.maxPrediction);
		cfg.spectator_delay = 0;
		cfg.input_size = Core::kInputBytesPerPlayer;
		cfg.state_size = Core::kStateBufferBytes;
		cfg.limited_saving = false;
		cfg.desync_detection = agreed.desyncCheck;
		cfg.check_distance = 0;

		gekko_start(m_gekko, &cfg);
		gekko_net_adapter_set(m_gekko, adapter);

		m_spectatorCount = 0;
		m_deps->transport->ClearAllowedPeers();
		AddActivePlayers();
		AddSpectators();

		if (m_localGekkoHandle < 0 || m_remoteGekkoHandle < 0)
		{
			gekko_destroy(&m_gekko);
			m_gekko = nullptr;
			return false;
		}

		m_history.Allocate();
		m_mode = Core::BackendMode::GekkoNet;
		m_processedPollEvents = 0;
		m_synchronizing = true;
		m_remoteConnectedNotified = false;
		m_remoteDisconnected = false;

		ApplyInitialGekkoSettings();
		return true;
	}

	int HybridSession::ResolveLocalGekkoHandle(int ggpoHandle) const
	{
		if (ggpoHandle == m_localGgpoHandle && m_localGekkoHandle >= 0)
			return m_localGekkoHandle;

		return ggpoHandle - 1;
	}

	int HybridSession::ResolveRemoteGekkoHandle(int ggpoHandle) const
	{
		if (ggpoHandle == m_remoteGgpoHandle && m_remoteGekkoHandle >= 0)
			return m_remoteGekkoHandle;

		return ggpoHandle - 1;
	}

	int HybridSession::ResolveDisconnectGekkoHandle(int ggpoHandle) const
	{
		if (ggpoHandle == m_localGgpoHandle && m_localGekkoHandle >= 0)
			return m_localGekkoHandle;

		if (ggpoHandle == m_remoteGgpoHandle && m_remoteGekkoHandle >= 0)
			return m_remoteGekkoHandle;

		return ggpoHandle - 1;
	}

	void HybridSession::HandlePlayerConnected(int connectedHandle)
	{
		if (connectedHandle != m_remoteGekkoHandle)
		{
			m_deps->host->Log(UNI2_LOG_INFO, "GekkoNet: spectator handle %d connected", connectedHandle);
			return;
		}

		if (m_remoteConnectedNotified)
			return;

		m_remoteConnectedNotified = true;
		const int peerHandle = m_remoteGgpoHandle > 0 ? m_remoteGgpoHandle : (connectedHandle + 1);
		FireGgpoEvent(m_callbacks, Infra::kGgpoEventConnected, peerHandle);
		FireGgpoEvent(m_callbacks, Infra::kGgpoEventSynchronized, peerHandle);

		if (m_spectatorCount != 0 || !m_synchronizing)
			return;

		m_synchronizing = false;
		FireGgpoEvent(m_callbacks, Infra::kGgpoEventRunning);
		m_deps->host->Log(UNI2_LOG_INFO, "GekkoNet: peer %llu synchronized, starting battle",
			static_cast<unsigned long long>(m_remoteSteamId));
	}

	void HybridSession::HandleSessionStarted()
	{
		if (!m_synchronizing)
			return;

		if (!m_remoteConnectedNotified)
		{
			m_remoteConnectedNotified = true;
			const int peerHandle = m_remoteGgpoHandle > 0 ? m_remoteGgpoHandle : (m_remoteGekkoHandle + 1);
			FireGgpoEvent(m_callbacks, Infra::kGgpoEventConnected, peerHandle);
			FireGgpoEvent(m_callbacks, Infra::kGgpoEventSynchronized, peerHandle);
		}

		m_synchronizing = false;
		FireGgpoEvent(m_callbacks, Infra::kGgpoEventRunning);
		m_deps->host->Log(UNI2_LOG_INFO, "GekkoNet: session started with %d spectator(s)", m_spectatorCount);
	}

	void HybridSession::HandlePlayerDisconnected(int disconnectedHandle)
	{
		// Spectator drops must never disconnect the active players.
		if (disconnectedHandle != m_remoteGekkoHandle)
		{
			m_deps->host->Log(UNI2_LOG_INFO, "GekkoNet: spectator handle %d disconnected", disconnectedHandle);
			return;
		}

		m_remoteDisconnected = true;

		if (disconnectedHandle >= 0 && disconnectedHandle < 2)
			m_disconnectFlags |= (1 << disconnectedHandle);

		const int peerHandle = m_remoteGgpoHandle > 0 ? m_remoteGgpoHandle : (disconnectedHandle + 1);
		FireGgpoEvent(m_callbacks, Infra::kGgpoEventDisconnected, peerHandle);
		m_deps->host->Log(UNI2_LOG_WARN, "GekkoNet: peer handle %d disconnected", disconnectedHandle + 1);
	}

	void HybridSession::HandleSessionEvent(const GekkoSessionEvent& ev)
	{
		switch (ev.type)
		{
		case GekkoPlayerSyncing:
			if (ev.data.syncing.handle != m_remoteGekkoHandle)
				return;

			FireGgpoEvent(m_callbacks, Infra::kGgpoEventSynchronizing,
				m_remoteGgpoHandle > 0 ? m_remoteGgpoHandle : (ev.data.syncing.handle + 1),
				ev.data.syncing.current, ev.data.syncing.max);
			return;

		case GekkoPlayerConnected:
			HandlePlayerConnected(ev.data.connected.handle);
			return;

		case GekkoSessionStarted:
			HandleSessionStarted();
			return;

		case GekkoPlayerDisconnected:
			HandlePlayerDisconnected(ev.data.disconnected.handle);
			return;

		case GekkoDesyncDetected:
			++m_desyncCount;
			m_deps->host->Log(UNI2_LOG_ERROR, "GekkoNet: DESYNC at frame %d (local=0x%08x remote=0x%08x)",
				ev.data.desynced.frame, ev.data.desynced.local_checksum, ev.data.desynced.remote_checksum);

			if (m_desyncCount == 1)
			{
				m_deps->host->ShowToast(m_deps->config->showToast, UNI2_TOAST_WARNING,
					"Desync detected at frame %d", ev.data.desynced.frame);
			}
			return;

		default:
			return;
		}
	}

	void HybridSession::ProcessSessionEvents(bool fromUpdateSession)
	{
		if (m_gekko == nullptr)
			return;

		int count = 0;
		GekkoSessionEvent** const events = gekko_session_events(m_gekko, &count);
		const int startIndex = fromUpdateSession ? 0 : m_processedPollEvents;

		if (fromUpdateSession)
			m_processedPollEvents = 0;

		for (int i = startIndex; i < count; ++i)
		{
			if (events[i] != nullptr)
				HandleSessionEvent(*events[i]);
		}

		if (!fromUpdateSession)
			m_processedPollEvents = count;
	}

	void HybridSession::ExecuteSave(const GekkoGameEvent::GekkoEventData::GekkoSave& save)
	{
		if (save.state == nullptr || save.state_len == nullptr)
			return;

		uint32_t written = 0;

		if (m_deps->fnSerializeState != nullptr)
		{
			void* dummyPtr = save.state;
			const int bytes = m_deps->fnSerializeState(1, save.state, &dummyPtr);

			if (bytes > 0 && static_cast<uint32_t>(bytes) <= Core::kStateBufferBytes)
			{
				written = static_cast<uint32_t>(bytes);
				const uint32_t savedFrames = m_deps->host->ReadDwordRva(Infra::GameOffsets::kGgpoSavedFrames);
				m_deps->host->WriteDwordRva(Infra::GameOffsets::kGgpoSavedFrames, savedFrames + 1);
			}
		}

		if (written == 0 && m_callbacks.saveGameState != nullptr)
		{
			unsigned char* buf = nullptr;
			int len = 0;
			int checksum = 0;

			if (m_callbacks.saveGameState(&buf, &len, &checksum, save.frame) && buf != nullptr && len > 0)
			{
				written = static_cast<uint32_t>((std::min)(static_cast<uint32_t>(len), Core::kStateBufferBytes));
				memcpy(save.state, buf, written);

				if (m_callbacks.freeBuffer != nullptr)
					m_callbacks.freeBuffer(buf);
			}
		}

		*save.state_len = written;

		if (save.checksum != nullptr)
			*save.checksum = (m_agreed.desyncCheck && written > 0) ? HashStateBytes(save.state, written) : 0u;
	}

	void HybridSession::ExecuteLoad(const GekkoGameEvent::GekkoEventData::GekkoLoad& load)
	{
		if (m_callbacks.loadGameState == nullptr || load.state == nullptr || load.state_len == 0)
			return;

		const int currentNetFrame = static_cast<int>(m_deps->host->ReadDwordRva(Infra::GameOffsets::kNetplayFrame));
		const int framesRolledBack = (std::max)(0, currentNetFrame - (load.frame + 1));
		const uint32_t rollbacksBefore = m_deps->host->ReadDwordRva(Infra::GameOffsets::kRollbackCount);

		m_callbacks.loadGameState(load.state, static_cast<int>(load.state_len), framesRolledBack);

		// load_game_state increments kRollbackCount unconditionally; don't inflate it on runahead rewinds.
		if (framesRolledBack == 0)
			m_deps->host->WriteDwordRva(Infra::GameOffsets::kRollbackCount, rollbacksBefore);
	}

	void HybridSession::RunResimAdvance(const GekkoGameEvent::GekkoEventData::GekkoAdvance& adv)
	{
		CopyBoundedInputs(m_resimInputs, sizeof(m_resimInputs), adv.inputs, adv.input_len);
		m_inResimAdvance = true;

		if (m_callbacks.advanceFrame != nullptr)
			m_callbacks.advanceFrame(0);

		m_inResimAdvance = false;
	}

	void HybridSession::ApplySmoothPacing()
	{
		if (!m_deps->config->smoothPacing || m_gekko == nullptr || m_synchronizing)
			return;

		const uint32_t now = GetTickCount();
		const Domain::PacingDecision decision = Domain::PacingPolicy::Evaluate(
			gekko_frames_ahead(m_gekko), now, m_lastStallMs);

		if (decision.kind == Domain::PacingActionKind::None)
			return;

		if (decision.kind == Domain::PacingActionKind::StallFrame)
		{
			m_lastStallMs = now;
			Infra::GameMemory::TriggerTimeSyncStall(*m_deps->host);
			return;
		}

		Infra::FrameWaitClock clock = {};
		if (!Infra::GameMemory::ReadFrameWaitClock(*m_deps->host, clock))
			return;

		// Shift the frame-wait anchor slightly later so the local 60 Hz clock slows smoothly without dropping a frame.
		const int64_t deltaTicks = Domain::PacingPolicy::ComputeDeltaTicks(decision.nudgeMs, clock.frequency);
		if (deltaTicks > 0)
			Infra::GameMemory::WriteFrameWaitStart(*m_deps->host, clock.startTicks + deltaTicks);
	}

	void HybridSession::PumpNegotiationTraffic()
	{
		Domain::WirePacket pkt = {};
		uint64_t sender = 0;
		const uint32_t now = GetTickCount();

		while (m_deps->transport->ReceiveNegotiation(pkt, sender))
		{
			const Domain::NegotiationStep step = m_negotiation.OnPacket(pkt, sender, now);
			if (step.sendPacket)
				m_deps->transport->SendNegotiation(m_remoteSteamId, step.packet);
		}
	}

	bool HybridSession::TickNegotiation()
	{
		PumpNegotiationTraffic();

		if (m_negotiation.Mode() == Core::BackendMode::Negotiating)
		{
			const bool ch1HasPacket = m_deps->transport->HasChannel1Packet();
			const Domain::NegotiationStep step = m_negotiation.Tick(GetTickCount(), ch1HasPacket);
			if (step.sendPacket)
				m_deps->transport->SendNegotiation(m_remoteSteamId, step.packet);
		}

		if (m_negotiation.Mode() == Core::BackendMode::GekkoNet)
		{
			if (ActivateGekkoNet(m_negotiation.Agreed()))
				return true;

			FallbackToPeer2Peer(this, Core::FallbackReason::InitFailed);
			return false;
		}

		if (m_negotiation.Mode() == Core::BackendMode::FallbackGgpo)
		{
			FallbackToPeer2Peer(this, m_negotiation.Reason());
			return false;
		}

		return true;
	}

	void HybridSession::FallbackToPeer2Peer(HybridSession* self, Core::FallbackReason reason)
	{
		const SessionDependencies* const deps = self->m_deps;
		const Infra::GgpoCallbacks callbacks = self->m_callbacks;
		char gameName[32] = {};
		strncpy_s(gameName, self->m_gameName, _TRUNCATE);
		const uint32_t localPort = self->m_localPort;
		const uint32_t numPlayers = self->m_numPlayers;
		const uint32_t inputSize = self->m_inputSize;
		const int playerCount = self->m_playerCount;
		Infra::GgpoPlayer players[Core::kMaxGgpoPlayers] = {};

		for (int i = 0; i < playerCount && i < Core::kMaxGgpoPlayers; ++i)
			players[i] = self->m_players[i];

		const int delayHandle = self->m_delayHandle;
		const int frameDelay = self->m_frameDelay;
		const int disconnectTimeout = self->m_disconnectTimeout;
		const int disconnectNotify = self->m_disconnectNotifyStart;
		const int extraTimeout = self->m_extraTimeout;
		const uint64_t remoteId = self->m_remoteSteamId;

		deps->host->Log(UNI2_LOG_INFO, "GekkoNet: falling back to vanilla GGPO vs %llu (%s)",
			static_cast<unsigned long long>(remoteId), Core::FallbackReasonText(reason));
		deps->host->ShowToast(deps->config->showToast, UNI2_TOAST_INFO,
			"Fallback to GGPO (%s)", Core::FallbackReasonText(reason));

		void* const rawBlock = self;
		self->~HybridSession();
		memset(rawBlock, 0, sizeof(HybridSession));

		deps->origPeer2PeerCtor(rawBlock, nullptr, const_cast<Infra::GgpoCallbacks*>(&callbacks), gameName,
			localPort, numPlayers, inputSize);

		const Infra::GgpoSessionVTable* const vt = Infra::ReadSessionVTable(rawBlock);
		if (vt == nullptr)
			return;

		if (disconnectTimeout > 0)
			vt->setDisconnectTimeout(rawBlock, nullptr, disconnectTimeout);

		if (disconnectNotify > 0)
			vt->setDisconnectNotifyStart(rawBlock, nullptr, disconnectNotify);

		if (extraTimeout > 0)
			vt->setExtraTimeout(rawBlock, nullptr, extraTimeout);

		for (int i = 0; i < playerCount && i < Core::kMaxGgpoPlayers; ++i)
		{
			int handle = 0;
			vt->addPlayer(rawBlock, nullptr, &players[i], &handle);
		}

		if (delayHandle > 0)
			vt->setFrameDelay(rawBlock, nullptr, delayHandle, frameDelay);

		vt->doPoll(rawBlock, nullptr, 0, 0);
	}

	void* __fastcall HybridSession::ThunkDtor(void* raw, void*, uint32_t flags)
	{
		auto* const self = static_cast<HybridSession*>(raw);
		const Infra::OperatorDeleteSizedFn fnDelete = self->m_deps->fnOperatorDelete;
		self->~HybridSession();

		if ((flags & 1u) != 0 && fnDelete != nullptr)
			fnDelete(raw, Infra::GameOffsets::kPeer2PeerAllocationBytes);

		return raw;
	}

	int __fastcall HybridSession::ThunkDoPoll(void* raw, void*, int, int)
	{
		auto* const self = static_cast<HybridSession*>(raw);

		if (self->m_mode == Core::BackendMode::Negotiating && !self->TickNegotiation())
			return Infra::kGgpoOk;

		if (self->m_mode != Core::BackendMode::GekkoNet || self->m_gekko == nullptr)
			return Infra::kGgpoOk;

		self->PumpNegotiationTraffic();
		try
		{
			gekko_network_poll(self->m_gekko);
			self->ProcessSessionEvents(false);
		}
		catch (...)
		{
		}

		return Infra::kGgpoOk;
	}

	int __fastcall HybridSession::ThunkAddPlayer(void* raw, void*, const Infra::GgpoPlayer* player, int* handle)
	{
		auto* const self = static_cast<HybridSession*>(raw);

		if (player == nullptr || handle == nullptr)
			return Infra::kGgpoErrorInvalidHandle;

		if (self->m_playerCount < Core::kMaxGgpoPlayers)
			self->m_players[self->m_playerCount++] = *player;

		*handle = player->type == Infra::kGgpoPlayerTypeSpectator ? self->m_playerCount : player->playerNum;
		return Infra::kGgpoOk;
	}

	int __fastcall HybridSession::ThunkAddLocalInput(void* raw, void*, int handle, void* values, int size)
	{
		auto* const self = static_cast<HybridSession*>(raw);

		if (self->m_mode != Core::BackendMode::GekkoNet || self->m_gekko == nullptr || self->m_synchronizing)
			return Infra::kGgpoErrorNotSynchronized;

		const int gekkoHandle = self->ResolveLocalGekkoHandle(handle);
		if (values == nullptr || size != static_cast<int>(Core::kInputBytesPerPlayer) ||
			gekkoHandle < 0 || gekkoHandle >= 2)
		{
			return Infra::kGgpoErrorInvalidHandle;
		}

		self->m_eventCount = 0;
		self->m_nextEventIndex = 0;
		self->m_hasLiveInputs = false;

		try
		{
			gekko_add_local_input(self->m_gekko, gekkoHandle, values);
			self->m_events = gekko_update_session(self->m_gekko, &self->m_eventCount);
			self->ProcessSessionEvents(true);
		}
		catch (...)
		{
			return Infra::kGgpoErrorPredictionThreshold;
		}

		bool ranRollbackAdvance = false;

		while (self->m_nextEventIndex < self->m_eventCount)
		{
			GekkoGameEvent* const ev = self->m_events[self->m_nextEventIndex++];
			if (ev == nullptr)
				continue;

			if (ev->type == GekkoSaveEvent)
			{
				self->ExecuteSave(ev->data.save);
				continue;
			}

			if (ev->type == GekkoLoadEvent)
			{
				self->ExecuteLoad(ev->data.load);
				continue;
			}

			if (ev->type != GekkoAdvanceEvent)
				continue;

			const uint32_t recordBytes = static_cast<uint32_t>(
				(std::min)(static_cast<size_t>(ev->data.adv.input_len), Core::kTotalInputBytes));
			self->m_history.Record(ev->data.adv.frame, ev->data.adv.inputs, recordBytes);

			if (ev->data.adv.rolling_back)
			{
				self->RunResimAdvance(ev->data.adv);
				ranRollbackAdvance = true;
				continue;
			}

			if (ranRollbackAdvance && self->m_callbacks.logGameState != nullptr)
				self->m_callbacks.logGameState();

			CopyBoundedInputs(self->m_liveInputs, sizeof(self->m_liveInputs), ev->data.adv.inputs, ev->data.adv.input_len);
			self->m_hasLiveInputs = true;
			return Infra::kGgpoOk;
		}

		if (ranRollbackAdvance && self->m_callbacks.logGameState != nullptr)
			self->m_callbacks.logGameState();

		return Infra::kGgpoErrorPredictionThreshold;
	}

	int __fastcall HybridSession::ThunkSyncInput(void* raw, void*, void* values, int size, int* disconnectFlags)
	{
		auto* const self = static_cast<HybridSession*>(raw);

		if (disconnectFlags != nullptr)
			*disconnectFlags = self->m_disconnectFlags;

		if (values == nullptr || size <= 0)
			return Infra::kGgpoErrorInvalidHandle;

		const size_t copyBytes = (std::min)(static_cast<size_t>(size), Core::kTotalInputBytes);

		if (self->m_inResimAdvance)
		{
			memcpy(values, self->m_resimInputs, copyBytes);
			return Infra::kGgpoOk;
		}

		if (!self->m_hasLiveInputs)
			return Infra::kGgpoErrorNotSynchronized;

		memcpy(values, self->m_liveInputs, copyBytes);
		self->m_hasLiveInputs = false;
		return Infra::kGgpoOk;
	}

	int __fastcall HybridSession::ThunkIncrementFrame(void* raw, void*)
	{
		auto* const self = static_cast<HybridSession*>(raw);

		if (self->m_inResimAdvance || self->m_mode != Core::BackendMode::GekkoNet || self->m_gekko == nullptr)
			return Infra::kGgpoOk;

		while (self->m_nextEventIndex < self->m_eventCount)
		{
			GekkoGameEvent* const ev = self->m_events[self->m_nextEventIndex++];
			if (ev == nullptr)
				continue;

			if (ev->type == GekkoSaveEvent)
			{
				self->ExecuteSave(ev->data.save);
				continue;
			}

			if (ev->type == GekkoLoadEvent)
			{
				self->ExecuteLoad(ev->data.load);
				continue;
			}

			if (ev->type != GekkoAdvanceEvent)
				continue;

			const uint32_t recordBytes = static_cast<uint32_t>(
				(std::min)(static_cast<size_t>(ev->data.adv.input_len), Core::kTotalInputBytes));
			self->m_history.Record(ev->data.adv.frame, ev->data.adv.inputs, recordBytes);
			self->RunResimAdvance(ev->data.adv);
		}

		self->ApplySmoothPacing();
		return Infra::kGgpoOk;
	}

	int __fastcall HybridSession::ThunkChat(void*, void*, const char*)
	{
		return Infra::kGgpoOk;
	}

	int __fastcall HybridSession::ThunkDisconnectPlayer(void* raw, void*, int handle)
	{
		auto* const self = static_cast<HybridSession*>(raw);
		const int gekkoHandle = self->ResolveDisconnectGekkoHandle(handle);

		if (self->m_gekko != nullptr && gekkoHandle >= 0)
			gekko_disconnect_actor(self->m_gekko, gekkoHandle);

		return Infra::kGgpoOk;
	}

	int __fastcall HybridSession::ThunkGetNetworkStats(void* raw, void*, int handle, Infra::GgpoNetworkStats* stats)
	{
		auto* const self = static_cast<HybridSession*>(raw);

		if (stats == nullptr)
			return Infra::kGgpoErrorInvalidHandle;

		memset(stats, 0, sizeof(*stats));

		if (self->m_gekko == nullptr || self->m_mode != Core::BackendMode::GekkoNet)
			return Infra::kGgpoOk;

		const int gekkoHandle = self->ResolveRemoteGekkoHandle(handle);
		if (gekkoHandle < 0)
			return Infra::kGgpoOk;

		ReadNetworkStats(self->m_gekko, gekkoHandle, stats->network.ping, stats->network.kbpsSent);
		ReadFrameAdvantage(self->m_gekko, stats->timesync.localFramesBehind, stats->timesync.remoteFramesBehind);
		return Infra::kGgpoOk;
	}

	int __fastcall HybridSession::ThunkLogv(void*, void*, const char*, void*)
	{
		return Infra::kGgpoOk;
	}

	int __fastcall HybridSession::ThunkSetFrameDelay(void* raw, void*, int handle, int delay)
	{
		auto* const self = static_cast<HybridSession*>(raw);
		self->m_delayHandle = handle;
		self->m_frameDelay = delay;

		if (self->m_gekko == nullptr || self->m_mode != Core::BackendMode::GekkoNet)
			return Infra::kGgpoOk;

		const int gekkoHandle = self->ResolveLocalGekkoHandle(handle);
		if (gekkoHandle < 0 || gekkoHandle >= 2)
			return Infra::kGgpoOk;

		const int effective = self->m_deps->config->inputDelayOverride >= 0
			? self->m_deps->config->inputDelayOverride
			: delay;
		gekko_set_local_delay(self->m_gekko, gekkoHandle, static_cast<unsigned char>(ClampInputDelay(effective)));
		return Infra::kGgpoOk;
	}

	int __fastcall HybridSession::ThunkSetDisconnectTimeout(void* raw, void*, int timeout)
	{
		auto* const self = static_cast<HybridSession*>(raw);
		self->m_disconnectTimeout = timeout;

		if (self->m_gekko != nullptr && timeout > 0)
			gekko_set_disconnect_timeout(self->m_gekko, static_cast<unsigned int>(timeout));

		return Infra::kGgpoOk;
	}

	int __fastcall HybridSession::ThunkSetDisconnectNotifyStart(void* raw, void*, int timeout)
	{
		auto* const self = static_cast<HybridSession*>(raw);
		self->m_disconnectNotifyStart = timeout;
		return Infra::kGgpoOk;
	}

	int __fastcall HybridSession::ThunkSetExtraTimeout(void* raw, void*, int timeout)
	{
		auto* const self = static_cast<HybridSession*>(raw);
		self->m_extraTimeout = timeout;
		return Infra::kGgpoOk;
	}

	bool __fastcall HybridSession::ThunkIsSynchronizing(void* raw, void*)
	{
		auto* const self = static_cast<HybridSession*>(raw);
		return self->m_synchronizing;
	}

	void __fastcall HybridSession::ThunkOnLoopPoll(void*, void*, void*)
	{
	}
}
