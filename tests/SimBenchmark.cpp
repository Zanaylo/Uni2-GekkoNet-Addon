#include "SimulatedWire.h"

#include "Core/Config.h"
#include "Core/InputHistory.h"
#include "Domain/AdaptiveTuning.h"
#include "Domain/AutoTuning.h"
#include "Domain/MicroProfiler.h"
#include "Domain/NegotiationProtocol.h"
#include "Domain/PacingPolicy.h"
#include "Domain/PhaseAligner.h"
#include "Domain/SpectatorStream.h"
#include "Infra/Clock.h"
#include "Infra/LoopbackTransport.h"
#include "Session/GekkoHelpers.h"
#include "Session/LoopbackPeer.h"

#include <gekkonet.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <thread>
#include <vector>

namespace
{
	constexpr int64_t kFrameUs = 16667;
	constexpr uint32_t kInputSize = 16;
	constexpr uint32_t kStateSize = 256;
	constexpr uint64_t kPeerAId = 1;
	constexpr uint64_t kPeerBId = 2;
	constexpr uint64_t kViewerCId = 3;
	constexpr uint64_t kViewerDId = 4;

	struct FighterState
	{
		int32_t frame = 0;
		int32_t x[2] = { -200, 200 };
		int32_t vx[2] = { 0, 0 };
		int32_t hp[2] = { 10000, 10000 };
		int32_t stun[2] = { 0, 0 };
		uint32_t rng = 0x12345678u;

		uint32_t Checksum() const
		{
			uint32_t hash = 2166136261u;
			const auto* bytes = reinterpret_cast<const uint8_t*>(this);
			for (size_t i = 0; i < sizeof(*this); ++i)
			{
				hash ^= bytes[i];
				hash *= 16777619u;
			}
			return hash;
		}

		void Step(const uint8_t* inputs32)
		{
			++frame;
			for (int p = 0; p < 2; ++p)
			{
				const uint8_t dir = inputs32[p * kInputSize];
				const uint8_t btn = inputs32[p * kInputSize + 1];
				if (stun[p] > 0)
				{
					--stun[p];
				}
				else
				{
					vx[p] = (dir == 6) ? 5 : ((dir == 4) ? -5 : 0);
					x[p] = std::clamp(x[p] + vx[p], -1000, 1000);
					if ((btn & 1u) != 0 && std::abs(x[0] - x[1]) < 120)
					{
						const int other = 1 - p;
						hp[other] = (std::max)(0, hp[other] - 35);
						stun[other] = 8;
					}
				}
			}
			rng = rng * 1664525u + 1013904223u + static_cast<uint32_t>(x[0] ^ x[1]);
		}
	};

	struct PeerConfig
	{
		int inputDelay = 2;
		int runahead = 0;
		int predictionWindow = 10;
		bool limitedSaving = false;
		int saveStride = 1;
		bool adaptiveWindow = false;
		bool phaseAlign120Hz = false;
	};

	struct PeerNode
	{
		uint64_t id = 0;
		uint64_t remoteId = 0;
		GekkoSim::SimulatedWire* wire = nullptr;
		int64_t nowUs = 0;
		int64_t nextTickUs = 0;
		double framePeriodUs = static_cast<double>(kFrameUs);
		double tickAccumUs = 0.0;
		int64_t appliedPhaseOffsetNs = 0;

		GekkoSession* session = nullptr;
		int localHandle = -1;
		int remoteHandle = -1;
		bool running = false;
		PeerConfig cfg;
		int currentWindow = 10;
		unsigned int lastRttSeq = 0;
		unsigned int lastStalls = 0;

		FighterState state;
		GekkoAddon::Domain::PacingPolicy pacer;
		GekkoAddon::Domain::AdaptiveTuning adaptive;
		GekkoAddon::Domain::PhaseAligner phaseAligner;
		GekkoAddon::Core::InputHistory history;

		int liveFrames = 0;
		int pacedFrames = 0;
		uint64_t saveCalls = 0;
		uint64_t loadCalls = 0;
		uint64_t advanceCalls = 0;
		uint64_t phaseWasteSumUs = 0;
		uint64_t phaseSamples = 0;
		std::map<int, uint32_t> confirmedChecksums;
		std::map<int, std::vector<uint8_t>> playedInputs;

		std::vector<GekkoSim::SimPacket> inbox;
		std::vector<GekkoNetResult> results;
		std::vector<GekkoNetResult*> resultPtrs;
		GekkoNetAdapter adapter = {};

		uint8_t MakeSyntheticInput(int tick) const
		{
			const int phase = (tick + static_cast<int>(id * 37)) % 90;
			if (phase < 25)
				return 6;
			if (phase < 50)
				return 4;
			return 5;
		}
	};

	PeerNode* g_activeNode = nullptr;

	void SimSend(GekkoNetAddress* addr, const char* data, int length)
	{
		if (g_activeNode == nullptr || addr == nullptr || addr->size != sizeof(uint64_t) || length <= 0)
			return;

		uint64_t targetId = 0;
		std::memcpy(&targetId, addr->data, sizeof(targetId));
		g_activeNode->wire->Enqueue(
			g_activeNode->id, targetId, data, static_cast<size_t>(length), g_activeNode->nowUs);
	}

