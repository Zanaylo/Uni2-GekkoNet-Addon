#include "Session/HybridSession.h"

#include "Domain/PacingPolicy.h"
#include "Infra/Clock.h"
#include "Infra/GameMemory.h"
#include "Infra/GgpoPlayers.h"
#include "Session/GekkoHelpers.h"

#include <algorithm>
#include <cstring>

namespace
{
	constexpr unsigned int kDefaultDisconnectTimeoutMs = 8000;
	constexpr int kPlayerCount = 2;
	constexpr int kStrideReevalFrames = 180;
	constexpr int kMaxNegotiationPacketsPerPoll = 16;
	constexpr int kMaxSpectatorPacketsPerPoll = 32;
	// Leave travels unreliably and the session is gone right after; a viewer that misses it waits out its 15 s timeout.
	constexpr int kLeaveRepeats = 3;
	constexpr int kPeerTuningRepeats = 4;
	constexpr uint32_t kPeerTuningRetryMs = 250;
	constexpr uint32_t kSpectatorPingSyncMs = 2000;
	constexpr uint32_t kRecentPeerRttTtlMs = 120000;

	struct RecentPeerRtt
	{
		uint64_t steamId = 0;
		int rttMs = 0;
		uint32_t savedMs = 0;
	};

	RecentPeerRtt g_recentPeerRtt = {};

	int ReadRecentPeerRttMs(uint64_t peerSteamId, uint32_t nowMs)
	{
		if (peerSteamId == 0 || g_recentPeerRtt.steamId != peerSteamId || g_recentPeerRtt.rttMs <= 0)
			return -1;

		return nowMs - g_recentPeerRtt.savedMs <= kRecentPeerRttTtlMs ? g_recentPeerRtt.rttMs : -1;
	}

	void SaveRecentPeerRttMs(uint64_t peerSteamId, int rttMs, uint32_t nowMs)
	{
		if (peerSteamId == 0 || rttMs <= 0 || rttMs > 2000)
			return;

		g_recentPeerRtt = { peerSteamId, rttMs, nowMs };
	}

	const char* TransportModeText(GekkoAddon::Core::TransportMode mode)
	{
		switch (mode)
		{
		case GekkoAddon::Core::TransportMode::Sdr:
			return "sdr";
		case GekkoAddon::Core::TransportMode::Legacy:
			return "legacy";
		default:
			return "dual";
		}
	}
}

