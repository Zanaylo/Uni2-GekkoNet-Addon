#include "Session/LoopbackPeer.h"

#include "Domain/AdaptiveTuning.h"
#include "Domain/AutoTuning.h"
#include "Infra/Clock.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace
{
	constexpr int kVirtualMatchPreFrames = 900;
	constexpr uint32_t kPeerDummyStateBytes = 64;

	void FillBotInput(int frame, uint8_t* out16, int seedOffset)
	{
		memset(out16, 0, GekkoAddon::Core::kInputBytesPerPlayer);
		const int cycle = (frame + seedOffset) % 180;
		// Standard numpad directions stored in low byte of dword 0 (big-endian in UNI2).
		uint8_t dir = 0x05;
		uint8_t btn = 0x00;
		if (cycle < 40)
			dir = 0x04;
		else if (cycle < 65)
			dir = 0x01;
		else if (cycle < 105)
			dir = 0x06;
		else if (cycle < 120)
			dir = 0x02;
		else if (cycle < 145)
			dir = 0x04;

		if (cycle >= 68 && cycle <= 71)
			btn = 0x01;
		else if (cycle >= 84 && cycle <= 87)
			btn = 0x02;
		else if (cycle >= 100 && cycle <= 103)
			btn = 0x04;
		else if (cycle >= 148 && cycle <= 151)
			btn = 0x01;

		out16[3] = dir;
		out16[2] = btn;
	}
}

namespace GekkoAddon::Session
{
	LoopbackPeer::~LoopbackPeer()
	{
		Stop();
	}

	bool LoopbackPeer::Start(const Core::Config& config, Infra::LoopbackTransport& localSide)
	{
		Stop();

		m_config = config;
		Infra::LoopbackImpairment imp;
		imp.oneWayMs = (std::max)(5, config.loopbackRttMs / 2);
		imp.jitterMs = config.loopbackJitterMs;
		imp.lossPct = config.loopbackLossPct;

		if (!localSide.Bind(kLocalPort, kPeerPort, imp))
			return false;

		if (!m_peerTransport.Bind(kPeerPort, kLocalPort, imp))
		{
			localSide.Close();
			return false;
		}

		localSide.SetPeer(Infra::LoopbackTransport::kRemoteFakeId);
		m_peerTransport.SetPeer(Infra::LoopbackTransport::kLocalFakeId);

		m_stop.store(false, std::memory_order_release);
		m_running.store(true, std::memory_order_release);
		m_thread = std::thread(&LoopbackPeer::ThreadMain, this);
		return true;
	}

	void LoopbackPeer::Stop()
	{
		m_stop.store(true, std::memory_order_release);
		if (m_thread.joinable())
			m_thread.join();

		m_peerTransport.Close();
		m_running.store(false, std::memory_order_release);
	}

	void LoopbackPeer::ThreadMain()
	{
		if (m_config.loopbackMode == Core::LoopbackMode::SpectateViewer)
			RunSpectateViewerHost();
		else
			RunPlayerPeer();

		m_running.store(false, std::memory_order_release);
	}

	void LoopbackPeer::RunSpectateViewerHost()
	{
		Core::InputHistory history;
		history.Allocate();

		uint8_t pair[Core::kTotalInputBytes] = {};
		for (int f = 0; f < kVirtualMatchPreFrames; ++f)
		{
			FillBotInput(f, pair, 0);
			FillBotInput(f, pair + Core::kInputBytesPerPlayer, 37);
			history.Record(f, pair, Core::kTotalInputBytes);
		}

		int liveFrame = kVirtualMatchPreFrames;
		Domain::SpectatorHostStream stream;
		stream.Reset(Infra::LoopbackTransport::kRemoteFakeId);

		uint8_t rxBuf[2048] = {};
		while (!m_stop.load(std::memory_order_acquire))
		{
			const uint32_t nowMs = Infra::Clock::NowMs();
			FillBotInput(liveFrame, pair, 0);
			FillBotInput(liveFrame, pair + Core::kInputBytesPerPlayer, 37);
			history.Record(liveFrame, pair, Core::kTotalInputBytes);
			++liveFrame;

			uint32_t got = 0;
			uint64_t sender = 0;
			std::vector<Domain::SpectatorHostStream::OutPacket> out;
			while (m_peerTransport.ReceiveSpectator(rxBuf, sizeof(rxBuf), got, sender))
				stream.OnPacket(rxBuf, got, sender, nowMs, liveFrame - 1, out);

			stream.Pump(history, liveFrame - 1, nowMs, out);
			for (const auto& pkt : out)
				m_peerTransport.SendSpectator(pkt.targetSteamId, pkt.bytes.data(), static_cast<int>(pkt.bytes.size()));

			Sleep(16);
		}
	}