	GekkoNetResult** SimReceive(int* length)
	{
		*length = 0;
		if (g_activeNode == nullptr)
			return nullptr;

		PeerNode& node = *g_activeNode;
		node.wire->DrainFor(node.id, node.nowUs, node.inbox);
		node.results.resize(node.inbox.size());
		node.resultPtrs.resize(node.inbox.size());

		for (size_t i = 0; i < node.inbox.size(); ++i)
		{
			const int64_t waitUs = (std::max)(int64_t{ 0 }, node.nowUs - node.inbox[i].deliverAtUs);
			node.phaseWasteSumUs += static_cast<uint64_t>(waitUs);
			++node.phaseSamples;

			GekkoNetResult& res = node.results[i];
			res.addr.data = &node.inbox[i].fromId;
			res.addr.size = sizeof(uint64_t);
			res.data = node.inbox[i].bytes.data();
			res.data_len = static_cast<unsigned int>(node.inbox[i].bytes.size());
			res.recv_time_us = node.inbox[i].deliverAtUs;
			node.resultPtrs[i] = &res;
		}

		*length = static_cast<int>(node.resultPtrs.size());
		return node.resultPtrs.data();
	}

	void SimFree(void*) {}

	void InitPeer(PeerNode& node, uint64_t id, uint64_t remoteId, GekkoSim::SimulatedWire& wire,
		const PeerConfig& cfg, double rttMs, double driftPpm, double initialPhaseUs, bool recordHistory = false)
	{
		node.id = id;
		node.remoteId = remoteId;
		node.wire = &wire;
		node.cfg = cfg;
		node.currentWindow = cfg.predictionWindow;
		node.framePeriodUs = static_cast<double>(kFrameUs) * (1.0 + driftPpm * 1e-6);
		node.tickAccumUs = initialPhaseUs;
		node.nextTickUs = static_cast<int64_t>(std::llround(initialPhaseUs));
		node.pacer.Reset(static_cast<int>(std::lround(rttMs)));
		node.adaptive.Reset(cfg.inputDelay, cfg.predictionWindow, false);
		node.phaseAligner.Reset();
		if (cfg.phaseAlign120Hz)
			node.phaseAligner.ConfigureDisplay(120.0, 2, id < remoteId);
		if (recordHistory)
			node.history.Allocate();

		node.adapter.send_data = &SimSend;
		node.adapter.receive_data = &SimReceive;
		node.adapter.free_data = &SimFree;

		gekko_create(&node.session, GekkoGameSession);
		GekkoConfig gcfg = {};
		gcfg.num_players = 2;
		gcfg.max_spectators = 0;
		gcfg.max_input_prediction_window = 15;
		gcfg.input_size = kInputSize;
		gcfg.state_size = kStateSize;
		gcfg.limited_saving = cfg.limitedSaving;
		gcfg.desync_detection = false;
		gekko_start(node.session, &gcfg);
		gekko_net_adapter_set(node.session, &node.adapter);

		GekkoNetAddress remoteAddr = { &node.remoteId, sizeof(node.remoteId) };
		if (id < remoteId)
		{
			node.localHandle = gekko_add_actor(node.session, GekkoLocalPlayer, nullptr);
			node.remoteHandle = gekko_add_actor(node.session, GekkoRemotePlayer, &remoteAddr);
		}
		else
		{
			node.remoteHandle = gekko_add_actor(node.session, GekkoRemotePlayer, &remoteAddr);
			node.localHandle = gekko_add_actor(node.session, GekkoLocalPlayer, nullptr);
		}

		gekko_set_local_delay(node.session, node.localHandle,
			static_cast<unsigned char>(cfg.inputDelay + cfg.runahead));
		if (cfg.runahead > 0)
			gekko_set_runahead(node.session, static_cast<unsigned char>(cfg.runahead));
		gekko_set_input_prediction_window(node.session, static_cast<unsigned char>(cfg.predictionWindow));
		gekko_set_save_stride(node.session, cfg.saveStride);
		gekko_set_disconnect_timeout(node.session, 15000);
	}

	void PollPeer(PeerNode& node, int64_t nowUs)
	{
		if (!node.running)
			return;

		node.nowUs = nowUs;
		g_activeNode = &node;
		gekko_set_tick_time_us(node.session, nowUs);
		gekko_network_poll(node.session);
		g_activeNode = nullptr;
	}

