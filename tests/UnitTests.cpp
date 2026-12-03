#include "Core/Config.h"
#include "Core/InputHistory.h"
#include "Core/SteamId.h"
#include "Domain/HudState.h"
#include "Domain/NegotiationProtocol.h"
#include "Domain/PacingPolicy.h"

#include <cstdio>
#include <cstring>

namespace
{
	int g_failures = 0;
	int g_checks = 0;

	void Check(bool condition, const char* expr, int line)
	{
		++g_checks;
		if (condition)
			return;

		++g_failures;
		fprintf(stderr, "FAIL line %d: %s\n", line, expr);
	}

#define EXPECT(cond) Check((cond), #cond, __LINE__)

	void TestSteamIdHelpers()
	{
		// Arrange
		const uint32_t low = 0x12345678u;
		const uint32_t high = 0x01800001u;

		// Act
		const uint64_t combined = GekkoAddon::Core::CombineSteamId(low, high);
		const bool isLobby = GekkoAddon::Core::IsLobbySteamId(combined);
		const bool nonLobby = GekkoAddon::Core::IsLobbySteamId(0x0110000112345678ull);

		// Assert
		EXPECT(combined == 0x0180000112345678ull);
		EXPECT(isLobby);
		EXPECT(!nonLobby);
	}

	void TestInputHistoryRecordAndRead()
	{
		// Arrange
		GekkoAddon::Core::InputHistory history;
		uint8_t out[GekkoAddon::Core::kTotalInputBytes] = {};
		uint8_t sample[GekkoAddon::Core::kTotalInputBytes] = {};
		sample[0] = 0xAB;
		sample[31] = 0xCD;

		// Act & Assert (unallocated early returns)
		EXPECT(!history.IsAllocated());
		EXPECT(!history.Read(0, 10, out));

		// Act
		history.Allocate();
		history.Record(5, sample, static_cast<uint32_t>(sizeof(sample)));

		// Assert
		EXPECT(history.IsAllocated());
		EXPECT(history.MaxRecordedFrame() == 5);
		EXPECT(!history.Read(5, 4, out));
		EXPECT(!history.Read(6, 10, out));
		EXPECT(!history.Read(-1, 10, out));
		EXPECT(!history.Read(5, 10, nullptr));
		EXPECT(history.Read(5, 5, out));
		EXPECT(out[0] == 0xAB && out[31] == 0xCD);
	}

	void TestNegotiationEarlyFallbacks()
	{
		// Arrange
		GekkoAddon::Domain::NegotiationProtocol proto;
		GekkoAddon::Core::Config cfg = {};

		// Act & Assert (disabled)
		cfg.enabled = false;
		proto.Begin(100, 200, 1, cfg, GekkoAddon::Domain::LobbyPeerKnowledge::Unknown, 1000);
		EXPECT(proto.Mode() == GekkoAddon::Core::BackendMode::FallbackGgpo);
		EXPECT(proto.Reason() == GekkoAddon::Core::FallbackReason::Disabled);

		// Act & Assert (remote 0)
		cfg.enabled = true;
		proto.Begin(100, 0, 1, cfg, GekkoAddon::Domain::LobbyPeerKnowledge::Unknown, 1000);
		EXPECT(proto.Mode() == GekkoAddon::Core::BackendMode::FallbackGgpo);
		EXPECT(proto.Reason() == GekkoAddon::Core::FallbackReason::OfflineOrSpectator);

		// Act & Assert (lobby missing addon)
		proto.Begin(100, 200, 1, cfg, GekkoAddon::Domain::LobbyPeerKnowledge::MissingGekkoNet, 1000);
		EXPECT(proto.Mode() == GekkoAddon::Core::BackendMode::FallbackGgpo);
		EXPECT(proto.Reason() == GekkoAddon::Core::FallbackReason::LobbyPeerMissingAddon);
	}

	void TestNegotiationTwoPeerHandshake()
	{
		// Arrange
		GekkoAddon::Domain::NegotiationProtocol a;
		GekkoAddon::Domain::NegotiationProtocol b;
		GekkoAddon::Core::Config cfgA = {};
		cfgA.maxPrediction = 15;
		cfgA.desyncCheck = false;
		GekkoAddon::Core::Config cfgB = {};
		cfgB.maxPrediction = 10;
		cfgB.desyncCheck = true;

		a.Begin(111, 222, 10, cfgA, GekkoAddon::Domain::LobbyPeerKnowledge::HasGekkoNet, 100);
		b.Begin(222, 111, 20, cfgB, GekkoAddon::Domain::LobbyPeerKnowledge::HasGekkoNet, 100);

		// Act
		const auto tickA = a.Tick(100, false);
		const auto stepB = b.OnPacket(tickA.packet, 111, 110);
		const auto stepA = a.OnPacket(stepB.packet, 222, 120);
		const auto stepB2 = b.OnPacket(stepA.packet, 111, 130);

		// Assert
		EXPECT(tickA.sendPacket);
		EXPECT(stepB.sendPacket);
		EXPECT(stepA.mode == GekkoAddon::Core::BackendMode::GekkoNet);
		EXPECT(stepA.agreed.maxPrediction == 10);
		EXPECT(!stepA.agreed.desyncCheck);
		EXPECT(stepB2.mode == GekkoAddon::Core::BackendMode::GekkoNet);
		EXPECT(stepB2.agreed.maxPrediction == 10);
		EXPECT(!stepB2.agreed.desyncCheck);
	}