	void LoopbackPeer::RunPlayerPeer()
	{
		Domain::NegotiationProtocol neg;
		neg.Begin(Infra::LoopbackTransport::kRemoteFakeId, Infra::LoopbackTransport::kLocalFakeId, true,
			Domain::LobbyPeerKnowledge::HasGekkoNet, Infra::Clock::NowMs());

		while (!m_stop.load(std::memory_order_acquire) && neg.Mode() == Core::BackendMode::Negotiating)
		{
			const uint32_t now = Infra::Clock::NowMs();
			Domain::WirePacket pkt = {};
			uint64_t sender = 0;
			while (m_peerTransport.ReceiveNegotiation(pkt, sender))
			{
				const Domain::Outbox replies = neg.OnPacket(pkt, sender, now);
				for (int i = 0; i < replies.count; ++i)
					m_peerTransport.SendNegotiation(replies.packets[i]);
			}

			const Domain::Outbox due = neg.Tick(now, false);
			for (int i = 0; i < due.count; ++i)
				m_peerTransport.SendNegotiation(due.packets[i]);

			Sleep(4);
		}

		if (m_stop.load(std::memory_order_acquire) || neg.Mode() != Core::BackendMode::GekkoNet)
			return;

		GekkoSession* session = nullptr;
		if (!gekko_create(&session, GekkoGameSession) || session == nullptr)
			return;

		GekkoConfig gcfg = {};
		gcfg.num_players = 2;
		gcfg.max_spectators = 0;
		gcfg.max_input_prediction_window = static_cast<unsigned char>(Domain::AutoTuning::kMaxWindow);
		gcfg.input_size = Core::kInputBytesPerPlayer;
		gcfg.state_size = kPeerDummyStateBytes;
		gcfg.limited_saving = false;
		gcfg.desync_detection = false;
		gekko_start(session, &gcfg);

		m_peerTransport.SetActiveForAdapter();
		gekko_net_adapter_set(session, m_peerTransport.Adapter());

		uint64_t remoteId = Infra::LoopbackTransport::kLocalFakeId;
		GekkoNetAddress remoteAddr = { &remoteId, sizeof(remoteId) };
		gekko_add_actor(session, GekkoRemotePlayer, &remoteAddr);
		const int localHandle = gekko_add_actor(session, GekkoLocalPlayer, nullptr);

		const Domain::LinkQuality link = neg.AgreedLink();
		const Domain::Tuning tuning = Domain::AutoTuning::ForLink(link);
		const int delay = Domain::AutoTuning::ResolveDelay(m_config.inputDelay, tuning, link);
		const int stride = m_config.saveStride == Core::kAutoSaveStride
			? Core::kDefaultSaveStride
			: std::clamp(m_config.saveStride, 1, 4);
		gekko_set_local_delay(session, localHandle, static_cast<unsigned char>(delay));
		gekko_set_input_prediction_window(session, static_cast<unsigned char>(tuning.predictionWindow));
		gekko_set_save_stride(session, static_cast<unsigned char>(stride));
		gekko_set_disconnect_timeout(session, 15000);

		Domain::PacingPolicy pacer;
		pacer.Reset(link.rttMs);
		Domain::AdaptiveTuning adaptive;
		adaptive.Reset(delay, tuning.predictionWindow, false);
		int currentWindow = tuning.predictionWindow;
		unsigned int lastRttSeq = 0;
		unsigned int lastStalls = 0;
		Domain::SpectatorViewerBuffer virtualViewer;
		bool virtualSpectatorJoined = false;

		const double frameUs = (1000000.0 / 60.0) * (1.0 + static_cast<double>(m_config.loopbackDriftPpm) * 1e-6);
		int64_t nextTickUs = m_peerTransport.NowUs();
		int liveFrames = 0;
		bool started = false;
		uint8_t dummyState[kPeerDummyStateBytes] = {};

		while (!m_stop.load(std::memory_order_acquire))
		{
			const int64_t nowUs = m_peerTransport.NowUs();
			if (nowUs < nextTickUs)
			{
				Sleep(1);
				continue;
			}
			nextTickUs += static_cast<int64_t>(std::llround(frameUs));
			if (nowUs - nextTickUs > 100000)
				nextTickUs = nowUs;

			m_peerTransport.SetActiveForAdapter();
			gekko_set_tick_time_us(session, nowUs);

			if (!started)
			{
				gekko_network_poll(session);
				int evCount = 0;
				GekkoSessionEvent** evs = gekko_session_events(session, &evCount);
				for (int i = 0; i < evCount; ++i)
				{
					if (evs[i]->type == GekkoSessionStarted || evs[i]->type == GekkoPlayerConnected)
						started = true;
				}
				continue;
			}

			if (pacer.StepWithLiveRtt(gekko_frames_ahead(session), liveFrames, gekko_live_rtt_ms(session)))
			{
				gekko_network_poll(session);
				continue;
			}

			unsigned int rttSeq = 0;
			const float rawRtt = gekko_last_rtt_sample_ms(session, &rttSeq);
			if (rttSeq != lastRttSeq && rawRtt > 0.0f)
			{
				lastRttSeq = rttSeq;
				adaptive.AddRttSampleMs(rawRtt);
				const int recWin = adaptive.RecommendedWindow(delay);
				if (recWin != currentWindow)
				{
					currentWindow = recWin;
					gekko_set_input_prediction_window(session, static_cast<unsigned char>(recWin));
				}
			}

			uint8_t input[Core::kInputBytesPerPlayer] = {};
			FillBotInput(liveFrames, input, 37);
			gekko_add_local_input(session, localHandle, input);

			int count = 0;
			GekkoGameEvent** events = gekko_update_session(session, &count);
			for (int i = 0; i < count; ++i)
			{
				if (events[i]->type == GekkoSaveEvent)
				{
					memcpy(events[i]->data.save.state, dummyState, sizeof(dummyState));
					*events[i]->data.save.state_len = sizeof(dummyState);
				}
				else if (events[i]->type == GekkoAdvanceEvent && !events[i]->data.adv.rolling_back)
				{
					++liveFrames;
				}
			}

			GekkoRollbackStats rb = {};
			gekko_rollback_stats(session, &rb);
			if (rb.total_stalls != lastStalls)
			{
				lastStalls = rb.total_stalls;
				adaptive.NotifyStall();
				const int recWin = adaptive.RecommendedWindow(delay);
				if (recWin > currentWindow)
				{
					currentWindow = recWin;
					gekko_set_input_prediction_window(session, static_cast<unsigned char>(recWin));
				}
			}

			if (m_config.loopbackMode == Core::LoopbackMode::SpectateHost && liveFrames >= 600)
			{
				const uint32_t nowMs = Infra::Clock::NowMs();
				if (!virtualSpectatorJoined)
				{
					virtualViewer.Reset(Infra::LoopbackTransport::kSpectatorFakeId);
					const Domain::SpectatorHeader join = Domain::SpectatorCodec::MakeControl(
						Domain::SpectatorPacketKind::JoinRequest, Infra::LoopbackTransport::kSpectatorFakeId, 0);
					m_peerTransport.SendSpectator(Infra::LoopbackTransport::kLocalFakeId, &join,
						static_cast<int>(sizeof(join)));
					virtualSpectatorJoined = true;
				}

				uint8_t sbuf[2048] = {};
				uint32_t sgot = 0;
				uint64_t ssender = 0;
				while (m_peerTransport.ReceiveSpectator(sbuf, sizeof(sbuf), sgot, ssender))
					virtualViewer.OnPacket(sbuf, sgot, ssender);

				uint8_t frameOut[Core::kTotalInputBytes] = {};
				int played = 0;
				for (int step = 0; step < 8 && virtualViewer.PopNextFrame(frameOut, played); ++step)
				{
				}

				Domain::SpectatorHeader ack = {};
				if (virtualViewer.BuildAckIfDue(nowMs, ack))
					m_peerTransport.SendSpectator(Infra::LoopbackTransport::kLocalFakeId, &ack,
						static_cast<int>(sizeof(ack)));
			}
		}

		gekko_destroy(&session);
	}
}