	void StepPeer(PeerNode& node, int64_t nowUs)
	{
		node.nowUs = nowUs;
		g_activeNode = &node;
		gekko_set_tick_time_us(node.session, nowUs);

		if (!node.running)
		{
			gekko_network_poll(node.session);
			int evCount = 0;
			GekkoSessionEvent** evs = gekko_session_events(node.session, &evCount);
			for (int i = 0; i < evCount; ++i)
			{
				if (evs[i]->type == GekkoSessionStarted || evs[i]->type == GekkoPlayerConnected)
					node.running = true;
			}
			g_activeNode = nullptr;
			return;
		}

		const float liveRtt = gekko_live_rtt_ms(node.session);
		if (node.pacer.StepWithLiveRtt(gekko_frames_ahead(node.session), node.liveFrames, liveRtt))
		{
			gekko_network_poll(node.session);
			++node.pacedFrames;
			g_activeNode = nullptr;
			return;
		}

		if (node.cfg.adaptiveWindow)
		{
			unsigned int rttSeq = 0;
			const float rawRtt = gekko_last_rtt_sample_ms(node.session, &rttSeq);
			if (rttSeq != node.lastRttSeq && rawRtt > 0.0f)
			{
				node.lastRttSeq = rttSeq;
				node.adaptive.AddRttSampleMs(rawRtt);
				const int recWin = node.adaptive.RecommendedWindow(node.cfg.inputDelay);
				if (recWin != node.currentWindow)
				{
					node.currentWindow = recWin;
					gekko_set_input_prediction_window(node.session, static_cast<unsigned char>(recWin));
				}
			}
		}

		if (node.phaseAligner.IsActive())
		{
			const int localWaste = gekko_last_phase_waste_us(node.session);
			const int remoteWaste = gekko_remote_phase_waste_us(node.session);
			node.phaseAligner.AddSample(localWaste, remoteWaste, 1.5);
			const int64_t targetOffsetNs = node.phaseAligner.StepOffsetNs();
			const int64_t deltaNs = targetOffsetNs - node.appliedPhaseOffsetNs;
			node.appliedPhaseOffsetNs = targetOffsetNs;
			node.tickAccumUs += static_cast<double>(deltaNs) / 1000.0;
		}

		uint8_t input[kInputSize] = {};
		input[0] = node.MakeSyntheticInput(node.liveFrames);
		input[1] = (node.liveFrames % 23 == 0) ? 1 : 0;
		gekko_add_local_input(node.session, node.localHandle, input);

		int count = 0;
		GekkoGameEvent** events = gekko_update_session(node.session, &count);
		GekkoAddon::Session::RecordConfirmedInputs(node.session, node.history);
		bool advancedLive = false;
		bool realFrameSeen = false;

		for (int i = 0; i < count; ++i)
		{
			GekkoGameEvent* ev = events[i];
			if (ev->type == GekkoSaveEvent)
			{
				std::memcpy(ev->data.save.state, &node.state, sizeof(node.state));
				*ev->data.save.state_len = sizeof(node.state);
				*ev->data.save.checksum = node.state.Checksum();
				++node.saveCalls;
			}
			else if (ev->type == GekkoLoadEvent)
			{
				std::memcpy(&node.state, ev->data.load.state, sizeof(node.state));
				++node.loadCalls;
			}
			else if (ev->type == GekkoAdvanceEvent)
			{
				node.state.Step(ev->data.adv.inputs);
				++node.advanceCalls;
				if (ev->data.adv.rolling_back || !realFrameSeen)
					node.playedInputs[ev->data.adv.frame].assign(ev->data.adv.inputs, ev->data.adv.inputs + 32);
				realFrameSeen = realFrameSeen || !ev->data.adv.rolling_back;

				if (!ev->data.adv.rolling_back && !ev->data.adv.running_ahead)
				{
					advancedLive = true;
					const int confirmed = gekko_confirmed_frame(node.session);
					if (ev->data.adv.frame <= confirmed)
						node.confirmedChecksums[ev->data.adv.frame] = node.state.Checksum();
				}
				else if (ev->data.adv.frame <= gekko_confirmed_frame(node.session))
				{
					node.confirmedChecksums[ev->data.adv.frame] = node.state.Checksum();
				}
			}
		}

		if (advancedLive)
			++node.liveFrames;

		if (node.cfg.adaptiveWindow)
		{
			GekkoRollbackStats rb = {};
			gekko_rollback_stats(node.session, &rb);
			if (rb.total_stalls != node.lastStalls)
			{
				node.lastStalls = rb.total_stalls;
				node.adaptive.NotifyStall();
				const int recWin = node.adaptive.RecommendedWindow(node.cfg.inputDelay);
				if (recWin > node.currentWindow)
				{
					node.currentWindow = recWin;
					gekko_set_input_prediction_window(node.session, static_cast<unsigned char>(recWin));
				}
			}
		}

		g_activeNode = nullptr;
	}

	struct ScenarioResult
	{
		int desyncs = 0;
		int confirmedChecked = 0;
		uint32_t rbCountA = 0;
		float rbAvgA = 0.0f;
		uint32_t rbMaxA = 0;
		uint32_t stallsA = 0;
		int pacedA = 0;
		double savesPerFrameA = 0.0;
		double advancesPerFrameA = 0.0;
		double phaseWasteMs = 0.0;
		double pps = 0.0;
		double finalDriftFps = 0.0;
		int finalWindowA = 0;
	};

	ScenarioResult RunScenario(const GekkoSim::WireProfile& profile, const PeerConfig& cfg, int targetFrames)
	{
		GekkoSim::SimulatedWire wire;
		wire.Reset(profile);

		const double rttMs = (profile.aToB.oneWayUs + profile.bToA.oneWayUs) / 1000.0;
		PeerNode a;
		PeerNode b;
		InitPeer(a, kPeerAId, kPeerBId, wire, cfg, rttMs, 0.0, 0.0);
		InitPeer(b, kPeerBId, kPeerAId, wire, cfg, rttMs, profile.peerBDriftPpm, profile.initialPhaseUs);

		bool shifted = false;
		const int64_t maxTimeUs = static_cast<int64_t>(targetFrames + 900) * kFrameUs;

		while (a.liveFrames < targetFrames || b.liveFrames < targetFrames)
		{
			const bool stepA = a.nextTickUs <= b.nextTickUs;
			PeerNode& next = stepA ? a : b;
			const int64_t nowUs = next.nextTickUs;
			if (nowUs > maxTimeUs)
				break;

			if (!shifted && profile.routeShiftFrame > 0 && a.liveFrames >= profile.routeShiftFrame)
			{
				wire.TriggerRouteShift();
				shifted = true;
			}

			StepPeer(next, nowUs);
			next.tickAccumUs += next.framePeriodUs;
			next.nextTickUs = static_cast<int64_t>(std::llround(next.tickAccumUs));
		}

		ScenarioResult out;
		for (const auto& kv : a.confirmedChecksums)
		{
			auto it = b.confirmedChecksums.find(kv.first);
			if (it == b.confirmedChecksums.end())
				continue;

			++out.confirmedChecked;
			if (it->second != kv.second)
				++out.desyncs;
		}

		GekkoRollbackStats rbA = {};
		gekko_rollback_stats(a.session, &rbA);
		out.rbCountA = rbA.total_count;
		out.rbAvgA = rbA.avg_frames;
		out.rbMaxA = rbA.max_frames;
		out.stallsA = rbA.total_stalls;
		out.pacedA = a.pacedFrames;
		out.savesPerFrameA = a.liveFrames > 0 ? static_cast<double>(a.saveCalls) / a.liveFrames : 0.0;
		out.advancesPerFrameA = a.liveFrames > 0 ? static_cast<double>(a.advanceCalls) / a.liveFrames : 0.0;
		out.phaseWasteMs = (a.phaseSamples + b.phaseSamples) > 0
			? static_cast<double>(a.phaseWasteSumUs + b.phaseWasteSumUs) /
				static_cast<double>(a.phaseSamples + b.phaseSamples) / 1000.0
			: 0.0;
		const double seconds = static_cast<double>((std::max)(1, a.liveFrames)) / 60.0;
		out.pps = static_cast<double>(wire.SentPackets()) / (2.0 * seconds);
		out.finalDriftFps = b.pacer.EstimatedDriftFps();
		out.finalWindowA = a.currentWindow;

		gekko_destroy(&a.session);
		gekko_destroy(&b.session);
		return out;
	}