namespace GekkoAddon::Session
{
	template <typename AddPlayer>
	constexpr Infra::SessionVTableOf<AddPlayer> HybridSession::MakeVTable(AddPlayer addPlayer)
	{
		return {
			&HybridSession::ThunkDtor,
			&HybridSession::ThunkDoPoll,
			addPlayer,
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
	}

	const Infra::GgpoSessionVTable HybridSession::kVTable =
		HybridSession::MakeVTable<Infra::AddPlayerFn>(&HybridSession::ThunkAddPlayer);
	const Infra::GgpoSessionVTableWithSteamId HybridSession::kVTableWithSteamId =
		HybridSession::MakeVTable<Infra::AddPlayerWithSteamIdFn>(&HybridSession::ThunkAddPlayerWithSteamId);

	const void* HybridSession::VTableFor(const Infra::GameProfile& profile)
	{
		return profile.addPlayerTakesSteamId
			? static_cast<const void*>(&kVTableWithSteamId)
			: static_cast<const void*>(&kVTable);
	}

	HybridSession::HybridSession(
		const SessionDependencies& deps,
		const Infra::GgpoCallbacks& callbacks,
		const char* game,
		uint32_t localPort,
		uint32_t numPlayers,
		uint32_t inputSize,
		const PendingSessionContext& ctx)
		: m_vtable(VTableFor(*deps.game.profile))
		, m_deps(&deps)
		, m_config(ctx.config)
		, m_callbacks(callbacks)
		, m_localPort(localPort)
		, m_numPlayers(numPlayers)
		, m_inputSize(inputSize)
		, m_localSteamId(ctx.localSteamId)
		, m_remoteSteamId(ctx.remoteSteamId)
		, m_lobbyId(ctx.lobbyId)
	{
		strncpy_s(m_gameName, game != nullptr ? game : "battle", _TRUNCATE);

		m_initialSpectatorCount = (std::min)(ctx.spectatorCount, Core::kMaxRoomSpectators);
		for (int i = 0; i < m_initialSpectatorCount; ++i)
			m_initialSpectators[i] = ctx.spectatorSteamIds[i];

		const int vanillaCount = (std::min)(ctx.vanillaSpectatorCount, Core::kMaxRoomSpectators);
		if (vanillaCount > 0)
		{
			m_vanillaSpectators = std::make_unique<Domain::VanillaSpectatorRelay>();
			const uint32_t nowMs = Infra::Clock::NowMs();
			const uint16_t magic = static_cast<uint16_t>(((nowMs ^ static_cast<uint32_t>(m_localSteamId)) & 0xFFFFu) | 1u);
			m_vanillaSpectators->Reset(magic, ctx.vanillaSpectatorSteamIds, vanillaCount, nowMs);
		}

		m_deps->transport->SetTransportMode(m_config.transportMode);
		m_deps->transport->SetPeer(m_remoteSteamId);
		m_deps->transport->DrainSessionChannels();
		m_createdMs = Infra::Clock::NowMs();
		m_negotiation.Begin(m_localSteamId, m_remoteSteamId, m_config.enabled, ctx.lobbyKnowledge, m_createdMs);
		int measuredPing = m_config.transportMode != Core::TransportMode::Legacy
			? m_deps->transport->QueryMeasuredPingMs()
			: -1;
		// Steam SDR briefly spikes while idle on post-match screens; keep the recent match median on rematches.
		if (const int recentPing = ReadRecentPeerRttMs(m_remoteSteamId, m_createdMs); recentPing > 0)
			measuredPing = measuredPing > 0 ? (std::min)(measuredPing, recentPing) : recentPing;
		if (measuredPing > 0)
			m_negotiation.SeedMeasuredPing(measuredPing);
		SendAll(m_negotiation.Tick(m_createdMs, false));

		if (m_callbacks.beginGame != nullptr)
			m_callbacks.beginGame(m_gameName);

		m_deps->registry->SetActive(this);
		m_deps->host->Log(UNI2_LOG_INFO, "GekkoNet: negotiating with %llu (lobby knowledge %d, transport %s)",
			static_cast<unsigned long long>(m_remoteSteamId), static_cast<int>(ctx.lobbyKnowledge),
			TransportModeText(m_config.transportMode));
	}

	HybridSession::~HybridSession()
	{
		m_deps->host->SetDisplayPhaseOffsetNs(0);

		const int confirmed = GetConfirmedFrame();
		const Domain::SpectatorHeader leaveHdr =
			Domain::SpectatorCodec::MakeControl(Domain::SpectatorPacketKind::Leave, m_localSteamId, confirmed);
		std::vector<uint64_t> recipients = m_spectators.ViewerIds();
		for (int i = 0; i < m_initialSpectatorCount; ++i)
		{
			const uint64_t id = m_initialSpectators[i];
			if (id != 0 && std::find(recipients.begin(), recipients.end(), id) == recipients.end())
				recipients.push_back(id);
		}
		for (int repeat = 0; repeat < kLeaveRepeats; ++repeat)
		{
			for (uint64_t viewerId : recipients)
				m_deps->transport->SendSpectator(viewerId, &leaveHdr, static_cast<int>(sizeof(leaveHdr)));
		}

		if (m_vanillaSpectators)
		{
			std::vector<Domain::VanillaSpectatorRelay::OutPacket> disconnects;
			for (int repeat = 0; repeat < kLeaveRepeats; ++repeat)
			{
				disconnects.clear();
				m_vanillaSpectators->BuildDisconnects(disconnects);
				for (const auto& pkt : disconnects)
				{
					m_deps->transport->SendGgpo(
						pkt.targetSteamId, pkt.bytes.data(), static_cast<int>(pkt.bytes.size()));
				}
			}
		}

		if (const double medianRtt = m_adaptive.MedianRttMs(); medianRtt > 0.0)
			SaveRecentPeerRttMs(m_remoteSteamId, static_cast<int>(medianRtt + 0.5), Infra::Clock::NowMs());

		LogSummary();
		CloseSoundRewind();

		m_deps->registry->LockExclusive();
		m_deps->registry->ClearActiveIfMatches(this);
		DestroyGekkoSession(m_gekko, m_localGekkoHandle);
		m_deps->registry->UnlockExclusive();

		m_deps->transport->SetPeer(0);
	}

	int HybridSession::GetConfirmedFrame() const
	{
		if (!IsGekkoActive() || !m_history.IsAllocated())
			return -1;

		return (std::min)(m_history.MaxRecordedFrame(), m_lastLiveFrame);
	}

	bool HybridSession::ReadConfirmedInput(int frame, uint8_t* out32) const
	{
		return m_history.Read(frame, GetConfirmedFrame(), out32);
	}

	bool HybridSession::QueryStatus(Uni2NetSessionStatus& out) const
	{
		out = {};
		out.peerSteamId = m_remoteSteamId;
		out.players = kPlayerCount;
		out.spectators = m_spectators.ViewerCount() + (m_vanillaSpectators ? m_vanillaSpectators->ActiveCount() : 0);
		out.synchronizing = m_synchronizing;
		out.peerState = Infra::kPeerStateSyncing;

		if (!IsGekkoActive() || m_remoteGekkoHandle < 0)
			return true;

		if (m_remoteDisconnected)
			out.peerState = Infra::kPeerStateDisconnected;
		else if (!m_synchronizing)
			out.peerState = Infra::kPeerStateRunning;

		ReadNetworkStats(m_gekko, m_remoteGekkoHandle, out.pingMs, out.kbpsSent);
		if (out.pingMs <= 0)
		{
			if (const int sdrPing = QuerySdrPingMs(); sdrPing > 0)
				out.pingMs = sdrPing;
		}
		ReadFrameAdvantage(m_gekko, out.localFramesBehind, out.remoteFramesBehind);
		return true;
	}

	int HybridSession::QuerySdrPingMs() const
	{
		if (m_config.transportMode == Core::TransportMode::Legacy)
			return -1;

		return m_deps->transport->QueryMeasuredPingMs();
	}

	bool HybridSession::ReadReadout(ReadoutState& out) const
	{
		if (!m_config.showReadout || !IsGekkoActive() || m_synchronizing)
			return false;

		out = {};
		out.inputDelay = m_effectiveDelay;
		out.rollbackFrames = m_rollbacks.Max();
		out.runaheadFrames = m_runahead;
		out.matchPingMs = CurrentMatchPingMs();
		return true;
	}

	int HybridSession::CurrentMatchPingMs() const
	{
		int pingMs = m_link.rttMs;
		if (m_gekko != nullptr)
		{
			const float liveRtt = gekko_live_rtt_ms(m_gekko);
			if (liveRtt > 0.0f)
				pingMs = static_cast<int>(liveRtt + 0.5f);
		}
		return std::clamp(pingMs, 0, 9999);
	}

	int HybridSession::PeerGgpoHandle() const
	{
		return m_remoteGgpoHandle > 0 ? m_remoteGgpoHandle : m_remoteGekkoHandle + 1;
	}

	int HybridSession::GekkoHandleFor(int ggpoHandle) const
	{
		if (ggpoHandle == m_localGgpoHandle)
			return m_localGekkoHandle;

		if (ggpoHandle == m_remoteGgpoHandle)
			return m_remoteGekkoHandle;

		return -1;
	}

	void HybridSession::SendAll(const Domain::Outbox& outbox)
	{
		for (int i = 0; i < outbox.count; ++i)
		{
			const bool accepted = m_deps->transport->SendNegotiation(outbox.packets[i]);
			++(accepted ? m_negotiationTally.sent : m_negotiationTally.refused);
		}
	}

	void HybridSession::PumpNegotiation(uint32_t nowMs)
	{
		Domain::WirePacket packet = {};
		uint64_t sender = 0;

		for (int n = 0; n < kMaxNegotiationPacketsPerPoll; ++n)
		{
			if (!m_deps->transport->ReceiveNegotiation(packet, sender))
				break;

			++m_negotiationTally.received;
			m_negotiationTally.lastVersion = packet.version;
			m_negotiationTally.lastKind = packet.kind;
			m_negotiationTally.lastSender = packet.senderSteamId;
			m_negotiationTally.lastTarget = packet.targetSteamId;
			SendAll(m_negotiation.OnPacket(packet, sender, nowMs));
		}
	}

	bool HybridSession::TickNegotiation()
	{
		const uint32_t now = Infra::Clock::NowMs();
		PumpNegotiation(now);
		PumpGgpoChannel(now);
		SendAll(m_negotiation.Tick(now, m_sawOpponentGgpo));

		if (m_negotiation.Mode() == Core::BackendMode::FallbackGgpo)
		{
			FallbackToPeer2Peer(this, m_negotiation.Reason());
			return false;
		}

		if (m_negotiation.Mode() != Core::BackendMode::GekkoNet)
			return true;

		if (ActivateGekkoNet())
			return true;

		FallbackToPeer2Peer(this, Core::FallbackReason::InitFailed);
		return false;
	}

	bool HybridSession::AddActors()
	{
		const Infra::GgpoPlayer* bySlot[kPlayerCount] = {};
		for (int i = 0; i < m_playerCount; ++i)
		{
			const Infra::GgpoPlayer& player = m_players[i];
			const int slot = player.playerNum - 1;
			if (player.type == Infra::kGgpoPlayerTypeSpectator || slot < 0 || slot >= kPlayerCount)
				continue;

			if (bySlot[slot] == nullptr)
				bySlot[slot] = &player;
		}

		// GekkoNet hands out handles in the order actors are added; adding by playerNum keeps P1/P2 input slots aligned with UNI2.
		for (const Infra::GgpoPlayer* player : bySlot)
		{
			if (player == nullptr)
				return false;

			if (player->type == Infra::kGgpoPlayerTypeLocal)
			{
				m_localGekkoHandle = gekko_add_actor(m_gekko, GekkoLocalPlayer, nullptr);
				m_localGgpoHandle = player->playerNum;
				continue;
			}

			GekkoNetAddress address = {};
			address.data = &m_remoteSteamId;
			address.size = sizeof(m_remoteSteamId);
			m_remoteGekkoHandle = gekko_add_actor(m_gekko, GekkoRemotePlayer, &address);
			m_remoteGgpoHandle = player->playerNum;
		}

		return m_localGekkoHandle >= 0 && m_remoteGekkoHandle >= 0;
	}

	bool HybridSession::ActivateGekkoNet()
	{
		GekkoNetAdapter* const adapter = m_deps->transport->Adapter();
		if (adapter == nullptr || !gekko_create(&m_gekko, GekkoGameSession) || m_gekko == nullptr)
			return false;

		m_link = m_negotiation.AgreedLink();
		m_tuning = Domain::AutoTuning::ForLink(m_link);
		m_effectiveDelay = Domain::AutoTuning::ResolveDelay(m_config.inputDelay, m_tuning, m_link);
		m_tuning.predictionWindow = Domain::AutoTuning::ResolvePredictionWindow(m_link, m_effectiveDelay);
		const bool autoMax2 = m_config.inputDelay == Core::kAutoMax2InputDelay;
		m_runahead = (autoMax2 && m_config.runaheadAuto)
			? Domain::AutoTuning::ResolveAutoMax2Runahead(m_link, m_effectiveDelay)
			: Domain::AutoTuning::ResolveRunahead(m_config.runahead, m_link, m_effectiveDelay);
		m_inputDelay = m_effectiveDelay + m_runahead;

		GekkoConfig cfg = {};
		cfg.num_players = kPlayerCount;
		cfg.max_spectators = 0;
		cfg.max_input_prediction_window = static_cast<unsigned char>(Domain::AutoTuning::kMaxWindow);
		cfg.input_size = Core::kInputBytesPerPlayer;
		cfg.state_size = Core::kStateBufferBytes;
		cfg.limited_saving = false;
		// UNI2's saved state carries local-only pointers that differ between machines from frame 0.
		cfg.desync_detection = false;

		gekko_start(m_gekko, &cfg);
		gekko_net_adapter_set(m_gekko, adapter);

		if (!AddActors())
		{
			DestroyGekkoSession(m_gekko, -1);
			return false;
		}

		m_history.Allocate();
		m_lastLiveFrame = -1;
		m_rollbacks.Reset();
		m_profile.Reset();
		m_pacer.Reset(m_link.rttMs);
		m_saveStride = m_config.saveStride == Core::kAutoSaveStride
			? Core::kDefaultSaveStride
			: std::clamp(m_config.saveStride, 1, 4);
		m_lastRttSampleSeq = 0;
		m_lastStrideCheckFrame = 0;
		m_lastRollbackCount = 0;
		m_lastStallCount = 0;
		m_adaptive.Reset(m_effectiveDelay, m_tuning.predictionWindow,
			Domain::AutoTuning::IsAutoDelay(m_config.inputDelay),
			m_config.inputDelay == Core::kAutoMax2InputDelay);
		m_phaseAligner.Reset();

		if (m_config.phaseAlign)
		{
			double refreshHz = 60.0;
			int refreshesPerFrame = 1;
			if (m_deps->host->GetDisplayTimingInfo(refreshHz, refreshesPerFrame))
			{
				const bool isLeader = m_localSteamId < m_remoteSteamId;
				m_phaseAligner.ConfigureDisplay(refreshHz, refreshesPerFrame, isLeader);
			}
		}

		m_spectators.Reset(m_localSteamId);
		m_remoteDelay = -1;
		m_remoteRunahead = -1;
		m_peerTuningSendsLeft = 0;
		m_lastPeerTuningSendMs = 0;
		m_lastSpectatorPingSyncMs = 0;
		const uint32_t nowMs = Infra::Clock::NowMs();
		for (int i = 0; i < m_initialSpectatorCount; ++i)
			m_spectators.AddViewer(m_initialSpectators[i], nowMs);

		m_mode = Core::BackendMode::GekkoNet;
		ApplyTuning();
		return true;
	}

	void HybridSession::ApplyTuning()
	{
		gekko_set_local_delay(m_gekko, m_localGekkoHandle, static_cast<unsigned char>(m_inputDelay));
		if (m_runahead > 0)
			gekko_set_runahead(m_gekko, static_cast<unsigned char>(m_runahead));
		gekko_set_save_stride(m_gekko, m_saveStride);
		gekko_set_input_prediction_window(m_gekko, static_cast<unsigned char>(m_tuning.predictionWindow));
		gekko_set_disconnect_timeout(m_gekko,
			m_disconnectTimeout > 0 ? static_cast<unsigned int>(m_disconnectTimeout) : kDefaultDisconnectTimeoutMs);

		const char* delayLabel = "manual";
		if (m_config.inputDelay == Core::kAutoMax2InputDelay)
			delayLabel = "auto-max2";
		else if (m_config.inputDelay == Core::kAutoInputDelay)
			delayLabel = "auto";
		const int vanillaSpecs = m_vanillaSpectators ? m_vanillaSpectators->ActiveCount() : 0;
		m_deps->host->Log(UNI2_LOG_INFO,
			"GekkoNet: on vs %llu, round trip %d ms (jitter %d, %d samples), delay %dF (%s), runahead %d, "
			"save stride %d, window %d, transport %s, phase align %s, spectators %d (vanilla %d)",
			static_cast<unsigned long long>(m_remoteSteamId), m_link.rttMs, m_link.jitterMs, m_link.samples,
			m_effectiveDelay, delayLabel, m_runahead, m_saveStride,
			m_tuning.predictionWindow, TransportModeText(m_config.transportMode),
			m_phaseAligner.IsActive() ? "on" : "off", m_spectators.ViewerCount(), vanillaSpecs);
		m_deps->host->ShowToast(m_config.showToast, UNI2_TOAST_SUCCESS, "On: delay %dF, ping %d ms",
			m_effectiveDelay, m_link.rttMs);
		SyncSpectatorTuning();
		QueuePeerTuningBroadcast();
	}

	void HybridSession::PumpGgpoChannel(uint32_t nowMs)
	{
		if (!m_synchronizing && !m_vanillaSpectators)
			return;

		if (!m_vanillaSpectators)
		{
			if (m_deps->transport->HasGgpoTraffic())
				m_sawOpponentGgpo = true;
			return;
		}

		uint32_t bytes = 0;
		uint64_t sender = 0;
		for (int n = 0; n < kMaxSpectatorPacketsPerPoll; ++n)
		{
			if (!m_deps->transport->ReceiveGgpo(m_spectatorRxBuf, sizeof(m_spectatorRxBuf), bytes, sender))
				break;

			if (sender == m_remoteSteamId)
			{
				m_sawOpponentGgpo = true;
				continue;
			}

			m_vanillaOut.clear();
			m_vanillaSpectators->OnPacket(sender, m_spectatorRxBuf, bytes, nowMs, m_vanillaOut);
			for (const auto& pkt : m_vanillaOut)
				m_deps->transport->SendGgpo(pkt.targetSteamId, pkt.bytes.data(), static_cast<int>(pkt.bytes.size()));
		}
	}

	void HybridSession::PollGekko()
	{
		const uint32_t nowMs = Infra::Clock::NowMs();
		PumpNegotiation(nowMs);
		PumpGgpoChannel(nowMs);

		if (m_synchronizing && m_sawOpponentGgpo)
		{
			FallbackToPeer2Peer(this, Core::FallbackReason::Channel1GgpoTraffic);
			return;
		}

		try
		{
			gekko_set_tick_time_us(m_gekko, m_deps->transport->NowUs());
			gekko_network_poll(m_gekko);
			RecordConfirmedInputs(m_gekko, m_history);
			ProcessSessionEvents(false);
		}
		catch (...)
		{
		}

		PumpSpectators();
	}

	bool HybridSession::IsAuthorizedSpectator(uint64_t senderSteamId) const
	{
		if (senderSteamId == 0 || senderSteamId == m_localSteamId || senderSteamId == m_remoteSteamId)
			return false;

		for (int i = 0; i < m_initialSpectatorCount; ++i)
		{
			if (m_initialSpectators[i] == senderSteamId)
				return true;
		}

		return m_lobbyId != 0 && m_deps->transport->IsLobbyMember(m_lobbyId, senderSteamId);
	}

	void HybridSession::SyncSpectatorTuning()
	{
		Domain::SpectatorMatchTuning tuning;
		const auto localDelay = static_cast<int8_t>(std::clamp(m_effectiveDelay, 0, 14));
		const auto localRunahead = static_cast<int8_t>(std::clamp(m_runahead, 0, 14));
		if (m_localGgpoHandle == 1)
		{
			tuning.p1Delay = localDelay;
			tuning.p1Runahead = localRunahead;
			tuning.p2Delay = m_remoteDelay;
			tuning.p2Runahead = m_remoteRunahead;
		}
		else
		{
			tuning.p1Delay = m_remoteDelay;
			tuning.p1Runahead = m_remoteRunahead;
			tuning.p2Delay = localDelay;
			tuning.p2Runahead = localRunahead;
		}
		tuning.pingMs = static_cast<uint16_t>(CurrentMatchPingMs());
		m_spectators.SetMatchTuning(tuning);
	}

	void HybridSession::QueuePeerTuningBroadcast()
	{
		m_peerTuningSendsLeft = kPeerTuningRepeats;
		m_lastPeerTuningSendMs = 0;
	}

	void HybridSession::PumpSpectators()
	{
		if (!IsGekkoActive() || m_synchronizing)
			return;

		const uint32_t nowMs = Infra::Clock::NowMs();
		const int confirmed = GetConfirmedFrame();

		if (m_peerTuningSendsLeft > 0 && m_remoteSteamId != 0 &&
			(m_lastPeerTuningSendMs == 0 || nowMs - m_lastPeerTuningSendMs >= kPeerTuningRetryMs))
		{
			const Domain::SpectatorHeader pkt = Domain::SpectatorCodec::MakePeerTuning(
				m_localSteamId,
				static_cast<int8_t>(std::clamp(m_effectiveDelay, 0, 14)),
				static_cast<int8_t>(std::clamp(m_runahead, 0, 14)));
			m_deps->transport->SendSpectator(m_remoteSteamId, &pkt, static_cast<int>(sizeof(pkt)));
			m_lastPeerTuningSendMs = nowMs;
			--m_peerTuningSendsLeft;
		}

		uint32_t bytes = 0;
		uint64_t sender = 0;
		for (int n = 0; n < kMaxSpectatorPacketsPerPoll; ++n)
		{
			if (!m_deps->transport->ReceiveSpectator(m_spectatorRxBuf, sizeof(m_spectatorRxBuf), bytes, sender))
				break;

			if (sender == m_remoteSteamId)
			{
				uint64_t pktSender = 0;
				int8_t delay = -1;
				int8_t runahead = -1;
				if (Domain::SpectatorCodec::ParsePeerTuning(m_spectatorRxBuf, bytes, pktSender, delay, runahead) &&
					(pktSender == 0 || pktSender == sender))
				{
					if (m_remoteDelay != delay || m_remoteRunahead != runahead)
					{
						m_remoteDelay = delay;
						m_remoteRunahead = runahead;
						SyncSpectatorTuning();
					}
				}
				continue;
			}

			if (!IsAuthorizedSpectator(sender))
				continue;

			m_spectatorOut.clear();
			if (m_spectators.OnPacket(m_spectatorRxBuf, bytes, sender, nowMs, confirmed, m_spectatorOut))
			{
				for (const auto& pkt : m_spectatorOut)
				{
					m_deps->transport->SendSpectator(
						pkt.targetSteamId, pkt.bytes.data(), static_cast<int>(pkt.bytes.size()));
				}
			}
		}

		if (m_vanillaSpectators && confirmed >= 0)
		{
			m_vanillaOut.clear();
			m_vanillaSpectators->Pump(m_history, confirmed, nowMs, m_vanillaOut);
			for (const auto& pkt : m_vanillaOut)
				m_deps->transport->SendGgpo(pkt.targetSteamId, pkt.bytes.data(), static_cast<int>(pkt.bytes.size()));
		}

		if (m_spectators.ViewerCount() == 0 || confirmed < 0)
			return;

		if (m_lastSpectatorPingSyncMs == 0 || nowMs - m_lastSpectatorPingSyncMs >= kSpectatorPingSyncMs)
		{
			m_lastSpectatorPingSyncMs = nowMs;
			SyncSpectatorTuning();
		}

		m_spectatorOut.clear();
		m_spectators.Pump(m_history, confirmed, nowMs, m_spectatorOut);
		for (const auto& pkt : m_spectatorOut)
		{
			m_deps->transport->SendSpectator(
				pkt.targetSteamId, pkt.bytes.data(), static_cast<int>(pkt.bytes.size()));
		}
	}

	void HybridSession::UpdateAdaptiveState()
	{
		unsigned int rttSeq = 0;
		const float rawRtt = gekko_last_rtt_sample_ms(m_gekko, &rttSeq);
		if (rttSeq != m_lastRttSampleSeq && rawRtt > 0.0f)
		{
			m_lastRttSampleSeq = rttSeq;
			m_adaptive.AddRttSampleMs(rawRtt);
			const int recommendedWindow = m_adaptive.RecommendedWindow(m_effectiveDelay);
			if (recommendedWindow != m_tuning.predictionWindow)
			{
				m_tuning.predictionWindow = recommendedWindow;
				gekko_set_input_prediction_window(m_gekko, static_cast<unsigned char>(recommendedWindow));
			}
		}

		if (m_config.roundDelayAdapt && Domain::AutoTuning::IsAutoDelay(m_config.inputDelay))
		{
			const int roundIndex = m_deps->host->GetRoundIndex();
			const int newDelay = m_adaptive.EvaluateRoundBoundaryDelay(roundIndex);
			if (newDelay != m_effectiveDelay)
			{
				m_effectiveDelay = newDelay;
				m_inputDelay = m_effectiveDelay + m_runahead;
				gekko_set_local_delay(m_gekko, m_localGekkoHandle, static_cast<unsigned char>(m_inputDelay));
				m_deps->host->Log(UNI2_LOG_INFO,
					"GekkoNet: round %d delay adapted to %dF (RTT P50=%.0f ms, P99=%.0f ms)",
					roundIndex, m_effectiveDelay, m_adaptive.MedianRttMs(), m_adaptive.TailP99RttMs());
				SyncSpectatorTuning();
				QueuePeerTuningBroadcast();
			}
		}

		if (m_config.saveStride == Core::kAutoSaveStride &&
			m_stats.liveFrames - m_lastStrideCheckFrame >= kStrideReevalFrames)
		{
			m_lastStrideCheckFrame = m_stats.liveFrames;
			GekkoRollbackStats rb = {};
			gekko_rollback_stats(m_gekko, &rb);
			const double rbRate = m_stats.liveFrames > 0
				? static_cast<double>(rb.total_count) / static_cast<double>(m_stats.liveFrames)
				: 0.10;
			const int optimalStride = m_profile.RecommendedSaveStrideForRate(rbRate, 4);
			if (optimalStride != m_saveStride)
			{
				m_saveStride = optimalStride;
				gekko_set_save_stride(m_gekko, static_cast<unsigned char>(m_saveStride));
			}
		}
	}

	void HybridSession::UpdatePhaseAlignment()
	{
		const int localWasteUs = gekko_last_phase_waste_us(m_gekko);
		const int remoteWasteUs = gekko_remote_phase_waste_us(m_gekko);
		if (localWasteUs >= 0)
			m_profile.phaseWasteUs.Add(static_cast<uint32_t>(localWasteUs));

		if (!m_phaseAligner.IsActive())
			return;

		m_phaseAligner.AddSample(localWasteUs, remoteWasteUs, static_cast<double>(m_link.jitterMs));
		const int64_t offsetNs = m_phaseAligner.StepOffsetNs();
		m_deps->host->SetDisplayPhaseOffsetNs(offsetNs);
	}

	void HybridSession::ProcessSessionEvents(bool fromUpdateSession)
	{
		int count = 0;
		GekkoSessionEvent** const events = gekko_session_events(m_gekko, &count);
		const int startIndex = fromUpdateSession ? 0 : m_processedPollEvents;

		for (int i = startIndex; i < count; ++i)
		{
			if (events[i] != nullptr)
				HandleSessionEvent(*events[i]);
		}

		m_processedPollEvents = fromUpdateSession ? 0 : count;
	}

	void HybridSession::HandleSessionEvent(const GekkoSessionEvent& ev)
	{
		switch (ev.type)
		{
		case GekkoPlayerSyncing:
			if (ev.data.syncing.handle == m_remoteGekkoHandle)
			{
				FireGgpoEvent(m_callbacks, Infra::kGgpoEventSynchronizing, PeerGgpoHandle(),
					ev.data.syncing.current, ev.data.syncing.max);
			}
			return;

		case GekkoPlayerConnected:
			if (ev.data.connected.handle != m_remoteGekkoHandle)
				return;

			NotifyPeerSynchronized();
			MarkRunning();
			return;

		case GekkoSessionStarted:
			NotifyPeerSynchronized();
			MarkRunning();
			return;

		case GekkoPlayerDisconnected:
			if (ev.data.disconnected.handle == m_remoteGekkoHandle)
				HandlePeerDisconnected();
			return;

		default:
			return;
		}
	}

	void HybridSession::NotifyPeerSynchronized()
	{
		if (m_peerNotified)
			return;

		m_peerNotified = true;
		FireGgpoEvent(m_callbacks, Infra::kGgpoEventConnected, PeerGgpoHandle());
		FireGgpoEvent(m_callbacks, Infra::kGgpoEventSynchronized, PeerGgpoHandle());
	}

	void HybridSession::MarkRunning()
	{
		if (!m_synchronizing)
			return;

		m_synchronizing = false;
		FireGgpoEvent(m_callbacks, Infra::kGgpoEventRunning);
		m_deps->host->Log(UNI2_LOG_INFO, "GekkoNet: synchronized with %llu, battle running",
			static_cast<unsigned long long>(m_remoteSteamId));
	}

	void HybridSession::HandlePeerDisconnected()
	{
		if (m_remoteDisconnected)
			return;

		m_remoteDisconnected = true;
		m_disconnectFlags |= 1 << m_remoteGekkoHandle;
		FireGgpoEvent(m_callbacks, Infra::kGgpoEventDisconnected, PeerGgpoHandle());
		m_deps->host->Log(UNI2_LOG_WARN, "GekkoNet: lost %llu", static_cast<unsigned long long>(m_remoteSteamId));
	}

	bool HybridSession::RunGameEvents(bool stopAtLiveAdvance)
	{
		while (m_nextEventIndex < m_eventCount)
		{
			GekkoGameEvent* const ev = m_events[m_nextEventIndex++];
			if (ev == nullptr)
				continue;

			if (ev->type == GekkoSaveEvent)
			{
				ExecuteSave(ev->data.save);
				continue;
			}

			if (ev->type == GekkoLoadEvent)
			{
				ExecuteLoad(ev->data.load);
				continue;
			}

			if (ev->type != GekkoAdvanceEvent)
				continue;

			const GekkoGameEvent::GekkoEventData::GekkoAdvance& adv = ev->data.adv;
			if (!stopAtLiveAdvance || adv.rolling_back || adv.running_ahead)
			{
				RunResimAdvance(adv);
				continue;
			}

			m_lastSavedBuffer = nullptr;
			m_lastSavedLength = 0;
			CloseSoundRewind();
			CopyBoundedInputs(m_liveInputs, sizeof(m_liveInputs), adv.inputs, adv.input_len);
			m_hasLiveInputs = true;
			m_lastLiveFrame = adv.frame;
			return true;
		}

		CloseSoundRewind();
		return false;
	}

	void HybridSession::CloseSoundRewind()
	{
		// Stock Sync::AdjustSimulation (0x0a57a0 in 1.43) calls this slot after re-simulating; UNI2 resets its sound manager there.
		if (m_soundRewind.Close() && m_callbacks.logGameState != nullptr)
			m_callbacks.logGameState();
	}

	uint32_t HybridSession::SerializeState(unsigned char* buffer, int frame) const
	{
		const int64_t startUs = m_deps->transport->NowUs();
		uint32_t resultBytes = 0;

		if (m_deps->fnSerializeState != nullptr)
		{
			void* written = buffer;
			const int bytes = m_deps->fnSerializeState(1, buffer, &written);
			if (bytes > 0 && static_cast<uint32_t>(bytes) <= Core::kStateBufferBytes)
			{
				Infra::GameMemory::CountSavedFrame(*m_deps->host, m_deps->game);
				resultBytes = static_cast<uint32_t>(bytes);
			}
		}

		if (resultBytes == 0 && m_callbacks.saveGameState != nullptr)
		{
			unsigned char* saved = nullptr;
			int length = 0;
			int checksum = 0;
			if (m_callbacks.saveGameState(&saved, &length, &checksum, frame) && saved != nullptr && length > 0)
			{
				resultBytes = (std::min)(static_cast<uint32_t>(length), Core::kStateBufferBytes);
				memcpy(buffer, saved, resultBytes);

				if (m_callbacks.freeBuffer != nullptr)
					m_callbacks.freeBuffer(saved);
			}
		}

		const int64_t elapsedUs = m_deps->transport->NowUs() - startUs;
		if (resultBytes > 0 && elapsedUs >= 0)
			m_profile.saveUs.Add(static_cast<uint32_t>(elapsedUs));

		return resultBytes;
	}

	void HybridSession::ExecuteSave(const GekkoGameEvent::GekkoEventData::GekkoSave& save)
	{
		if (save.state == nullptr || save.state_len == nullptr)
			return;

		// Runahead issues a save right after the real frame's save with no simulation between them.
		if (m_lastSavedBuffer != nullptr && m_lastSavedLength > 0 && save.state != m_lastSavedBuffer)
		{
			memcpy(save.state, m_lastSavedBuffer, m_lastSavedLength);
			*save.state_len = m_lastSavedLength;
		}
		else
		{
			const uint32_t bytes = SerializeState(save.state, save.frame);
			*save.state_len = bytes;
			m_lastSavedBuffer = bytes > 0 ? save.state : nullptr;
			m_lastSavedLength = bytes;
		}

		if (save.checksum != nullptr)
			*save.checksum = 0;
	}

	void HybridSession::ExecuteLoad(const GekkoGameEvent::GekkoEventData::GekkoLoad& load)
	{
		m_lastSavedBuffer = nullptr;
		m_lastSavedLength = 0;

		if (m_callbacks.loadGameState == nullptr || load.state == nullptr || load.state_len == 0)
			return;

		const int64_t startUs = m_deps->transport->NowUs();
		const int currentFrame = Infra::GameMemory::ReadNetplayFrame(*m_deps->host, m_deps->game);
		const int framesRolledBack = Domain::SoundRewind::FramesRolledBack(currentFrame, load.frame, m_runahead);
		m_callbacks.loadGameState(load.state, static_cast<int>(load.state_len), framesRolledBack);
		const int64_t elapsedUs = m_deps->transport->NowUs() - startUs;
		if (elapsedUs >= 0)
			m_profile.loadUs.Add(static_cast<uint32_t>(elapsedUs));
		m_soundRewind.OpenedByLoad();
	}

	void HybridSession::RunResimAdvance(const GekkoGameEvent::GekkoEventData::GekkoAdvance& adv)
	{
		m_lastSavedBuffer = nullptr;
		m_lastSavedLength = 0;
		CopyBoundedInputs(m_resimInputs, sizeof(m_resimInputs), adv.inputs, adv.input_len);

		// Only the first runahead tick of a session gets here with no load before it.
		if (!m_soundRewind.IsOpen())
		{
			Infra::GameMemory::OpenSoundRewind(*m_deps->host, m_deps->game,
				Domain::SoundRewind::SimFrameBefore(adv.frame, m_runahead));
			m_soundRewind.OpenedDirectly();
		}

		m_inResimAdvance = true;

		const int64_t startUs = m_deps->transport->NowUs();
		if (m_callbacks.advanceFrame != nullptr)
			m_callbacks.advanceFrame(0);
		const int64_t elapsedUs = m_deps->transport->NowUs() - startUs;
		if (elapsedUs >= 0)
			m_profile.advanceUs.Add(static_cast<uint32_t>(elapsedUs));

		m_inResimAdvance = false;
	}

	void HybridSession::TrackRollbacks()
	{
		GekkoRollbackStats stats = {};
		gekko_rollback_stats(m_gekko, &stats);

		const bool rolledBack = stats.total_count != m_lastRollbackCount;
		m_lastRollbackCount = stats.total_count;
		m_rollbacks.Push(rolledBack ? static_cast<int>(stats.last_frames) : 0);

		if (stats.total_stalls != m_lastStallCount)
		{
			m_lastStallCount = stats.total_stalls;
			m_adaptive.NotifyStall();
			const int recWin = m_adaptive.RecommendedWindow(m_effectiveDelay);
			if (recWin > m_tuning.predictionWindow)
			{
				m_tuning.predictionWindow = recWin;
				gekko_set_input_prediction_window(m_gekko, static_cast<unsigned char>(recWin));
			}
		}
	}

	void HybridSession::LogSummary() const
	{
		if (m_gekko == nullptr)
			return;

		GekkoRollbackStats rollbacks = {};
		gekko_rollback_stats(m_gekko, &rollbacks);

		uint32_t primaryWins = 0;
		uint32_t secondaryWins = 0;
		uint32_t duplicates = 0;
		m_deps->transport->QueryPathStats(primaryWins, secondaryWins, duplicates);

		m_deps->host->Log(UNI2_LOG_INFO,
			"GekkoNet: session end vs %llu: %d frames, %u rollbacks (avg %.1f, max %u), %u stalls, "
			"%d pace holds (drift %.3f F/s), delay %dF, runahead %d, stride %d, window %d, "
			"RTT init=%d P50=%.0f P99=%.0f ms, paths direct=%u sdr=%u dup=%u, specTx=%llu B",
			static_cast<unsigned long long>(m_remoteSteamId), m_stats.liveFrames, rollbacks.total_count,
			rollbacks.avg_frames, rollbacks.max_frames, rollbacks.total_stalls, m_stats.pacedFrames,
			m_pacer.EstimatedDriftFps(), m_effectiveDelay, m_runahead, m_saveStride,
			m_tuning.predictionWindow, m_link.rttMs, m_adaptive.MedianRttMs(), m_adaptive.TailP99RttMs(),
			primaryWins, secondaryWins, duplicates, static_cast<unsigned long long>(m_spectators.BytesSent()));

		const double denom = m_stats.liveFrames > 0 ? static_cast<double>(m_stats.liveFrames) : 1.0;
		m_deps->host->Log(UNI2_LOG_INFO,
			"GekkoNet: profile us mean(P50/P99): save=%.0f(%u/%u, %.2f/F), load=%.0f(%u/%u, %u), "
			"adv=%.0f(%u/%u, %.2f/F), tick=%.0f(%u/%u), phaseWaste=%u/%u, phaseOffset=%lld ns",
			m_profile.saveUs.MeanUs(), m_profile.saveUs.PercentileUs(0.50), m_profile.saveUs.PercentileUs(0.99),
			static_cast<double>(m_profile.saveUs.Count()) / denom,
			m_profile.loadUs.MeanUs(), m_profile.loadUs.PercentileUs(0.50), m_profile.loadUs.PercentileUs(0.99),
			m_profile.loadUs.Count(),
			m_profile.advanceUs.MeanUs(), m_profile.advanceUs.PercentileUs(0.50), m_profile.advanceUs.PercentileUs(0.99),
			static_cast<double>(m_profile.advanceUs.Count()) / denom,
			m_profile.tickUs.MeanUs(), m_profile.tickUs.PercentileUs(0.50), m_profile.tickUs.PercentileUs(0.99),
			m_profile.phaseWasteUs.PercentileUs(0.50), m_profile.phaseWasteUs.PercentileUs(0.99),
			static_cast<long long>(m_phaseAligner.CurrentOffsetNs()));
	}

	void HybridSession::LogNegotiation() const
	{
		m_deps->host->Log(UNI2_LOG_INFO,
			"GekkoNet: negotiation lasted %u ms as %llu: %d sent, %d refused by Steam, %d received, opponent %s, "
			"Steam ping %d ms",
			Infra::Clock::NowMs() - m_createdMs, static_cast<unsigned long long>(m_localSteamId),
			m_negotiationTally.sent, m_negotiationTally.refused, m_negotiationTally.received,
			m_negotiation.HeardPeer() ? "heard" : "never heard", m_deps->transport->QueryMeasuredPingMs());

		if (m_negotiationTally.received > 0 && !m_negotiation.HeardPeer())
		{
			m_deps->host->Log(UNI2_LOG_INFO,
				"GekkoNet: last ignored packet: version %u, kind %u, sender %llu, target %llu",
				static_cast<unsigned>(m_negotiationTally.lastVersion),
				static_cast<unsigned>(m_negotiationTally.lastKind),
				static_cast<unsigned long long>(m_negotiationTally.lastSender),
				static_cast<unsigned long long>(m_negotiationTally.lastTarget));
		}
	}

	void HybridSession::FallbackToPeer2Peer(HybridSession* self, Core::FallbackReason reason)
	{
		const SessionDependencies* const deps = self->m_deps;
		const Infra::GgpoCallbacks callbacks = self->m_callbacks;
		const bool showToast = self->m_config.showToast;
		char gameName[32] = {};
		strncpy_s(gameName, self->m_gameName, _TRUNCATE);
		const uint32_t localPort = self->m_localPort;
		const uint32_t numPlayers = self->m_numPlayers;
		const uint32_t inputSize = self->m_inputSize;
		const int playerCount = self->m_playerCount;
		Infra::GgpoPlayer players[Core::kMaxGgpoPlayers] = {};
		std::copy(self->m_players, self->m_players + playerCount, players);

		const int delayHandle = self->m_delayHandle;
		const int frameDelay = self->m_frameDelay;
		const int disconnectTimeout = self->m_disconnectTimeout;
		const int disconnectNotify = self->m_disconnectNotifyStart;
		const int extraTimeout = self->m_extraTimeout;
		const uint64_t localId = self->m_localSteamId;
		const uint64_t remoteId = self->m_remoteSteamId;

		if (reason != Core::FallbackReason::PeerDeclined)
			deps->transport->SendNegotiation(Domain::NegotiationProtocol::MakeDecline(localId, remoteId));

		deps->host->Log(UNI2_LOG_INFO, "GekkoNet: using GGPO vs %llu (%s)",
			static_cast<unsigned long long>(remoteId), Core::FallbackReasonText(reason));
		self->LogNegotiation();
		deps->host->ShowToast(showToast, UNI2_TOAST_INFO, "Using GGPO: %s", Core::FallbackReasonText(reason));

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

		for (int i = 0; i < playerCount; ++i)
		{
			int handle = 0;
			Infra::AddPlayerToSession(rawBlock, players[i], deps->game.profile->addPlayerTakesSteamId, &handle);
		}

		if (delayHandle > 0)
			vt->setFrameDelay(rawBlock, nullptr, delayHandle, frameDelay);

		vt->doPoll(rawBlock, nullptr, 0, 0);
	}

	void* __fastcall HybridSession::ThunkDtor(void* raw, void*, uint32_t flags)
	{
		auto* const self = static_cast<HybridSession*>(raw);
		const Infra::OperatorDeleteSizedFn fnDelete = self->m_deps->fnOperatorDelete;
		const size_t allocationBytes = self->m_deps->game.profile->peer2PeerAllocationBytes;
		self->~HybridSession();

		if ((flags & 1u) != 0 && fnDelete != nullptr)
			fnDelete(raw, allocationBytes);

		return raw;
	}

	int __fastcall HybridSession::ThunkDoPoll(void* raw, void*, int, int)
	{
		auto* const self = static_cast<HybridSession*>(raw);

		if (self->m_mode == Core::BackendMode::Negotiating && !self->TickNegotiation())
			return Infra::kGgpoOk;

		if (self->IsGekkoActive())
			self->PollGekko();

		return Infra::kGgpoOk;
	}

	int __fastcall HybridSession::ThunkAddPlayer(void* raw, void*, const Infra::GgpoPlayer* player, int* handle)
	{
		auto* const self = static_cast<HybridSession*>(raw);

		if (player == nullptr || handle == nullptr)
			return Infra::kGgpoErrorInvalidHandle;

		if (self->m_playerCount < Core::kMaxGgpoPlayers)
			self->m_players[self->m_playerCount++] = *player;

		if (player->type != Infra::kGgpoPlayerTypeSpectator)
		{
			self->m_deps->host->NoteNetPlayer(player->playerNum - 1, player->type == Infra::kGgpoPlayerTypeLocal,
				Infra::SteamIdOf(*player));
		}

		*handle = player->type == Infra::kGgpoPlayerTypeSpectator ? self->m_playerCount : player->playerNum;
		return Infra::kGgpoOk;
	}

	int __fastcall HybridSession::ThunkAddPlayerWithSteamId(void* raw, void* edx, const Infra::MbtlGgpoPlayer* player,
		int* handle, const uint64_t* steamId)
	{
		if (player == nullptr)
			return Infra::kGgpoErrorInvalidHandle;

		const Infra::GgpoPlayer converted = Infra::ToGgpoPlayer(*player, steamId);
		return ThunkAddPlayer(raw, edx, &converted, handle);
	}

	int __fastcall HybridSession::ThunkAddLocalInput(void* raw, void*, int handle, void* values, int size)
	{
		auto* const self = static_cast<HybridSession*>(raw);

		if (!self->IsGekkoActive() || self->m_synchronizing)
			return Infra::kGgpoErrorNotSynchronized;

		if (values == nullptr || size != static_cast<int>(Core::kInputBytesPerPlayer) ||
			handle != self->m_localGgpoHandle)
		{
			return Infra::kGgpoErrorInvalidHandle;
		}

		const int64_t tickStartUs = self->m_deps->transport->NowUs();
		gekko_set_tick_time_us(self->m_gekko, tickStartUs);

		// Hold a full simulation tick when ahead instead of stretching kFrameWaitStart, which DisplaySync overwrites.
		const float liveRttMs = gekko_live_rtt_ms(self->m_gekko);
		if (self->m_pacer.StepWithLiveRtt(gekko_frames_ahead(self->m_gekko), self->m_stats.liveFrames, liveRttMs))
		{
			self->PollGekko();
			++self->m_stats.pacedFrames;
			return Infra::kGgpoErrorPredictionThreshold;
		}

		self->UpdateAdaptiveState();
		self->UpdatePhaseAlignment();

		self->m_eventCount = 0;
		self->m_nextEventIndex = 0;
		self->m_hasLiveInputs = false;
		self->m_lastSavedBuffer = nullptr;
		self->m_lastSavedLength = 0;

		try
		{
			gekko_add_local_input(self->m_gekko, self->m_localGekkoHandle, values);
			self->m_events = gekko_update_session(self->m_gekko, &self->m_eventCount);
			RecordConfirmedInputs(self->m_gekko, self->m_history);
			self->ProcessSessionEvents(true);
		}
		catch (...)
		{
			return Infra::kGgpoErrorPredictionThreshold;
		}

		self->TrackRollbacks();
		const bool ok = self->RunGameEvents(true);
		const int64_t tickElapsedUs = self->m_deps->transport->NowUs() - tickStartUs;
		if (tickElapsedUs >= 0)
			self->m_profile.tickUs.Add(static_cast<uint32_t>(tickElapsedUs));
		return ok ? Infra::kGgpoOk : Infra::kGgpoErrorPredictionThreshold;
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

		if (self->m_inResimAdvance || !self->IsGekkoActive())
			return Infra::kGgpoOk;

		self->RunGameEvents(false);
		++self->m_stats.liveFrames;
		return Infra::kGgpoOk;
	}

	int __fastcall HybridSession::ThunkChat(void*, void*, const char*)
	{
		return Infra::kGgpoOk;
	}

	int __fastcall HybridSession::ThunkDisconnectPlayer(void* raw, void*, int handle)
	{
		auto* const self = static_cast<HybridSession*>(raw);
		const int gekkoHandle = self->GekkoHandleFor(handle);

		if (self->m_gekko != nullptr && gekkoHandle >= 0)
			gekko_disconnect_actor(self->m_gekko, gekkoHandle);

		return Infra::kGgpoOk;
	}

	int __fastcall HybridSession::ThunkGetNetworkStats(void* raw, void*, int, Infra::GgpoNetworkStats* stats)
	{
		auto* const self = static_cast<HybridSession*>(raw);

		if (stats == nullptr)
			return Infra::kGgpoErrorInvalidHandle;

		memset(stats, 0, sizeof(*stats));

		if (!self->IsGekkoActive())
			return Infra::kGgpoOk;

		ReadNetworkStats(self->m_gekko, self->m_remoteGekkoHandle, stats->network.ping, stats->network.kbpsSent);
		if (stats->network.ping <= 0)
		{
			if (const int sdrPing = self->QuerySdrPingMs(); sdrPing > 0)
				stats->network.ping = sdrPing;
		}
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
		static_cast<HybridSession*>(raw)->m_disconnectNotifyStart = timeout;
		return Infra::kGgpoOk;
	}

	int __fastcall HybridSession::ThunkSetExtraTimeout(void* raw, void*, int timeout)
	{
		static_cast<HybridSession*>(raw)->m_extraTimeout = timeout;
		return Infra::kGgpoOk;
	}

	bool __fastcall HybridSession::ThunkIsSynchronizing(void* raw, void*)
	{
		return static_cast<HybridSession*>(raw)->m_synchronizing;
	}

	void __fastcall HybridSession::ThunkOnLoopPoll(void*, void*, void*)
	{
	}
}