	void TestNegotiationTimeoutAndGgpoTraffic()
	{
		// Arrange
		GekkoAddon::Domain::NegotiationProtocol proto;
		GekkoAddon::Core::Config cfg = {};
		cfg.handshakeTimeoutMs = 1000;

		// Act & Assert (channel 1 GGPO traffic)
		proto.Begin(111, 222, 1, cfg, GekkoAddon::Domain::LobbyPeerKnowledge::Unknown, 500);
		const auto ch1Step = proto.Tick(550, true);
		EXPECT(ch1Step.mode == GekkoAddon::Core::BackendMode::FallbackGgpo);
		EXPECT(ch1Step.fallbackReason == GekkoAddon::Core::FallbackReason::Channel1GgpoTraffic);

		// Act & Assert (timeout)
		proto.Begin(111, 222, 1, cfg, GekkoAddon::Domain::LobbyPeerKnowledge::Unknown, 500);
		const auto timeoutStep = proto.Tick(1500, false);
		EXPECT(timeoutStep.mode == GekkoAddon::Core::BackendMode::FallbackGgpo);
		EXPECT(timeoutStep.fallbackReason == GekkoAddon::Core::FallbackReason::Timeout);
	}

	void TestPacingPolicy()
	{
		// Arrange & Act
		const auto none = GekkoAddon::Domain::PacingPolicy::Evaluate(0.10f, 1000, 0);
		const auto nudge = GekkoAddon::Domain::PacingPolicy::Evaluate(1.0f, 1000, 0);
		const auto stall = GekkoAddon::Domain::PacingPolicy::Evaluate(1.6f, 1000, 500);
		const auto cooldown = GekkoAddon::Domain::PacingPolicy::Evaluate(1.6f, 1000, 900);
		const int64_t ticks = GekkoAddon::Domain::PacingPolicy::ComputeDeltaTicks(0.25, 10000000);
		const int64_t badTicks = GekkoAddon::Domain::PacingPolicy::ComputeDeltaTicks(0.25, 0);

		// Assert
		EXPECT(none.kind == GekkoAddon::Domain::PacingActionKind::None);
		EXPECT(nudge.kind == GekkoAddon::Domain::PacingActionKind::NudgeFrameWait);
		EXPECT(nudge.nudgeMs > 0.21 && nudge.nudgeMs < 0.23);
		EXPECT(stall.kind == GekkoAddon::Domain::PacingActionKind::StallFrame);
		EXPECT(cooldown.kind == GekkoAddon::Domain::PacingActionKind::None);
		EXPECT(ticks == 2500);
		EXPECT(badTicks == 0);
	}

	void TestHudPresenterRoomAndVsStates()
	{
		// Arrange
		GekkoAddon::Domain::HudSnapshotInput roomAll = {};
		roomAll.rawScene = GekkoAddon::Domain::HudPresenter::kSceneRoom;
		roomAll.inRoom = true;
		roomAll.roomSize = 4;
		roomAll.gekkoCount = 4;

		GekkoAddon::Domain::HudSnapshotInput roomPartial = roomAll;
		roomPartial.gekkoCount = 2;

		GekkoAddon::Domain::HudSnapshotInput vsActive = {};
		vsActive.rawScene = GekkoAddon::Domain::HudPresenter::kSceneRoomBattleStart;
		vsActive.backend = static_cast<int>(GekkoAddon::Domain::NetplayBackendId::GekkoNet);
		vsActive.synchronizing = false;

		GekkoAddon::Domain::HudSnapshotInput battleGekko = {};
		battleGekko.inMatch = true;
		battleGekko.backend = static_cast<int>(GekkoAddon::Domain::NetplayBackendId::GekkoNet);
		battleGekko.spectators = 2;

		// Act
		const auto vmRoomAll = GekkoAddon::Domain::HudPresenter::Build(roomAll);
		const auto vmRoomPartial = GekkoAddon::Domain::HudPresenter::Build(roomPartial);
		const auto vmVsActive = GekkoAddon::Domain::HudPresenter::Build(vsActive);
		const auto vmBattle = GekkoAddon::Domain::HudPresenter::Build(battleGekko);

		// Assert
		EXPECT(vmRoomAll.roomBadge.visible);
		EXPECT(vmRoomAll.roomBadge.tone == GekkoAddon::Domain::BadgeTone::On);
		EXPECT(vmRoomAll.roomBadge.label == "GEKKONET ON  4/4");

		EXPECT(vmRoomPartial.roomBadge.visible);
		EXPECT(vmRoomPartial.roomBadge.tone == GekkoAddon::Domain::BadgeTone::Sync);
		EXPECT(vmRoomPartial.roomBadge.label == "GEKKONET  2/4 (GGPO)");

		EXPECT(vmVsActive.vsBadge.visible);
		EXPECT(vmVsActive.vsBadge.tone == GekkoAddon::Domain::BadgeTone::On);
		EXPECT(vmVsActive.vsBadge.label == "GEKKONET ON");

		EXPECT(vmBattle.battlePill.visible);
		EXPECT(vmBattle.battlePill.gekkoOn);
		EXPECT(vmBattle.battlePill.spectators == 2);
	}
}

int main()
{
	TestSteamIdHelpers();
	TestInputHistoryRecordAndRead();
	TestNegotiationEarlyFallbacks();
	TestNegotiationTwoPeerHandshake();
	TestNegotiationTimeoutAndGgpoTraffic();
	TestPacingPolicy();
	TestHudPresenterRoomAndVsStates();

	printf("UnitTests: %d checks, %d failure(s)\n", g_checks, g_failures);
	return g_failures == 0 ? 0 : 1;
}