	struct StreamedInputs
	{
		int checked = 0;
		int wrong = 0;
		uint32_t rollbacks = 0;
	};

	void StreamConfirmedInputs(PeerNode& host, std::map<int, std::vector<uint8_t>>& streamed)
	{
		GekkoAddon::Session::RecordConfirmedInputs(host.session, host.history);
		const int confirmed = host.history.MaxRecordedFrame();
		for (int frame = static_cast<int>(streamed.size()); frame <= confirmed; ++frame)
		{
			uint8_t inputs[GekkoAddon::Core::kTotalInputBytes] = {};
			if (!host.history.Read(frame, confirmed, inputs))
				return;

			streamed[frame].assign(inputs, inputs + sizeof(inputs));
		}
	}

	StreamedInputs RunSpectatorInputScenario(const GekkoSim::WireProfile& profile, int runahead, int totalFrames)
	{
		GekkoSim::SimulatedWire wire;
		wire.Reset(profile);

		const double rttMs = (profile.aToB.oneWayUs + profile.bToA.oneWayUs) / 1000.0;
		PeerConfig cfg;
		cfg.inputDelay = 1;
		cfg.runahead = runahead;
		cfg.saveStride = 3;

		PeerNode a;
		PeerNode b;
		InitPeer(a, kPeerAId, kPeerBId, wire, cfg, rttMs, 0.0, 0.0, true);
		InitPeer(b, kPeerBId, kPeerAId, wire, cfg, rttMs, 0.0, 4000.0, false);

		std::map<int, std::vector<uint8_t>> streamed;
		const int64_t maxTimeUs = static_cast<int64_t>(totalFrames + 900) * kFrameUs;

		while (a.liveFrames < totalFrames || b.liveFrames < totalFrames)
		{
			const bool stepA = a.nextTickUs <= b.nextTickUs;
			PeerNode& next = stepA ? a : b;
			const int64_t nowUs = next.nextTickUs;
			if (nowUs > maxTimeUs)
				break;

			// UNI2 calls DoPoll on its own before AddLocalInput; the relay to the spectators runs in that gap.
			PollPeer(next, nowUs);
			if (stepA)
				StreamConfirmedInputs(a, streamed);

			StepPeer(next, nowUs);
			next.tickAccumUs += next.framePeriodUs;
			next.nextTickUs = static_cast<int64_t>(std::llround(next.tickAccumUs));
		}

		StreamedInputs out;
		for (const auto& [frame, inputs] : streamed)
		{
			const auto played = a.playedInputs.find(frame);
			if (played == a.playedInputs.end())
				continue;

			++out.checked;
			if (played->second != inputs)
				++out.wrong;
		}

		GekkoRollbackStats rollbacks = {};
		gekko_rollback_stats(a.session, &rollbacks);
		out.rollbacks = rollbacks.total_count;

		gekko_destroy(&a.session);
		gekko_destroy(&b.session);
		return out;
	}

	bool RunSpectatorInputIntegrityTest()
	{
		constexpr int kFrames = 3600;
		bool ok = true;

		for (const double oneWayUs : { 25000.0, 60000.0, 100000.0 })
		{
			GekkoSim::WireProfile profile;
			profile.name = "SpectatorInputs";
			profile.aToB = { oneWayUs, 4000.0, 0.01, 0.3, 0.01, 30000.0 };
			profile.bToA = profile.aToB;

			for (const int runahead : { 0, 1, 2 })
			{
				const StreamedInputs result = RunSpectatorInputScenario(profile, runahead, kFrames);
				printf("SpectatorInputs(rtt=%.0f ms, runahead=%d): checked=%d, wrong=%d, host rollbacks=%u\n",
					oneWayUs * 2.0 / 1000.0, runahead, result.checked, result.wrong, result.rollbacks);
				ok = ok && result.wrong == 0 && result.checked >= kFrames - 60 && result.rollbacks > 0;
			}
		}

		return ok;
	}

	bool RunLateSpectatorScenario(int joinFrame, int totalFrames)
	{
		GekkoSim::WireProfile matchProfile;
		matchProfile.name = "SpectateMatch_120ms";
		matchProfile.aToB = { 60000.0, 4000.0, 0.01, 0.3, 0.01, 15000.0 };
		matchProfile.bToA = matchProfile.aToB;

		GekkoSim::SimulatedWire matchWire;
		matchWire.Reset(matchProfile);

		GekkoSim::WireProfile specProfile;
		specProfile.name = "SpectateLink_120ms_2pct";
		specProfile.aToB = { 60000.0, 5000.0, 0.02, 0.4, 0.01, 15000.0 };
		specProfile.bToA = specProfile.aToB;

		GekkoSim::SimulatedWire specWire;
		specWire.Reset(specProfile);

		PeerConfig cfg;
		cfg.inputDelay = 2;
		cfg.runahead = 0;
		cfg.predictionWindow = 10;
		cfg.saveStride = 3;

		PeerNode a;
		PeerNode b;
		InitPeer(a, kPeerAId, kPeerBId, matchWire, cfg, 120.0, 0.0, 0.0, true);
		InitPeer(b, kPeerBId, kPeerAId, matchWire, cfg, 120.0, 0.0, 4000.0, false);

		GekkoAddon::Domain::SpectatorHostStream specHost;
		GekkoAddon::Domain::SpectatorViewerBuffer viewer;
		specHost.Reset(kPeerAId);
		viewer.Reset(kViewerCId);

		bool viewerJoined = false;
		int64_t viewerJoinUs = 0;
		int64_t viewerCaughtUpUs = 0;
		FighterState refState;
		int refNextFrame = 0;
		std::map<int, uint32_t> refChecksums;
		FighterState viewerState;
		std::map<int, uint32_t> viewerChecksums;
		std::vector<GekkoAddon::Domain::SpectatorHostStream::OutPacket> outPackets;
		std::vector<GekkoSim::SimPacket> specRx;

		const int64_t maxTimeUs = static_cast<int64_t>(totalFrames + 1200) * kFrameUs;

		while (a.liveFrames < totalFrames || b.liveFrames < totalFrames)
		{
			const bool stepA = a.nextTickUs <= b.nextTickUs;
			PeerNode& next = stepA ? a : b;
			const int64_t nowUs = next.nextTickUs;
			if (nowUs > maxTimeUs)
				break;

			StepPeer(next, nowUs);
			next.tickAccumUs += next.framePeriodUs;
			next.nextTickUs = static_cast<int64_t>(std::llround(next.tickAccumUs));

			if (!stepA)
				continue;

			const uint32_t nowMs = static_cast<uint32_t>(nowUs / 1000);
			const int confirmed = a.history.MaxRecordedFrame();
			while (refNextFrame <= confirmed)
			{
				uint8_t in32[32] = {};
				if (!a.history.Read(refNextFrame, confirmed, in32))
					break;
				refState.Step(in32);
				refChecksums[refNextFrame] = refState.Checksum();
				++refNextFrame;
			}

			if (!viewerJoined && a.liveFrames >= joinFrame)
			{
				viewerJoined = true;
				viewerJoinUs = nowUs;
				const GekkoAddon::Domain::SpectatorHeader req =
					GekkoAddon::Domain::SpectatorCodec::MakeControl(
						GekkoAddon::Domain::SpectatorPacketKind::JoinRequest, kViewerCId, 0);
				specWire.Enqueue(kViewerCId, kPeerAId, &req, sizeof(req), nowUs);
			}

			if (!viewerJoined)
				continue;

			// Host receives spectator packets
			specWire.DrainFor(kPeerAId, nowUs, specRx);
			for (const GekkoSim::SimPacket& p : specRx)
			{
				outPackets.clear();
				if (specHost.OnPacket(p.bytes.data(), p.bytes.size(), p.fromId, nowMs, confirmed, outPackets))
				{
					for (const auto& reply : outPackets)
						specWire.Enqueue(kPeerAId, reply.targetSteamId, reply.bytes.data(), reply.bytes.size(), nowUs);
				}
			}

			// Host pumps compressed batches
			outPackets.clear();
			specHost.Pump(a.history, confirmed, nowMs, outPackets);
			for (const auto& pkt : outPackets)
				specWire.Enqueue(kPeerAId, pkt.targetSteamId, pkt.bytes.data(), pkt.bytes.size(), nowUs);

			// Viewer receives packets
			specWire.DrainFor(kViewerCId, nowUs, specRx);
			for (const GekkoSim::SimPacket& p : specRx)
				viewer.OnPacket(p.bytes.data(), p.bytes.size(), p.fromId);

			GekkoAddon::Domain::SpectatorHeader ack = {};
			if (viewer.BuildAckIfDue(nowMs, ack))
				specWire.Enqueue(kViewerCId, kPeerAId, &ack, sizeof(ack), nowUs);

			// Viewer plays (up to 12x speed during catch-up, 1x live)
			if (viewer.ReadyToPlay())
			{
				const int steps = viewer.ShouldCatchUp() ? 12 : 1;
				for (int s = 0; s < steps; ++s)
				{
					uint8_t in32[32] = {};
					int frame = -1;
					if (!viewer.PopNextFrame(in32, frame))
						break;
					viewerState.Step(in32);
					viewerChecksums[frame] = viewerState.Checksum();
				}

				if (viewerCaughtUpUs == 0 && !viewer.ShouldCatchUp() && viewer.PlayFrame() >= joinFrame)
					viewerCaughtUpUs = nowUs;
			}
		}

		// Drain remaining buffered frames on viewer
		while (true)
		{
			uint8_t in32[32] = {};
			int frame = -1;
			if (!viewer.PopNextFrame(in32, frame))
				break;
			viewerState.Step(in32);
			viewerChecksums[frame] = viewerState.Checksum();
		}

		int checked = 0;
		int desyncs = 0;
		for (const auto& kv : viewerChecksums)
		{
			auto it = refChecksums.find(kv.first);
			if (it == refChecksums.end())
				continue;
			++checked;
			if (it->second != kv.second)
				++desyncs;
		}

		const double rawBytes = static_cast<double>((std::max)(1, viewer.ContiguousFrame() + 1)) * 32.0;
		const double ratio = specHost.BytesSent() > 0 ? rawBytes / static_cast<double>(specHost.BytesSent()) : 0.0;
		const double catchUpSec = viewerCaughtUpUs > viewerJoinUs
			? static_cast<double>(viewerCaughtUpUs - viewerJoinUs) / 1000000.0
			: -1.0;

		printf("LateSpectator(join=%d/%d): checked=%d, desync=%d, ratio=%.2fx (%llu B), catchUp=%.2fs, playFrame=%d\n",
			joinFrame, totalFrames, checked, desyncs, ratio,
			static_cast<unsigned long long>(specHost.BytesSent()), catchUpSec, viewer.PlayFrame());

		gekko_destroy(&a.session);
		gekko_destroy(&b.session);
		return desyncs == 0 && checked >= joinFrame && ratio >= 4.0 && catchUpSec > 0.0;
	}

	bool RunDynamicSaveStrideTransitionTest()
	{
		GekkoSim::WireProfile profile;
		profile.name = "DynamicStride_150ms";
		profile.aToB = { 75000.0, 6000.0, 0.01, 0.3, 0.01, 15000.0 };
		profile.bToA = profile.aToB;

		GekkoSim::SimulatedWire wire;
		wire.Reset(profile);

		PeerConfig cfg;
		cfg.inputDelay = 2;
		cfg.runahead = 0;
		cfg.predictionWindow = 10;
		cfg.saveStride = 3;

		PeerNode a;
		PeerNode b;
		InitPeer(a, kPeerAId, kPeerBId, wire, cfg, 150.0, 0.0, 0.0, true);
		InitPeer(b, kPeerBId, kPeerAId, wire, cfg, 150.0, 0.0, 5000.0, true);

		const int strides[] = { 3, 1, 4, 2, 1, 3 };
		int strideIdx = 0;
		const int targetFrames = 1800;
		const int64_t maxTimeUs = static_cast<int64_t>(targetFrames + 600) * kFrameUs;

		while (a.liveFrames < targetFrames || b.liveFrames < targetFrames)
		{
			const bool stepA = a.nextTickUs <= b.nextTickUs;
			PeerNode& next = stepA ? a : b;
			const int64_t nowUs = next.nextTickUs;
			if (nowUs > maxTimeUs)
				break;

			if (stepA && a.liveFrames > 0 && (a.liveFrames % 180) == 0)
			{
				const int s = strides[(++strideIdx) % 6];
				gekko_set_save_stride(a.session, static_cast<unsigned char>(s));
			}

			StepPeer(next, nowUs);
			next.tickAccumUs += next.framePeriodUs;
			next.nextTickUs = static_cast<int64_t>(std::llround(next.tickAccumUs));
		}

		int checked = 0;
		int desyncs = 0;
		for (const auto& kv : a.confirmedChecksums)
		{
			auto it = b.confirmedChecksums.find(kv.first);
			if (it == b.confirmedChecksums.end())
				continue;
			++checked;
			if (it->second != kv.second)
				++desyncs;
		}

		const int maxConfirmed = (std::min)({
			gekko_confirmed_frame(a.session),
			gekko_confirmed_frame(b.session),
			a.history.MaxRecordedFrame(),
			b.history.MaxRecordedFrame()
		});
		int inputMatches = 0;
		for (int f = 0; f <= maxConfirmed; ++f)
		{
			uint8_t inA[32] = {};
			uint8_t inB[32] = {};
			if (a.history.Read(f, maxConfirmed, inA) && b.history.Read(f, maxConfirmed, inB))
			{
				if (std::memcmp(inA, inB, sizeof(inA)) == 0)
					++inputMatches;
				else
					++desyncs;
			}
		}

		printf("DynamicSaveStride(3->1->4->2->1->3): liveA=%d liveB=%d stateChecks=%d inputMatches=%d desync=%d\n",
			a.liveFrames, b.liveFrames, checked, inputMatches, desyncs);
		gekko_destroy(&a.session);
		gekko_destroy(&b.session);
		return desyncs == 0 && checked >= 150 && inputMatches >= 1700;
	}

	bool RunLiveUdpLoopbackSmokeTest()
	{
		GekkoAddon::Core::Config cfg;
		cfg.loopbackMode = GekkoAddon::Core::LoopbackMode::Player;
		cfg.loopbackRttMs = 80;
		cfg.loopbackJitterMs = 6;
		cfg.loopbackLossPct = 1;
		cfg.loopbackDriftPpm = 0;

		GekkoAddon::Infra::LoopbackTransport localTransport;
		GekkoAddon::Session::LoopbackPeer peer;
		if (!peer.Start(cfg, localTransport))
		{
			fprintf(stderr, "FAIL: LoopbackPeer::Start failed\n");
			return false;
		}

		GekkoAddon::Domain::NegotiationProtocol neg;
		neg.Begin(GekkoAddon::Infra::LoopbackTransport::kLocalFakeId,
			GekkoAddon::Infra::LoopbackTransport::kRemoteFakeId,
			true, GekkoAddon::Domain::LobbyPeerKnowledge::HasGekkoNet,
			GekkoAddon::Infra::Clock::NowMs());

		const auto startWall = std::chrono::steady_clock::now();
		while (neg.Mode() == GekkoAddon::Core::BackendMode::Negotiating)
		{
			const uint32_t nowMs = GekkoAddon::Infra::Clock::NowMs();
			GekkoAddon::Domain::WirePacket pkt = {};
			uint64_t sender = 0;
			while (localTransport.ReceiveNegotiation(pkt, sender))
			{
				const GekkoAddon::Domain::Outbox reply = neg.OnPacket(pkt, sender, nowMs);
				for (int i = 0; i < reply.count; ++i)
					localTransport.SendNegotiation(reply.packets[i]);
			}

			const GekkoAddon::Domain::Outbox out = neg.Tick(nowMs, false);
			for (int i = 0; i < out.count; ++i)
				localTransport.SendNegotiation(out.packets[i]);

			if (std::chrono::steady_clock::now() - startWall > std::chrono::seconds(4))
				break;

			std::this_thread::sleep_for(std::chrono::milliseconds(4));
		}

		bool gekkoOk = false;
		int liveFrames = 0;
		if (neg.Mode() == GekkoAddon::Core::BackendMode::GekkoNet)
		{
			GekkoSession* session = nullptr;
			gekko_create(&session, GekkoGameSession);
			GekkoConfig gcfg = {};
			gcfg.num_players = 2;
			gcfg.max_spectators = 0;
			gcfg.max_input_prediction_window = 15;
			gcfg.input_size = 16;
			gcfg.state_size = 256;
			gcfg.limited_saving = false;
			gcfg.desync_detection = false;
			gekko_start(session, &gcfg);
			gekko_net_adapter_set(session, localTransport.Adapter());

			uint64_t remoteId = GekkoAddon::Infra::LoopbackTransport::kRemoteFakeId;
			GekkoNetAddress addr = { &remoteId, sizeof(remoteId) };
			const int localHandle = gekko_add_actor(session, GekkoLocalPlayer, nullptr);
			gekko_add_actor(session, GekkoRemotePlayer, &addr);
			gekko_set_local_delay(session, localHandle, 2);
			gekko_set_save_stride(session, 3);
			gekko_set_disconnect_timeout(session, 8000);

			bool running = false;
			const auto runStart = std::chrono::steady_clock::now();
			while (liveFrames < 60 && std::chrono::steady_clock::now() - runStart < std::chrono::seconds(4))
			{
				gekko_set_tick_time_us(session, localTransport.NowUs());
				if (!running)
				{
					gekko_network_poll(session);
					int evCount = 0;
					GekkoSessionEvent** evs = gekko_session_events(session, &evCount);
					for (int i = 0; i < evCount; ++i)
					{
						if (evs[i]->type == GekkoSessionStarted || evs[i]->type == GekkoPlayerConnected)
							running = true;
					}
				}
				else
				{
					uint8_t in[16] = {};
					in[0] = 6;
					gekko_add_local_input(session, localHandle, in);
					int evCount = 0;
					GekkoGameEvent** evs = gekko_update_session(session, &evCount);
					for (int i = 0; i < evCount; ++i)
					{
						if (evs[i]->type == GekkoSaveEvent)
						{
							*evs[i]->data.save.state_len = 64;
							*evs[i]->data.save.checksum = 0;
						}
						else if (evs[i]->type == GekkoAdvanceEvent &&
							!evs[i]->data.adv.rolling_back && !evs[i]->data.adv.running_ahead)
						{
							++liveFrames;
						}
					}
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(16));
			}

			gekkoOk = running && liveFrames >= 45;
			gekko_destroy(&session);
		}

		peer.Stop();
		localTransport.Close();
		printf("LiveUdpLoopback(127.0.0.1, 80ms RTT, 1%% loss): neg=%s, rtt=%dms, liveFrames=%d\n",
			neg.Mode() == GekkoAddon::Core::BackendMode::GekkoNet ? "GekkoNet" : "FAIL",
			neg.AgreedLink().rttMs, liveFrames);
		return neg.Mode() == GekkoAddon::Core::BackendMode::GekkoNet && gekkoOk;
	}
}

int main()
{
	std::vector<GekkoSim::WireProfile> profiles;

	{
		GekkoSim::WireProfile p;
		p.name = "Direct_68ms_PhaseBad";
		p.aToB = { 34500.0, 800.0, 0.0, 0.5, 0.0, 0.0 };
		p.bToA = p.aToB;
		p.initialPhaseUs = 0.0;
		profiles.push_back(p);
	}
	{
		GekkoSim::WireProfile p;
		p.name = "InterRegion_150ms";
		p.aToB = { 75000.0, 4000.0, 0.005, 0.3, 0.01, 20000.0 };
		p.bToA = p.aToB;
		profiles.push_back(p);
	}
	{
		GekkoSim::WireProfile p;
		p.name = "Transatlantic_266ms";
		p.aToB = { 133000.0, 6000.0, 0.01, 0.4, 0.01, 25000.0 };
		p.bToA = p.aToB;
		profiles.push_back(p);
	}
	{
		GekkoSim::WireProfile p;
		p.name = "Asymmetric_30_110ms";
		p.aToB = { 30000.0, 2000.0, 0.0, 0.5, 0.0, 0.0 };
		p.bToA = { 110000.0, 3000.0, 0.0, 0.5, 0.0, 0.0 };
		profiles.push_back(p);
	}
	{
		GekkoSim::WireProfile p;
		p.name = "WifiBurstLoss_120ms";
		p.aToB = { 60000.0, 8000.0, 0.04, 0.65, 0.03, 35000.0 };
		p.bToA = p.aToB;
		profiles.push_back(p);
	}
	{
		GekkoSim::WireProfile p;
		p.name = "MonitorDrift_5994v6000";
		p.aToB = { 45000.0, 1500.0, 0.0, 0.5, 0.0, 0.0 };
		p.bToA = p.aToB;
		p.peerBDriftPpm = 1000.0;
		profiles.push_back(p);
	}
	{
		GekkoSim::WireProfile p;
		p.name = "DualPath_DirectVsSDR";
		p.aToB = { 80000.0, 12000.0, 0.04, 0.6, 0.05, 50000.0 };
		p.bToA = p.aToB;
		p.dualPath = true;
		p.sdrAToB = { 75000.0, 2000.0, 0.002, 0.3, 0.002, 10000.0 };
		p.sdrBToA = p.sdrAToB;
		profiles.push_back(p);
	}
	{
		GekkoSim::WireProfile p;
		p.name = "RouteShift_90_to_200ms";
		p.aToB = { 45000.0, 2000.0, 0.005, 0.3, 0.005, 10000.0 };
		p.bToA = p.aToB;
		p.routeShiftFrame = 900;
		p.shiftedAToB = { 100000.0, 5000.0, 0.01, 0.3, 0.01, 20000.0 };
		p.shiftedBToA = p.shiftedAToB;
		profiles.push_back(p);
	}

	printf("%-24s | %-11s | %5s | %5s | %3s | %6s | %5s | %5s | %5s | %5s | %4s | %s\n",
		"Scenario", "Config", "RB#", "AvgRB", "Max", "Stalls", "Paced", "Sav/F", "Adv/F", "PhiMs", "PPS", "Desync");
	printf("-----------------------------------------------------------------------------------------------------------------\n");

	int failures = 0;
	for (const GekkoSim::WireProfile& profile : profiles)
	{
		const double rttMs = (profile.aToB.oneWayUs + profile.bToA.oneWayUs) / 1000.0;
		GekkoAddon::Domain::LinkQuality link;
		link.rttMs = static_cast<int>(std::lround(rttMs));
		link.jitterMs = static_cast<int>(std::lround((profile.aToB.jitterUs + profile.bToA.jitterUs) / 1000.0));
		link.samples = 8;
		const GekkoAddon::Domain::Tuning tuning = GekkoAddon::Domain::AutoTuning::ForLink(link);

		PeerConfig baseline;
		baseline.inputDelay = tuning.inputDelay;
		baseline.runahead = GekkoAddon::Domain::AutoTuning::ResolveRunahead(2, link, tuning.inputDelay);
		baseline.predictionWindow = tuning.predictionWindow;
		baseline.limitedSaving = false;
		baseline.saveStride = 1;

		PeerConfig optimized = baseline;
		optimized.runahead = 0;
		optimized.predictionWindow = tuning.predictionWindow;
		optimized.limitedSaving = false;
		optimized.saveStride = 3;
		optimized.adaptiveWindow = true;
		optimized.phaseAlign120Hz = (std::strcmp(profile.name, "Direct_68ms_PhaseBad") == 0);

		const ScenarioResult rBase = RunScenario(profile, baseline, 3600);
		const ScenarioResult rOpt = RunScenario(profile, optimized, 3600);
		failures += rBase.desyncs + rOpt.desyncs;

		printf("%-24s | %-11s | %5u | %5.2f | %3u | %6u | %5d | %5.2f | %5.2f | %5.2f | %4.0f | %d\n",
			profile.name, "R2+Dense", rBase.rbCountA, rBase.rbAvgA, rBase.rbMaxA, rBase.stallsA, rBase.pacedA,
			rBase.savesPerFrameA, rBase.advancesPerFrameA, rBase.phaseWasteMs, rBase.pps, rBase.desyncs);
		printf("%-24s | %-11s | %5u | %5.2f | %3u | %6u | %5d | %5.2f | %5.2f | %5.2f | %4.0f | %d\n",
			profile.name, optimized.phaseAlign120Hz ? "Opt+120Hz" : "Opt+Stride3",
			rOpt.rbCountA, rOpt.rbAvgA, rOpt.rbMaxA, rOpt.stallsA, rOpt.pacedA,
			rOpt.savesPerFrameA, rOpt.advancesPerFrameA, rOpt.phaseWasteMs, rOpt.pps, rOpt.desyncs);

		if (rOpt.pps > 85.0)
		{
			fprintf(stderr, "FAIL: %s PPS too high (%.1f)\n", profile.name, rOpt.pps);
			++failures;
		}
		if (std::strcmp(profile.name, "RouteShift_90_to_200ms") == 0 && rOpt.finalWindowA <= optimized.predictionWindow)
		{
			fprintf(stderr, "FAIL: RouteShift did not expand adaptive window (%d <= %d)\n",
				rOpt.finalWindowA, optimized.predictionWindow);
			++failures;
		}
	}

	printf("\n--- Phase 6: 3-Peer Mid-Match Spectate Simulation ---\n");
	if (!RunLateSpectatorScenario(1800, 3600))
		++failures;
	if (!RunLateSpectatorScenario(5400, 6200))
		++failures;

	printf("\n--- Spectator Input Integrity Under Rollback And Runahead ---\n");
	if (!RunSpectatorInputIntegrityTest())
		++failures;

	printf("\n--- Dynamic SaveStride Transition Safety ---\n");
	if (!RunDynamicSaveStrideTransitionTest())
		++failures;

	printf("\n--- Phase 0: Live Single-PC UDP 127.0.0.1 Loopback Verification ---\n");
	if (!RunLiveUdpLoopbackSmokeTest())
		++failures;

	printf("\nSimBenchmark finished: %d failure(s)\n", failures);
	return failures == 0 ? 0 : 1;
}
