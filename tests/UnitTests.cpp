#include "Core/Config.h"
#include "Core/InputHistory.h"
#include "Core/SteamId.h"
#include "Domain/AdaptiveTuning.h"
#include "Domain/AutoTuning.h"
#include "Domain/ClockFilter.h"
#include "Domain/DelayHudModel.h"
#include "Domain/LinkProbe.h"
#include "Domain/MicroProfiler.h"
#include "Domain/NegotiationProtocol.h"
#include "Domain/PacingPolicy.h"
#include "Domain/PacketDeduplicator.h"
#include "Domain/PhaseAligner.h"
#include "Domain/ReadoutText.h"
#include "Domain/RollbackWindow.h"
#include "Domain/SoundRewind.h"
#include "Domain/SpectatorStream.h"
#include "Domain/SpectatorSyncPolicy.h"
#include "Domain/VanillaSpectatorRelay.h"
#include "Domain/StreamingQuantile.h"
#include "Domain/VsSyncPolicy.h"
#include "Infra/Clock.h"
#include "Infra/GameProfile.h"
#include "Infra/GgpoPlayers.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace
{
	using GekkoAddon::Core::BackendMode;
	using GekkoAddon::Core::FallbackReason;
	using GekkoAddon::Domain::AutoTuning;
	using GekkoAddon::Domain::LinkProbe;
	using GekkoAddon::Domain::LinkQuality;
	using GekkoAddon::Domain::LobbyPeerKnowledge;
	using GekkoAddon::Domain::NegotiationProtocol;
	using GekkoAddon::Domain::Outbox;
	using GekkoAddon::Domain::PacingPolicy;
	using GekkoAddon::Domain::RollbackWindow;
	using GekkoAddon::Domain::SoundRewind;
	using GekkoAddon::Domain::Tuning;
	using GekkoAddon::Domain::WireKind;
	using GekkoAddon::Domain::WirePacket;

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

	constexpr uint64_t kSteamA = 0x0110000100000001ull;
	constexpr uint64_t kSteamB = 0x0110000100000002ull;

	LinkQuality Link(int rttMs, int jitterMs, int samples = 8)
	{
		LinkQuality link;
		link.rttMs = rttMs;
		link.jitterMs = jitterMs;
		link.samples = samples;
		return link;
	}

	struct InFlight
	{
		uint32_t deliverAtMs;
		bool toA;
		WirePacket packet;
	};

	class FakeWire
	{
	public:
		explicit FakeWire(uint32_t oneWayMs) : m_oneWayMs(oneWayMs) {}

		void Send(const Outbox& outbox, bool toA, uint32_t nowMs)
		{
			for (int i = 0; i < outbox.count; ++i)
				m_flight.push_back({ nowMs + m_oneWayMs, toA, outbox.packets[i] });
		}

		void Deliver(uint32_t nowMs, NegotiationProtocol& a, NegotiationProtocol& b)
		{
			std::vector<InFlight> due;
			std::vector<InFlight> later;

			for (const InFlight& item : m_flight)
				(item.deliverAtMs <= nowMs ? due : later).push_back(item);

			m_flight = later;

			for (const InFlight& item : due)
			{
				NegotiationProtocol& to = item.toA ? a : b;
				const uint64_t from = item.toA ? kSteamB : kSteamA;
				Send(to.OnPacket(item.packet, from, nowMs), !item.toA, nowMs);
			}
		}

		size_t InFlightCount() const { return m_flight.size(); }

	private:
		uint32_t m_oneWayMs;
		std::vector<InFlight> m_flight;
	};

	bool RunHandshake(NegotiationProtocol& a, NegotiationProtocol& b, uint32_t oneWayMs, uint32_t untilMs)
	{
		FakeWire wire(oneWayMs);

		for (uint32_t now = 0; now <= untilMs; ++now)
		{
			wire.Deliver(now, a, b);
			wire.Send(a.Tick(now, false), false, now);
			wire.Send(b.Tick(now, false), true, now);

			if (a.Mode() == BackendMode::GekkoNet && b.Mode() == BackendMode::GekkoNet)
				return true;
		}

		return false;
	}

	void TestNegotiationGoesQuietAfterHandshake()
	{
		// Arrange
		NegotiationProtocol a;
		NegotiationProtocol b;
		a.Begin(kSteamA, kSteamB, true, LobbyPeerKnowledge::HasGekkoNet, 0);
		b.Begin(kSteamB, kSteamA, true, LobbyPeerKnowledge::HasGekkoNet, 0);
		FakeWire wire(40);

		// Act
		for (uint32_t now = 0; now <= 3000; ++now)
		{
			wire.Deliver(now, a, b);
			wire.Send(a.Tick(now, false), false, now);
			wire.Send(b.Tick(now, false), true, now);
		}

		// Assert
		EXPECT(a.Mode() == BackendMode::GekkoNet);
		EXPECT(b.Mode() == BackendMode::GekkoNet);
		EXPECT(wire.InFlightCount() == 0);
	}

	WirePacket PacketFrom(uint64_t sender, uint64_t target, WireKind kind)
	{
		WirePacket packet = NegotiationProtocol::MakeDecline(sender, target);
		packet.kind = static_cast<uint8_t>(kind);
		return packet;
	}

	void TestSteamIdHelpers()
	{
		// Arrange
		const uint32_t low = 0x12345678u;
		const uint32_t high = 0x01800001u;

		// Act
		const uint64_t combined = GekkoAddon::Core::CombineSteamId(low, high);

		// Assert
		EXPECT(combined == 0x0180000112345678ull);
		EXPECT(GekkoAddon::Core::IsLobbySteamId(combined));
		EXPECT(!GekkoAddon::Core::IsLobbySteamId(0x0110000112345678ull));
	}

	void TestInputHistoryRecordAndRead()
	{
		// Arrange
		GekkoAddon::Core::InputHistory history;
		uint8_t out[GekkoAddon::Core::kTotalInputBytes] = {};
		uint8_t sample[GekkoAddon::Core::kTotalInputBytes] = {};
		sample[0] = 0xAB;
		sample[31] = 0xCD;

		// Act & Assert
		EXPECT(!history.IsAllocated());
		EXPECT(!history.Read(0, 10, out));

		// Act
		history.Allocate();
		history.Record(5, sample, static_cast<uint32_t>(sizeof(sample)));

		// Assert
		EXPECT(history.MaxRecordedFrame() == 5);
		EXPECT(!history.Read(5, 4, out));
		EXPECT(!history.Read(6, 10, out));
		EXPECT(!history.Read(-1, 10, out));
		EXPECT(!history.Read(5, 10, nullptr));
		EXPECT(history.Read(5, 5, out));
		EXPECT(out[0] == 0xAB && out[31] == 0xCD);
	}

	void TestLinkProbeEmpty()
	{
		// Arrange
		LinkProbe probe;

		// Act
		const LinkQuality link = probe.Measure();

		// Assert
		EXPECT(link.samples == 0);
		EXPECT(link.rttMs == 0);
		EXPECT(link.jitterMs == 0);
	}

	void TestLinkProbeMedianIgnoresOutlier()
	{
		// Arrange
		LinkProbe probe;
		const uint32_t samples[] = { 40, 42, 41, 43, 40, 90, 41, 42 };

		// Act
		for (uint32_t rtt : samples)
			probe.Add(rtt);

		const LinkQuality link = probe.Measure();

		// Assert
		EXPECT(link.samples == 8);
		EXPECT(link.rttMs == 42);
		EXPECT(link.jitterMs == 1);
	}

	void TestLinkProbeCapacity()
	{
		// Arrange
		LinkProbe probe;

		// Act
		for (int i = 0; i < LinkProbe::kCapacity + 5; ++i)
			probe.Add(50);

		// Assert
		EXPECT(probe.Count() == LinkProbe::kCapacity);
		EXPECT(probe.Measure().rttMs == 50);
	}

	void TestWorstOfTakesTheSlowerSide()
	{
		// Act
		const LinkQuality worst = GekkoAddon::Domain::WorstOf(Link(60, 4, 8), Link(70, 2, 5));

		// Assert
		EXPECT(worst.rttMs == 70);
		EXPECT(worst.jitterMs == 4);
		EXPECT(worst.samples == 5);
	}

	void TestAutoTuningUnmeasuredUsesDefaults()
	{
		// Act
		const Tuning tuning = AutoTuning::ForLink(Link(0, 0, 0));

		// Assert
		EXPECT(tuning.inputDelay == Tuning{}.inputDelay);
		EXPECT(tuning.predictionWindow == Tuning{}.predictionWindow);
	}

	void TestAutoTuningByPing()
	{
		// Act
		const Tuning lan = AutoTuning::ForLink(Link(10, 0));
		const Tuning near = AutoTuning::ForLink(Link(100, 0));
		const Tuning mid = AutoTuning::ForLink(Link(160, 0));
		const Tuning midFar = AutoTuning::ForLink(Link(200, 0));
		const Tuning far = AutoTuning::ForLink(Link(300, 0));
		const Tuning extreme = AutoTuning::ForLink(Link(600, 0));
		const Tuning jittery = AutoTuning::ForLink(Link(100, 40));

		// Assert
		EXPECT(lan.inputDelay == 1 && lan.predictionWindow == 6);
		EXPECT(near.inputDelay == 1 && near.predictionWindow == 8);
		EXPECT(mid.inputDelay == 2 && mid.predictionWindow == 9);
		EXPECT(midFar.inputDelay == 3 && midFar.predictionWindow == 9);
		EXPECT(far.inputDelay == 3 && far.predictionWindow == 12);
		EXPECT(extreme.inputDelay == 3 && extreme.predictionWindow == 15);
		EXPECT(jittery.inputDelay == 2 && jittery.predictionWindow == 9);
	}

	void TestResolveRunahead()
	{
		// Act & Assert
		EXPECT(AutoTuning::ResolveRunahead(0, Link(266, 0), 4) == 0);
		EXPECT(AutoTuning::ResolveRunahead(2, Link(0, 0, 0), 2) == 0);
		EXPECT(AutoTuning::ResolveRunahead(4, Link(10, 0), 1) == 0);
		EXPECT(AutoTuning::ResolveRunahead(2, Link(100, 0), 1) == 2);
		EXPECT(AutoTuning::ResolveRunahead(4, Link(160, 0), 2) == 3);
		EXPECT(AutoTuning::ResolveRunahead(2, Link(266, 0), 4) == 2);
		EXPECT(AutoTuning::ResolveRunahead(4, Link(266, 0), 4) == 4);
		EXPECT(AutoTuning::ResolveRunahead(8, Link(500, 0), 4) == 8);
		EXPECT(AutoTuning::ResolveRunahead(9, Link(500, 0), 4) == AutoTuning::kMaxRunahead);
	}

	void TestParseRunaheadSetting()
	{
		// Act & Assert
		EXPECT(AutoTuning::ParseRunaheadSetting("0") == 0);
		EXPECT(AutoTuning::ParseRunaheadSetting("2") == 2);
		EXPECT(AutoTuning::ParseRunaheadSetting("4") == 4);
		EXPECT(AutoTuning::ParseRunaheadSetting("5") == 5);
		EXPECT(AutoTuning::ParseRunaheadSetting("8") == 8);
		EXPECT(AutoTuning::ParseRunaheadSetting("9") == GekkoAddon::Core::kDefaultRunahead);
		EXPECT(AutoTuning::ParseRunaheadSetting("Auto") == GekkoAddon::Core::kDefaultRunahead);
		EXPECT(AutoTuning::ParseRunaheadSetting(nullptr) == GekkoAddon::Core::kDefaultRunahead);
		EXPECT(AutoTuning::ParseRunaheadSetting("") == GekkoAddon::Core::kDefaultRunahead);
	}

	void TestResolveDelay()
	{
		// Arrange
		const Tuning tuning = { 3, 6 };

		// Act & Assert
		EXPECT(AutoTuning::ResolveDelay(GekkoAddon::Core::kAutoInputDelay, tuning) == 3);
		EXPECT(AutoTuning::ResolveDelay(0, tuning) == 0);
		EXPECT(AutoTuning::ResolveDelay(9, tuning) == AutoTuning::kMaxDelay);
		EXPECT(AutoTuning::ResolveDelay(-5, tuning) == 3);
	}

	void TestParseDelaySetting()
	{
		// Act & Assert
		EXPECT(AutoTuning::ParseDelaySetting("Auto") == GekkoAddon::Core::kAutoInputDelay);
		EXPECT(AutoTuning::ParseDelaySetting("auto") == GekkoAddon::Core::kAutoInputDelay);
		EXPECT(AutoTuning::ParseDelaySetting(nullptr) == GekkoAddon::Core::kAutoInputDelay);
		EXPECT(AutoTuning::ParseDelaySetting("") == GekkoAddon::Core::kAutoInputDelay);
		EXPECT(AutoTuning::ParseDelaySetting("7") == GekkoAddon::Core::kAutoInputDelay);
		EXPECT(AutoTuning::ParseDelaySetting("2x") == GekkoAddon::Core::kAutoInputDelay);
		EXPECT(AutoTuning::ParseDelaySetting("0") == 0);
		EXPECT(AutoTuning::ParseDelaySetting("3") == 3);
	}

	void TestNegotiationEarlyFallbacks()
	{
		// Arrange
		NegotiationProtocol proto;

		// Act & Assert
		proto.Begin(kSteamA, kSteamB, false, LobbyPeerKnowledge::Unknown, 0);
		EXPECT(proto.Mode() == BackendMode::FallbackGgpo && proto.Reason() == FallbackReason::Disabled);

		proto.Begin(kSteamA, 0, true, LobbyPeerKnowledge::Unknown, 0);
		EXPECT(proto.Mode() == BackendMode::FallbackGgpo && proto.Reason() == FallbackReason::NotOnlineMatch);

		proto.Begin(kSteamA, kSteamB, true, LobbyPeerKnowledge::MissingGekkoNet, 0);
		EXPECT(proto.Mode() == BackendMode::FallbackGgpo &&
			proto.Reason() == FallbackReason::LobbyPeerMissingAddon);
	}

	void TestNegotiationChannel1AndTimeout()
	{
		// Arrange
		NegotiationProtocol proto;

		// Act & Assert
		proto.Begin(kSteamA, kSteamB, true, LobbyPeerKnowledge::Unknown, 500);
		proto.Tick(550, true);
		EXPECT(proto.Reason() == FallbackReason::Channel1GgpoTraffic);

		proto.Begin(kSteamA, kSteamB, true, LobbyPeerKnowledge::Unknown, 500);
		proto.Tick(500 + NegotiationProtocol::kUnknownPeerTimeoutMs - 1, false);
		EXPECT(proto.Mode() == BackendMode::Negotiating);
		proto.Tick(500 + NegotiationProtocol::kUnknownPeerTimeoutMs, false);
		EXPECT(proto.Reason() == FallbackReason::Timeout);

		proto.Begin(kSteamA, kSteamB, true, LobbyPeerKnowledge::HasGekkoNet, 0);
		proto.Tick(NegotiationProtocol::kUnknownPeerTimeoutMs, false);
		EXPECT(proto.Mode() == BackendMode::Negotiating);
		proto.Tick(NegotiationProtocol::kKnownPeerTimeoutMs, false);
		EXPECT(proto.Reason() == FallbackReason::Timeout);
	}

	void TestNegotiationChannel1IgnoredOncePeerAnswered()
	{
		// Arrange
		NegotiationProtocol proto;
		proto.Begin(kSteamA, kSteamB, true, LobbyPeerKnowledge::Unknown, 0);
		proto.OnPacket(PacketFrom(kSteamB, kSteamA, WireKind::Hello), kSteamB, 10);

		// Act
		proto.Tick(20, true);

		// Assert
		EXPECT(proto.Mode() == BackendMode::Negotiating);
	}

	void TestNegotiationHandshakeMeasuresTheLink()
	{
		// Arrange
		NegotiationProtocol a;
		NegotiationProtocol b;
		a.Begin(kSteamA, kSteamB, true, LobbyPeerKnowledge::HasGekkoNet, 0);
		b.Begin(kSteamB, kSteamA, true, LobbyPeerKnowledge::Unknown, 0);

		// Act
		const bool done = RunHandshake(a, b, 30, 1500);

		// Assert
		EXPECT(done);
		EXPECT(a.AgreedLink().rttMs >= 58 && a.AgreedLink().rttMs <= 62);
		EXPECT(a.AgreedLink().samples >= 1);
		EXPECT(a.AgreedLink().rttMs == b.AgreedLink().rttMs);
		EXPECT(a.AgreedLink().jitterMs == b.AgreedLink().jitterMs);
	}

	void TestNegotiationHandshakeOverHighPing()
	{
		// Arrange
		NegotiationProtocol a;
		NegotiationProtocol b;
		a.Begin(kSteamA, kSteamB, true, LobbyPeerKnowledge::HasGekkoNet, 0);
		b.Begin(kSteamB, kSteamA, true, LobbyPeerKnowledge::HasGekkoNet, 0);

		// Act
		const bool done = RunHandshake(a, b, 150, NegotiationProtocol::kKnownPeerTimeoutMs - 1);

		// Assert
		EXPECT(done);
		EXPECT(a.AgreedLink().rttMs >= 298 && a.AgreedLink().rttMs <= 302);
	}

	void TestNegotiationRejectsOtherVersionsAndDecline()
	{
		// Arrange
		NegotiationProtocol proto;
		WirePacket old = PacketFrom(kSteamB, kSteamA, WireKind::Hello);
		old.version = 1;

		// Act & Assert
		proto.Begin(kSteamA, kSteamB, true, LobbyPeerKnowledge::Unknown, 0);
		proto.OnPacket(old, kSteamB, 5);
		EXPECT(proto.Reason() == FallbackReason::ProtocolMismatch);

		proto.Begin(kSteamA, kSteamB, true, LobbyPeerKnowledge::Unknown, 0);
		proto.OnPacket(NegotiationProtocol::MakeDecline(kSteamB, kSteamA), kSteamB, 5);
		EXPECT(proto.Reason() == FallbackReason::PeerDeclined);
	}

	void TestNegotiationIgnoresStrangers()
	{
		// Arrange
		NegotiationProtocol proto;
		proto.Begin(kSteamA, kSteamB, true, LobbyPeerKnowledge::Unknown, 0);
		const uint64_t stranger = 0x0110000100000099ull;

		// Act
		proto.OnPacket(NegotiationProtocol::MakeDecline(stranger, kSteamA), stranger, 5);
		proto.OnPacket(NegotiationProtocol::MakeDecline(kSteamB, stranger), kSteamB, 5);
		proto.OnPacket(NegotiationProtocol::MakeDecline(stranger, kSteamA), kSteamB, 5);

		// Assert
		EXPECT(proto.Mode() == BackendMode::Negotiating);
	}

	void TestGameProfiles()
	{
		using namespace GekkoAddon::Infra;

		EXPECT(FindGameProfile("uni2") == &kUni2Profile);
		EXPECT(FindGameProfile("mbtl") == &kMbtlProfile);
		EXPECT(FindGameProfile("other") == nullptr);
		EXPECT(FindGameProfile(nullptr) == nullptr);

		EXPECT(!kUni2Profile.addPlayerTakesSteamId);
		EXPECT(kUni2Profile.ggpoWire == GgpoWire::LegacyP2P);
		EXPECT(kUni2Profile.description.remoteSteamId == 0x5c);
		EXPECT(kUni2Profile.description.spectatorSteamId == 0x44);
		EXPECT(kUni2Profile.description.spectatorCount == 0x278);

		EXPECT(kMbtlProfile.addPlayerTakesSteamId);
		EXPECT(kMbtlProfile.ggpoWire == GgpoWire::NetworkingMessages);
		EXPECT(kMbtlProfile.description.remoteSteamId == 0x18);
		EXPECT(kMbtlProfile.description.spectatorSteamId == 0x00);
		EXPECT(kMbtlProfile.description.spectatorCount == 0x22c);
		EXPECT(strcmp(kMbtlProfile.lobbyGekkoKey, kUni2Profile.lobbyGekkoKey) != 0);
	}

	void TestMbtlPlayerRoundTrip()
	{
		using namespace GekkoAddon::Infra;

		MbtlGgpoPlayer source = {};
		source.size = sizeof(source);
		source.type = kGgpoPlayerTypeRemote;
		source.playerNum = 2;
		strcpy_s(source.ipAddress, "127.0.0.1");
		source.port = 0xe4a;

		const GgpoPlayer player = ToGgpoPlayer(source, &kSteamB);
		EXPECT(player.size == static_cast<int32_t>(sizeof(GgpoPlayer)));
		EXPECT(player.type == kGgpoPlayerTypeRemote);
		EXPECT(player.playerNum == 2);
		EXPECT(strcmp(player.ipAddress, "127.0.0.1") == 0);
		EXPECT(player.port == 0xe4a);
		EXPECT(SteamIdOf(player) == kSteamB);

		const MbtlGgpoPlayer back = ToMbtlPlayer(player);
		EXPECT(memcmp(&back, &source, sizeof(back)) == 0);
		EXPECT(SteamIdOf(ToGgpoPlayer(source, nullptr)) == 0);
	}

	struct FakeSession
	{
		const void* vtable = nullptr;
		GekkoAddon::Infra::GgpoPlayer uni2 = {};
		GekkoAddon::Infra::MbtlGgpoPlayer mbtl = {};
		uint64_t steamId = 0;
	};

	int __fastcall FakeAddPlayer(void* self, void*, const GekkoAddon::Infra::GgpoPlayer* player, int* handle)
	{
		static_cast<FakeSession*>(self)->uni2 = *player;
		*handle = 1;
		return 0;
	}

	int __fastcall FakeAddPlayerWithSteamId(void* self, void*, const GekkoAddon::Infra::MbtlGgpoPlayer* player,
		int* handle, const uint64_t* steamId)
	{
		static_cast<FakeSession*>(self)->mbtl = *player;
		static_cast<FakeSession*>(self)->steamId = *steamId;
		*handle = 2;
		return 0;
	}

	void TestAddPlayerUsesTheGamesSignature()
	{
		using namespace GekkoAddon::Infra;

		GgpoPlayer player = {};
		player.type = kGgpoPlayerTypeRemote;
		player.playerNum = 2;
		player.steamLow = static_cast<uint32_t>(kSteamA);
		player.steamHigh = static_cast<uint32_t>(kSteamA >> 32);

		GgpoSessionVTable uni2Table = {};
		uni2Table.addPlayer = &FakeAddPlayer;
		FakeSession uni2Session;
		uni2Session.vtable = &uni2Table;
		int handle = 0;
		EXPECT(AddPlayerToSession(&uni2Session, player, false, &handle) == 0);
		EXPECT(handle == 1 && SteamIdOf(uni2Session.uni2) == kSteamA);

		GgpoSessionVTableWithSteamId mbtlTable = {};
		mbtlTable.addPlayer = &FakeAddPlayerWithSteamId;
		FakeSession mbtlSession;
		mbtlSession.vtable = &mbtlTable;
		EXPECT(AddPlayerToSession(&mbtlSession, player, true, &handle) == 0);
		EXPECT(handle == 2 && mbtlSession.steamId == kSteamA);
		EXPECT(mbtlSession.mbtl.playerNum == 2 && mbtlSession.mbtl.size == 0x30);
	}

	void TestNegotiationAnswersPingAndLateCommit()
	{
		// Arrange
		NegotiationProtocol proto;
		proto.Begin(kSteamA, kSteamB, true, LobbyPeerKnowledge::Unknown, 0);
		WirePacket ping = PacketFrom(kSteamB, kSteamA, WireKind::Ping);
		ping.stamp = 1234;

		// Act
		const Outbox pong = proto.OnPacket(ping, kSteamB, 10);

		// Assert
		EXPECT(pong.count == 1);
		EXPECT(pong.packets[0].kind == static_cast<uint8_t>(WireKind::Pong));
		EXPECT(pong.packets[0].stamp == 1234);

		// Arrange
		NegotiationProtocol a;
		NegotiationProtocol b;
		a.Begin(kSteamA, kSteamB, true, LobbyPeerKnowledge::HasGekkoNet, 0);
		b.Begin(kSteamB, kSteamA, true, LobbyPeerKnowledge::HasGekkoNet, 0);
		RunHandshake(a, b, 20, 1500);

		// Act
		const Outbox reply = a.OnPacket(PacketFrom(kSteamB, kSteamA, WireKind::Commit), kSteamB, 2000);

		// Assert
		EXPECT(reply.count == 1);
		EXPECT(reply.packets[0].kind == static_cast<uint8_t>(WireKind::Commit));
		EXPECT((reply.packets[0].flags & GekkoAddon::Domain::kWireFlagHaveYourCommit) != 0);

		// Arrange
		WirePacket acknowledged = PacketFrom(kSteamB, kSteamA, WireKind::Commit);
		acknowledged.flags = GekkoAddon::Domain::kWireFlagHaveYourCommit;

		// Act
		const Outbox silence = a.OnPacket(acknowledged, kSteamB, 2100);

		// Assert
		EXPECT(silence.count == 0);
	}

	void TestNegotiationDropsImplausiblePong()
	{
		// Arrange
		NegotiationProtocol proto;
		proto.Begin(kSteamA, kSteamB, true, LobbyPeerKnowledge::Unknown, 5000);
		WirePacket future = PacketFrom(kSteamB, kSteamA, WireKind::Pong);
		future.stamp = 9000;
		WirePacket ancient = PacketFrom(kSteamB, kSteamA, WireKind::Pong);
		ancient.stamp = 1;

		// Act
		proto.OnPacket(future, kSteamB, 5010);
		proto.OnPacket(ancient, kSteamB, 5010);

		// Assert
		EXPECT(proto.LocalLink().samples == 0);
	}

	void TestParseWirePacket()
	{
		// Arrange
		WirePacket packet = NegotiationProtocol::MakeDecline(kSteamA, kSteamB);
		WirePacket out = {};
		const uint32_t wrongMagic = 0x12345678u;
		const uint8_t shortHeader[3] = { 0x47, 0x4B, 0x4E };

		// Act & Assert
		EXPECT(NegotiationProtocol::Parse(&packet, static_cast<int>(sizeof(packet)), out));
		EXPECT(out.senderSteamId == kSteamA);
		EXPECT(NegotiationProtocol::Parse(&packet, 7, out));
		EXPECT(out.senderSteamId == 0);
		EXPECT(!NegotiationProtocol::Parse(&wrongMagic, static_cast<int>(sizeof(wrongMagic)), out));
		EXPECT(!NegotiationProtocol::Parse(shortHeader, static_cast<int>(sizeof(shortHeader)), out));
		EXPECT(!NegotiationProtocol::Parse(nullptr, 64, out));
	}

	void TestPacingPolicy()
	{
		// Arrange
		PacingPolicy pacer;
		pacer.Reset(100);
		const int warm = pacer.WarmupFrames();

		// Startup warmup suppresses false holds while AdvantageHistory fills.
		EXPECT(!pacer.Step(4.0f, 0));
		EXPECT(!pacer.Step(4.0f, warm - 1));

		// Dead zone and negative advantage never hold.
		for (int i = 0; i < 60; ++i)
		{
			EXPECT(!pacer.Step(-3.0f, warm + i));
			EXPECT(!pacer.Step(0.0f, warm + i));
			EXPECT(!pacer.Step(0.5f, warm + i));
			EXPECT(!pacer.Step(0.74f, warm + i));
		}

		// A +1.0F lead holds once and suppresses a duplicate hold while the 26-frame average decays.
		pacer.Reset(100);
		EXPECT(pacer.Step(1.0f, warm));
		int extraHolds = 0;
		for (int i = 1; i <= 30; ++i)
		{
			const float decayingAhead = 1.0f * (1.0f - static_cast<float>(i) / 30.0f);
			if (pacer.Step(decayingAhead, warm + i))
				++extraHolds;
		}
		EXPECT(extraHolds == 0);

		// Closed-loop simulation of a +5.0F peer hitch with a 26-frame averaging window.
		pacer.Reset(100);
		float trueLead = 5.0f;
		float history[26] = {};
		for (float& v : history)
			v = trueLead;
		int holds = 0;
		int minGap = 999;
		int lastHold = -999;
		for (int f = 0; f < 180; ++f)
		{
			float avg = 0.0f;
			for (float v : history)
				avg += v;
			avg /= 26.0f;

			if (pacer.Step(avg, warm + f))
			{
				++holds;
				if (lastHold >= 0 && f - lastHold < minGap)
					minGap = f - lastHold;
				lastHold = f;
				trueLead -= 1.0f;
			}
			history[f % 26] = trueLead;
		}
		EXPECT(holds >= 4 && holds <= 6);
		EXPECT(minGap >= PacingPolicy::kFastSpacingFrames);
		EXPECT(trueLead >= -0.5f && trueLead <= 0.75f);
	}

	void TestTwoPeerPacing50msTo250ms()
	{
		// Two-peer closed-loop simulator with real 26-frame AdvantageHistory and RTT wire lag.
		auto runScenario = [](int rttMs, int peerBHitchFrames, int delayA, int delayB)
		{
			const int oneWay = (std::max)(1, static_cast<int>(std::lround((rttMs / 2.0) / 16.6667)));

			struct Peer
			{
				int frame = 0;
				int delay = 1;
				int lastRecv = -1;
				int localAdv = 0;
				int remoteAdv = 0;
				int histLocal[26] = {};
				int histRemote[26] = {};
				int holds = 0;
				int lastHoldTick = -999;
				int minGap = 999;
				PacingPolicy pacer;

				float AvgAhead() const
				{
					float sl = 0.0f;
					float sr = 0.0f;
					for (int i = 0; i < 26; ++i)
					{
						sl += static_cast<float>(histLocal[i]);
						sr += static_cast<float>(histRemote[i]);
					}
					return ((sl / 26.0f) - (sr / 26.0f)) / 2.0f;
				}
			};

			struct Msg { int deliverTick; bool toA; int frame; bool isAck; int adv; };
			std::vector<Msg> wire;

			Peer a;
			Peer b;
			a.delay = delayA;
			b.delay = delayB;
			a.pacer.Reset(rttMs);
			b.pacer.Reset(rttMs);

			for (int tick = 0; tick < 600; ++tick)
			{
				// Deliver in-flight inputs and acks
				std::vector<Msg> next;
				for (const Msg& m : wire)
				{
					if (m.deliverTick > tick)
					{
						next.push_back(m);
						continue;
					}
					Peer& dst = m.toA ? a : b;
					if (m.isAck)
					{
						dst.remoteAdv = m.adv;
					}
					else if (m.frame > dst.lastRecv)
					{
						dst.lastRecv = m.frame;
						const int adv = dst.frame - m.frame + dst.delay;
						next.push_back({ tick + oneWay, !m.toA, m.frame, true, adv });
					}
				}
				wire.swap(next);

				// Peer A steps (never hitches)
				if (a.pacer.Step(a.AvgAhead(), a.frame))
				{
					++a.holds;
					if (a.lastHoldTick >= 0 && tick - a.lastHoldTick < a.minGap)
						a.minGap = tick - a.lastHoldTick;
					a.lastHoldTick = tick;
				}
				else
				{
					const int sentFrame = a.frame + a.delay;
					wire.push_back({ tick + oneWay, false, sentFrame, false, 0 });
					a.localAdv = a.frame - a.lastRecv + a.delay;
					a.histLocal[a.frame % 26] = a.localAdv;
					a.histRemote[a.frame % 26] = a.remoteAdv;
					++a.frame;
				}

				// Peer B hitches for peerBHitchFrames starting at tick 60
				const bool bHitched = tick >= 60 && tick < 60 + peerBHitchFrames;
				if (!bHitched)
				{
					if (b.pacer.Step(b.AvgAhead(), b.frame))
					{
						++b.holds;
					}
					else
					{
						const int sentFrame = b.frame + b.delay;
						wire.push_back({ tick + oneWay, true, sentFrame, false, 0 });
						b.localAdv = b.frame - b.lastRecv + b.delay;
						b.histLocal[b.frame % 26] = b.localAdv;
						b.histRemote[b.frame % 26] = b.remoteAdv;
						++b.frame;
					}
				}
			}

			const int expectedGap = delayB - delayA;
			const int actualGap = a.frame - b.frame;
			EXPECT(std::abs(actualGap - expectedGap) <= 1);
			EXPECT(b.holds == 0);
			if (peerBHitchFrames > 0)
			{
				EXPECT(a.holds > 0);
				EXPECT(a.minGap >= PacingPolicy::kFastSpacingFrames);
			}
			else
			{
				EXPECT(a.holds == 0);
			}
		};

		// Clean steady matches at 50 ms and 250 ms: zero holds on either side
		runScenario(50, 0, 2, 2);
		runScenario(250, 0, 6, 6);
		// 50 ms RTT, 12F peer hitch, symmetric delay
		runScenario(50, 12, 2, 2);
		// 117 ms RTT (Pato match), 16F peer hitch, symmetric delay
		runScenario(117, 16, 1, 1);
		// 250 ms RTT, 18F peer hitch, symmetric delay
		runScenario(250, 18, 6, 6);
		// 250 ms RTT, 12F peer hitch, asymmetric setups (A has runahead=2 -> delay 6, B has runahead=0 -> delay 4)
		runScenario(250, 12, 6, 4);
		// 151 ms and 317 ms with the auto curve: delay 2F and 3F plus runahead 2
		runScenario(151, 0, 4, 4);
		runScenario(151, 12, 4, 4);
		runScenario(317, 0, 5, 5);
		runScenario(317, 18, 5, 5);
		runScenario(317, 12, 5, 3);
	}

	void TestResolvePredictionWindowManualDelay()
	{
		// 250 ms RTT + 10 ms jitter -> oneWay=8F: auto delay=4 -> window=10; manual delay=1 -> window=13
		const LinkQuality link250 = Link(250, 10, 8);
		EXPECT(AutoTuning::ResolvePredictionWindow(link250, 4) == 10);
		EXPECT(AutoTuning::ResolvePredictionWindow(link250, 1) == 13);
		EXPECT(AutoTuning::ResolvePredictionWindow(link250, 0) == 14);
		// 50 ms RTT + 4 ms jitter -> oneWay=2F: manual delay=0 -> window=8; delay=1 -> window=7
		const LinkQuality link50 = Link(50, 4, 8);
		EXPECT(AutoTuning::ResolvePredictionWindow(link50, 0) == 8);
		EXPECT(AutoTuning::ResolvePredictionWindow(link50, 1) == 7);
	}

	void TestRollbackWindow()
	{
		// Arrange
		RollbackWindow window;

		// Act & Assert
		EXPECT(window.Max() == 0);

		window.Push(3);
		for (int i = 1; i < RollbackWindow::kFrames; ++i)
			window.Push(0);
		EXPECT(window.Max() == 3);

		window.Push(0);
		EXPECT(window.Max() == 0);

		window.Push(900);
		window.Push(-4);
		EXPECT(window.Max() == 255);

		window.Reset();
		EXPECT(window.Max() == 0);
	}

	void TestReadoutText()
	{
		// Arrange
		char text[64] = {};
		char tiny[4] = {};

		// Act & Assert
		EXPECT(GekkoAddon::Domain::ReadoutText::Format(text, sizeof(text), 2, 3));
		EXPECT(strcmp(text, "GEKKONET  2F  RB 3") == 0);
		EXPECT(GekkoAddon::Domain::ReadoutText::Format(text, sizeof(text), 0, 0));
		EXPECT(strcmp(text, "GEKKONET  0F  RB 0") == 0);
		EXPECT(GekkoAddon::Domain::ReadoutText::Format(text, sizeof(text), 4, 1, 2));
		EXPECT(strcmp(text, "GEKKONET  4F (RA 2)  RB 1") == 0);
		EXPECT(GekkoAddon::Domain::ReadoutText::Format(text, sizeof(text), 2, 0, 4, 68));
		EXPECT(strcmp(text, "GEKKONET  2F (RA 4)  RB 0  68ms") == 0);
		EXPECT(GekkoAddon::Domain::ReadoutText::Format(text, sizeof(text), 1, 0, 0, 35));
		EXPECT(strcmp(text, "GEKKONET  1F  RB 0  35ms") == 0);
		EXPECT(!GekkoAddon::Domain::ReadoutText::Format(tiny, sizeof(tiny), 2, 3));
		EXPECT(!GekkoAddon::Domain::ReadoutText::Format(nullptr, 64, 2, 3));

		EXPECT(GekkoAddon::Domain::ReadoutText::FormatSpectatorHeader(text, sizeof(text), 68));
		EXPECT(strcmp(text, "GEKKONET  68ms") == 0);
		EXPECT(GekkoAddon::Domain::ReadoutText::FormatSpectatorHeader(text, sizeof(text), 0));
		EXPECT(strcmp(text, "GEKKONET") == 0);
		EXPECT(!GekkoAddon::Domain::ReadoutText::FormatSpectatorHeader(tiny, sizeof(tiny), 68));
		EXPECT(!GekkoAddon::Domain::ReadoutText::FormatSpectatorHeader(nullptr, 64, 68));

		EXPECT(GekkoAddon::Domain::ReadoutText::FormatSpectatorSide(text, sizeof(text), 2, 4));
		EXPECT(strcmp(text, "2F (RA 4)") == 0);
		EXPECT(GekkoAddon::Domain::ReadoutText::FormatSpectatorSide(text, sizeof(text), 1, 0));
		EXPECT(strcmp(text, "1F (RA 0)") == 0);
		EXPECT(GekkoAddon::Domain::ReadoutText::FormatSpectatorSide(text, sizeof(text), 2, -1));
		EXPECT(strcmp(text, "2F") == 0);
		EXPECT(!GekkoAddon::Domain::ReadoutText::FormatSpectatorSide(text, sizeof(text), -1, 0));
		EXPECT(!GekkoAddon::Domain::ReadoutText::FormatSpectatorSide(tiny, sizeof(tiny), 2, 4));
		EXPECT(!GekkoAddon::Domain::ReadoutText::FormatSpectatorSide(nullptr, 64, 2, 4));
	}

	void TestSoundRewindFramesRolledBack()
	{
		// Act & Assert
		EXPECT(SoundRewind::FramesRolledBack(100, 95, 0) == 4);
		EXPECT(SoundRewind::FramesRolledBack(100, 99, 0) == 0);
		EXPECT(SoundRewind::FramesRolledBack(100, 99, 2) == 2);
		EXPECT(SoundRewind::FramesRolledBack(100, 95, 3) == 7);
		EXPECT(SoundRewind::FramesRolledBack(100, 120, 0) == 0);
	}

	void TestSoundRewindSimFrameBefore()
	{
		// Act & Assert
		EXPECT(SoundRewind::SimFrameBefore(0, 2) == -2);
		EXPECT(SoundRewind::SimFrameBefore(10, 0) == 10);
		EXPECT(SoundRewind::SimFrameBefore(10, 4) == 6);
	}

	void TestSoundRewindOpenAndClose()
	{
		// Arrange
		SoundRewind rewind;

		// Act & Assert
		EXPECT(!rewind.IsOpen());
		EXPECT(!rewind.Close());

		rewind.OpenedByLoad();
		EXPECT(rewind.IsOpen());
		EXPECT(rewind.Close());
		EXPECT(!rewind.IsOpen());
		EXPECT(!rewind.Close());

		rewind.OpenedDirectly();
		rewind.OpenedByLoad();
		EXPECT(rewind.Close());
		EXPECT(rewind.Loads() == 2);
		EXPECT(rewind.DirectOpens() == 1);
	}

	// CSoundEffect_Manager (0x9a46f0 in 1.43) as decompiled: load_game_state 0x1c10c0, log_game_state 0x1c1250,
	// the rollback match in 0x4da240 and the stamp in 0x4da540.
	class FakeSoundManager
	{
	public:
		struct Instance
		{
			int frame;
			int id;
			int stamp;
			bool pending;
			bool stopped;
		};

		int netplayFrame = 0;
		int simFrame = 0;
		bool rollback = false;
		std::vector<Instance> instances;

		void LoadGameState(int framesRolledBack)
		{
			for (Instance& instance : instances)
				instance.pending = false;

			simFrame = netplayFrame - framesRolledBack;
			for (Instance& instance : instances)
			{
				if (!instance.stopped && instance.stamp >= simFrame + 1)
					instance.pending = true;
			}
			rollback = true;
		}

		void OpenDirectly(int frame)
		{
			simFrame = frame;
			rollback = true;
		}

		void LogGameState()
		{
			rollback = false;
			for (Instance& instance : instances)
			{
				if (!instance.pending)
					continue;

				instance.pending = false;
				instance.stopped = true;
			}
		}

		void Play(int frame, int id)
		{
			const int stamp = rollback ? simFrame : netplayFrame;
			for (Instance& instance : instances)
			{
				if (rollback && instance.pending && instance.stamp == stamp && instance.id == id)
				{
					instance.pending = false;
					return;
				}
			}
			instances.push_back({ frame, id, stamp, false, false });
		}
	};

	struct AudioTally
	{
		int duplicates = 0;
		int missing = 0;
		int leftovers = 0;
		int cuts = 0;

		bool Clean() const { return duplicates == 0 && missing == 0 && leftovers == 0 && cuts == 0; }
	};

	class RunaheadAudioModel
	{
	public:
		static constexpr int kPredictedInput = 0;
		static constexpr int kInputSoundId = 7;
		static constexpr int kStepSoundId = 100;

		RunaheadAudioModel(int runahead, int confirmLag, int stallEvery, bool legacy)
			: m_runahead(runahead), m_confirmLag(confirmLag), m_stallEvery(stallEvery), m_legacy(legacy)
		{
		}

		AudioTally Run(int ticks)
		{
			constexpr int kCleanTail = 12;
			for (int tick = 0; tick < ticks; ++tick)
			{
				const bool stall = m_stallEvery > 0 && tick > 0 && tick % m_stallEvery == 0 && tick < ticks - kCleanTail;
				UpdateSessionLikeGekkoLib(stall);
			}
			return Tally();
		}

	private:
		static int TrueInput(int frame) { return frame % 7 == 3 ? 1 : 0; }

		int InputFor(int frame) const { return frame <= m_confirmed ? TrueInput(frame) : kPredictedInput; }

		void Simulate(int frame)
		{
			const int input = InputFor(frame);
			if (frame % 3 == 0)
				m_game.Play(frame, kStepSoundId + input);
			if (input != kPredictedInput)
				m_game.Play(frame, kInputSoundId);
		}

		void Load(int loadedFrame)
		{
			const int rolledBack = m_legacy
				? (std::max)(0, m_game.netplayFrame - (loadedFrame + 1))
				: SoundRewind::FramesRolledBack(m_game.netplayFrame, loadedFrame, m_runahead);
			m_game.LoadGameState(rolledBack);
			m_rewind.OpenedByLoad();
		}

		void Resimulate(int frame)
		{
			if (!m_legacy && !m_rewind.IsOpen())
			{
				m_game.OpenDirectly(SoundRewind::SimFrameBefore(frame, m_runahead));
				m_rewind.OpenedDirectly();
			}
			++m_game.simFrame;
			Simulate(frame);
		}

		void CloseRewind()
		{
			if (m_rewind.Close())
				m_game.LogGameState();
		}

		void Display(int frame)
		{
			CloseRewind();
			++m_game.netplayFrame;
			Simulate(frame);
		}

		int FirstMispredicted(int newlyConfirmed) const
		{
			const int last = (std::min)(newlyConfirmed, m_current - 1);
			for (int frame = m_confirmed + 1; frame <= last; ++frame)
			{
				if (TrueInput(frame) != kPredictedInput)
					return frame;
			}
			return -1;
		}

		void UpdateSessionLikeGekkoLib(bool stall)
		{
			const int newlyConfirmed = m_current - m_confirmLag;
			const int rollbackFrom = FirstMispredicted(newlyConfirmed);
			if (stall && (m_runahead > 0 || rollbackFrom < 0))
				return;

			const int rolledFrom = m_current;
			m_confirmed = (std::max)(m_confirmed, newlyConfirmed);
			if (m_runaheadSaved && rollbackFrom < 0)
				Load(m_current - 1);
			m_runaheadSaved = false;

			if (rollbackFrom >= 0)
			{
				Load(rollbackFrom - 1);
				for (int frame = rollbackFrom; frame < rolledFrom; ++frame)
					Resimulate(frame);
			}

			if (stall)
			{
				CloseRewind();
				return;
			}

			if (m_runahead == 0)
			{
				Display(m_current++);
				CloseRewind();
				return;
			}

			Resimulate(m_current++);
			m_runaheadSaved = true;
			for (int ahead = 0; ahead < m_runahead; ++ahead)
			{
				if (ahead == m_runahead - 1)
					Display(m_current + ahead);
				else
					Resimulate(m_current + ahead);
			}
		}

		int CountAudible(int frame, int id) const
		{
			int count = 0;
			for (const FakeSoundManager::Instance& instance : m_game.instances)
			{
				if (instance.frame == frame && instance.id == id && !instance.stopped)
					++count;
			}
			return count;
		}

		bool Expected(const FakeSoundManager::Instance& instance) const
		{
			const int input = TrueInput(instance.frame);
			if (instance.id == kInputSoundId)
				return input != kPredictedInput;

			return instance.frame % 3 == 0 && instance.id == kStepSoundId + input;
		}

		AudioTally Tally() const
		{
			AudioTally tally;
			for (int frame = 0; frame <= m_confirmed; ++frame)
			{
				const int input = TrueInput(frame);
				if (frame % 3 == 0)
				{
					const int audible = CountAudible(frame, kStepSoundId + input);
					tally.missing += audible == 0 ? 1 : 0;
					tally.duplicates += audible > 1 ? audible - 1 : 0;
				}
				if (input != kPredictedInput)
				{
					const int audible = CountAudible(frame, kInputSoundId);
					tally.missing += audible == 0 ? 1 : 0;
					tally.duplicates += audible > 1 ? audible - 1 : 0;
				}
			}

			for (const FakeSoundManager::Instance& instance : m_game.instances)
			{
				if (instance.frame > m_confirmed)
					continue;

				if (!Expected(instance) && !instance.stopped)
					++tally.leftovers;
				if (Expected(instance) && instance.stopped)
					++tally.cuts;
			}
			return tally;
		}

		int m_runahead;
		int m_confirmLag;
		int m_stallEvery;
		bool m_legacy;
		FakeSoundManager m_game;
		SoundRewind m_rewind;
		int m_current = 0;
		int m_confirmed = -1;
		bool m_runaheadSaved = false;
	};

	void TestRunaheadAudioPlaysEachSoundOnce()
	{
		constexpr int kTicks = 900;
		const int confirmLags[] = { 2, 4, 6, 10 };
		const int stallPatterns[] = { 0, 37 };

		for (int runahead = 0; runahead <= AutoTuning::kMaxRunahead; ++runahead)
		{
			for (int lag : confirmLags)
			{
				for (int stallEvery : stallPatterns)
				{
					// Act
					const AudioTally tally = RunaheadAudioModel(runahead, lag, stallEvery, false).Run(kTicks);

					// Assert
					EXPECT(tally.Clean());
					if (!tally.Clean())
					{
						fprintf(stderr, "  runahead %d lag %d stall %d: %d duplicates, %d missing, %d leftovers, %d cuts\n",
							runahead, lag, stallEvery, tally.duplicates, tally.missing, tally.leftovers, tally.cuts);
					}
				}
			}
		}
	}

	void TestRunaheadAudioModelReproducesTheReportedBug()
	{
		// Act
		const AudioTally legacyRunahead = RunaheadAudioModel(2, 6, 0, true).Run(900);
		const AudioTally legacyNoRunahead = RunaheadAudioModel(0, 6, 0, true).Run(900);

		// Assert
		EXPECT(legacyRunahead.duplicates > 0);
		EXPECT(legacyRunahead.cuts > 0);
		EXPECT(legacyNoRunahead.Clean());
	}

	void TestAutoTuningAcrossTestedPings()
	{
		struct Expectation
		{
			int rttMs;
			int jitterMs;
			int delay;
			int runahead;
			int window;
		};

		const Expectation table[] = {
			{ 50, 0, 1, 1, 7 },
			{ 117, 0, 1, 2, 9 },
			{ 151, 1, 2, 2, 9 },
			{ 250, 0, 3, 2, 11 },
			{ 317, 0, 3, 2, 13 },
			{ 350, 10, 3, 2, 14 },
		};

		for (const Expectation& row : table)
		{
			// Arrange
			const LinkQuality link = Link(row.rttMs, row.jitterMs);

			// Act
			const Tuning tuning = AutoTuning::ForLink(link);
			const int delay = AutoTuning::ResolveDelay(GekkoAddon::Core::kAutoInputDelay, tuning);
			const int window = AutoTuning::ResolvePredictionWindow(link, delay);
			const int defaultRunahead = AutoTuning::ResolveRunahead(GekkoAddon::Core::kDefaultRunahead, link, delay);
			const int disabledRunahead = AutoTuning::ResolveRunahead(0, link, delay);

			// Assert
			EXPECT(delay == row.delay);
			EXPECT(defaultRunahead == row.runahead);
			EXPECT(disabledRunahead == 0);
			EXPECT(window == row.window);
			EXPECT(delay + defaultRunahead <= AutoTuning::kMaxTotalDelay);
		}
	}

	void TestManualDelayKeepsFourFrames()
	{
		// Arrange
		const Tuning tuning = AutoTuning::ForLink(Link(317, 0));

		// Act & Assert
		EXPECT(AutoTuning::ParseDelaySetting("4") == 4);
		EXPECT(AutoTuning::ResolveDelay(4, tuning) == 4);
		EXPECT(tuning.inputDelay == AutoTuning::kMaxAutoDelay);
	}

	void TestMicroProfilerAndStrideRecommendation()
	{
		GekkoAddon::Domain::SessionProfile prof;
		for (int i = 0; i < 60; ++i)
		{
			prof.saveUs.Add(900);
			prof.advanceUs.Add(350);
			prof.loadUs.Add(400);
		}

		EXPECT(prof.saveUs.Count() == 60);
		EXPECT(prof.saveUs.MinUs() == 900);
		EXPECT(prof.saveUs.MaxUs() == 900);
		EXPECT(prof.saveUs.PercentileUs(0.50) >= 512 && prof.saveUs.PercentileUs(0.50) <= 1024);
		const int stride = prof.RecommendedSaveStride(6, 4);
		EXPECT(stride >= 2 && stride <= 4);

		// Low rollback rate should favor sparser checkpointing; high rollback rate should pull stride down.
		const int lowRbStride = prof.RecommendedSaveStrideForRate(0.02, 4);
		const int highRbStride = prof.RecommendedSaveStrideForRate(0.80, 4);
		EXPECT(lowRbStride >= highRbStride);
		EXPECT(lowRbStride >= 3);
	}

	void TestPhaseAlignerAsymmetricWasteReducesCombined()
	{
		GekkoAddon::Domain::PhaseAligner aligner;
		aligner.ConfigureDisplay(120.0, 2, true);

		// Asymmetric waste: wL=0.93, wR=0.25 -> combined 1.18, optimal shift = +0.16F -> both sides ~0.09.
		// On 120Hz (half-frame slots), 0.16F snaps to 0 (no slot improves it), while on 240Hz (quarter-frame slots),
		// 0.25F reduces combined waste cleanly.
		aligner.ConfigureDisplay(240.0, 4, true);
		for (int i = 0; i < 60; ++i)
		{
			aligner.AddSample(15500, 4167, 0.5);
			aligner.StepOffsetNs();
		}
		EXPECT(aligner.CurrentOffsetNs() > 0);
		EXPECT(aligner.CurrentOffsetNs() <= 4500000);
	}

	void TestClockFilterControlHoldDoesNotDoublePredict()
	{
		GekkoAddon::Domain::ClockFilter kf;
		kf.Reset();
		for (int i = 0; i < 150; ++i)
		{
			kf.Predict(0.0f);
			kf.Update(1.0f);
		}
		const float before = kf.OffsetFrames();
		const float driftBefore = kf.DriftPerFrame();
		kf.ApplyControlHold(1.0f);
		EXPECT(std::fabs((before - 1.0f) - kf.OffsetFrames()) < 1e-5f);
		EXPECT(std::fabs(driftBefore - kf.DriftPerFrame()) < 1e-7f);
	}

	void TestSpectatorAckClampsOverflow()
	{
		GekkoAddon::Domain::SpectatorHostStream host;
		host.Reset(kSteamA);

		std::vector<GekkoAddon::Domain::SpectatorHostStream::OutPacket> out;
		const GekkoAddon::Domain::SpectatorHeader join =
			GekkoAddon::Domain::SpectatorCodec::MakeControl(
				GekkoAddon::Domain::SpectatorPacketKind::JoinRequest, kSteamB, 0);
		EXPECT(host.OnPacket(&join, sizeof(join), kSteamB, 100, 50, out));

		const GekkoAddon::Domain::SpectatorHeader hostileAck =
			GekkoAddon::Domain::SpectatorCodec::MakeControl(
				GekkoAddon::Domain::SpectatorPacketKind::Ack, kSteamB, 0x7FFFFFF0);
		out.clear();
		EXPECT(host.OnPacket(&hostileAck, sizeof(hostileAck), kSteamB, 150, 50, out));

		GekkoAddon::Core::InputHistory history;
		history.Allocate();
		uint8_t row[GekkoAddon::Core::kTotalInputBytes] = {};
		for (int f = 0; f <= 60; ++f)
			history.Record(f, row, sizeof(row));

		out.clear();
		host.Pump(history, 60, 200, out);
		EXPECT(!out.empty());
	}

	void TestPacketDeduplicatorWrapAndWindow()
	{
		using Path = GekkoAddon::Domain::PacketDeduplicator::Path;
		GekkoAddon::Domain::PacketDeduplicator dedup;
		EXPECT(dedup.Accept(0, Path::Primary));
		EXPECT(!dedup.Accept(0, Path::Secondary));
		EXPECT(dedup.Accept(1, Path::Secondary));
		EXPECT(dedup.Accept(5, Path::Primary));
		EXPECT(dedup.Accept(3, Path::Secondary));
		EXPECT(!dedup.Accept(3, Path::Primary));
		EXPECT(dedup.Accept(65535, Path::Primary));
		EXPECT(!dedup.Accept(65535, Path::Secondary));
		EXPECT(dedup.Accept(70, Path::Primary));
		EXPECT(!dedup.Accept(1, Path::Primary));
		EXPECT(dedup.PrimaryWins() == 4);
		EXPECT(dedup.SecondaryWins() == 2);
		EXPECT(dedup.DuplicatesDropped() == 4);
	}

	void TestClockFilterDriftAndOutlierRejection()
	{
		GekkoAddon::Domain::ClockFilter kf;
		kf.Reset();
		const float trueDriftPerFrame = 0.001f;
		float trueTheta = 0.0f;

		for (int i = 0; i < 600; ++i)
		{
			kf.Predict(0.0f);
			trueTheta += trueDriftPerFrame;
			const float measured = (i == 200 || i == 400) ? (trueTheta + 8.0f) : trueTheta;
			kf.Update(measured);
		}

		EXPECT(kf.IsPrimed());
		EXPECT(std::fabs(kf.DriftPerFrame() - trueDriftPerFrame) < 0.0005f);
		EXPECT(std::fabs(kf.OffsetFrames() - trueTheta) < 0.25f);
	}

	void TestPhaseAligner60HzVs120Hz()
	{
		GekkoAddon::Domain::PhaseAligner aligner;
		aligner.ConfigureDisplay(60.0, 1, true);
		EXPECT(!aligner.IsActive());
		for (int i = 0; i < 40; ++i)
		{
			aligner.AddSample(12000, 12000, 1.0);
			EXPECT(aligner.StepOffsetNs() == 0);
		}

		aligner.Reset();
		aligner.ConfigureDisplay(120.0, 2, true);
		EXPECT(aligner.IsActive());
		for (int i = 0; i < 80; ++i)
		{
			aligner.AddSample(13000, 13000, 1.0);
			aligner.StepOffsetNs();
		}
		EXPECT(aligner.CurrentOffsetNs() != 0);
		EXPECT(std::llabs(aligner.CurrentOffsetNs()) <= 8333333);
	}

	void TestStreamingQuantileP50AndP99()
	{
		GekkoAddon::Domain::StreamingQuantile p50(0.50, 0);
		GekkoAddon::Domain::StreamingQuantile p99(0.99, 0);

		for (int i = 0; i < 1000; ++i)
		{
			const double sample = (i % 40 == 0) ? 240.0 : (80.0 + static_cast<double>(i % 20));
			p50.Add(sample);
			p99.Add(sample);
		}

		EXPECT(p50.Value() >= 84.0 && p50.Value() <= 96.0);
		EXPECT(p99.Value() >= 180.0 && p99.Value() <= 245.0);
	}

	void TestAdaptiveTuningWindowAndRoundBoundary()
	{
		GekkoAddon::Domain::AdaptiveTuning adapt;
		adapt.Reset(1, 7, true);

		for (int i = 0; i < 60; ++i)
			adapt.AddRttSampleMs(210.0);

		const int win = adapt.RecommendedWindow(1);
		EXPECT(win >= 9 && win <= 15);
		adapt.NotifyStall();
		EXPECT(adapt.RecommendedWindow(1) >= win);
		EXPECT(adapt.EvaluateRoundBoundaryDelay(0) == 1);
		const int round1Delay = adapt.EvaluateRoundBoundaryDelay(1);
		EXPECT(round1Delay >= 2 && round1Delay <= 3);
		EXPECT(adapt.EvaluateRoundBoundaryDelay(1) == round1Delay);
	}

	void TestSpectatorStreamCompressionAndMidMatchJoin()
	{
		GekkoAddon::Core::InputHistory history;
		history.Allocate();

		constexpr int kTotalFrames = 1800;
		for (int f = 0; f < kTotalFrames; ++f)
		{
			uint8_t row[GekkoAddon::Core::kTotalInputBytes] = {};
			row[0] = static_cast<uint8_t>((f / 15) % 9);
			row[1] = (f % 30 == 0) ? 1 : 0;
			row[16] = static_cast<uint8_t>((f / 20) % 9);
			row[17] = (f % 45 == 0) ? 2 : 0;
			history.Record(f, row, static_cast<uint32_t>(sizeof(row)));
		}

		GekkoAddon::Domain::SpectatorHostStream host;
		GekkoAddon::Domain::SpectatorViewerBuffer viewer;
		host.Reset(kSteamA);
		viewer.Reset(kSteamB);

		const GekkoAddon::Domain::SpectatorHeader req =
			GekkoAddon::Domain::SpectatorCodec::MakeControl(
				GekkoAddon::Domain::SpectatorPacketKind::JoinRequest, kSteamB, 0);
		std::vector<GekkoAddon::Domain::SpectatorHostStream::OutPacket> out;
		EXPECT(host.OnPacket(&req, sizeof(req), kSteamB, 100, kTotalFrames - 1, out));
		EXPECT(out.size() == 1);
		EXPECT(viewer.OnPacket(out[0].bytes.data(), out[0].bytes.size(), kSteamA));
		EXPECT(viewer.HostAccepted());

		uint32_t nowMs = 100;
		for (int step = 0; step < 300 && viewer.ContiguousFrame() < kTotalFrames - 1; ++step)
		{
			nowMs += 25;
			out.clear();
			host.Pump(history, kTotalFrames - 1, nowMs, out);
			for (size_t i = 0; i < out.size(); ++i)
			{
				// Drop every 11th packet to verify sliding-window rewind recovery
				if ((step + static_cast<int>(i)) % 11 == 5)
					continue;
				viewer.OnPacket(out[i].bytes.data(), out[i].bytes.size(), kSteamA);
			}

			GekkoAddon::Domain::SpectatorHeader ack = {};
			if (viewer.BuildAckIfDue(nowMs, ack))
			{
				std::vector<GekkoAddon::Domain::SpectatorHostStream::OutPacket> ignored;
				host.OnPacket(&ack, sizeof(ack), kSteamB, nowMs, kTotalFrames - 1, ignored);
			}
		}

		EXPECT(viewer.ContiguousFrame() == kTotalFrames - 1);
		EXPECT(viewer.ReadyToPlay());
		EXPECT(viewer.ShouldCatchUp());
		EXPECT(viewer.ShouldSkipPresent());

		const uint64_t rawBytes = static_cast<uint64_t>(kTotalFrames) * GekkoAddon::Core::kTotalInputBytes;
		EXPECT(host.BytesSent() > 0 && host.BytesSent() * 4 < rawBytes);

		for (int f = 0; f < kTotalFrames; ++f)
		{
			uint8_t expected[GekkoAddon::Core::kTotalInputBytes] = {};
			uint8_t got[GekkoAddon::Core::kTotalInputBytes] = {};
			int poppedFrame = -1;
			EXPECT(history.Read(f, kTotalFrames - 1, expected));
			EXPECT(viewer.PopNextFrame(got, poppedFrame));
			EXPECT(poppedFrame == f);
			EXPECT(std::memcmp(expected, got, sizeof(expected)) == 0);
		}
		EXPECT(!viewer.ShouldCatchUp());
		EXPECT(!viewer.ShouldSkipPresent());
	}

	void TestNegotiationClampsHostileCommitLink()
	{
		GekkoAddon::Domain::NegotiationProtocol local;
		local.Begin(kSteamA, kSteamB, true, GekkoAddon::Domain::LobbyPeerKnowledge::HasGekkoNet, 100);

		GekkoAddon::Domain::WirePacket hostile = {};
		hostile.magic = GekkoAddon::Core::kWireMagic;
		hostile.version = static_cast<uint16_t>(GekkoAddon::Core::kProtocolVersion);
		hostile.kind = static_cast<uint8_t>(GekkoAddon::Domain::WireKind::Commit);
		hostile.senderSteamId = kSteamB;
		hostile.targetSteamId = kSteamA;
		hostile.rttMs = 65535;
		hostile.jitterMs = 65535;
		hostile.samples = 8;

		local.OnPacket(hostile, kSteamB, 120);
		const GekkoAddon::Domain::LinkQuality agreed = local.AgreedLink();
		EXPECT(agreed.rttMs <= static_cast<int>(GekkoAddon::Domain::NegotiationProtocol::kMaxPlausibleRttMs));
		EXPECT(agreed.jitterMs <= static_cast<int>(GekkoAddon::Domain::NegotiationProtocol::kMaxPlausibleRttMs));
	}

	void TestPacingPolicyClampsHostileRtt()
	{
		GekkoAddon::Domain::PacingPolicy pacer;
		pacer.Reset(65535);
		EXPECT(pacer.WarmupFrames() <= 180);

		for (int i = 0; i < 10; ++i)
			pacer.StepWithLiveRtt(0.0f, i, 65535.0f);
		EXPECT(pacer.PendingCorrection() < 200.0f);
	}

	void TestSpectatorHardeningChecks()
	{
		GekkoAddon::Domain::SpectatorHostStream host;
		host.Reset(kSteamA);

		GekkoAddon::Domain::SpectatorHeader spoofedJoin =
			GekkoAddon::Domain::SpectatorCodec::MakeControl(
				GekkoAddon::Domain::SpectatorPacketKind::JoinRequest, kSteamA, 0);
		std::vector<GekkoAddon::Domain::SpectatorHostStream::OutPacket> out;
		EXPECT(!host.OnPacket(&spoofedJoin, sizeof(spoofedJoin), kSteamB, 100, 50, out));
		EXPECT(host.ViewerCount() == 0);
		EXPECT(out.empty());

		GekkoAddon::Domain::SpectatorHeader validJoin =
			GekkoAddon::Domain::SpectatorCodec::MakeControl(
				GekkoAddon::Domain::SpectatorPacketKind::JoinRequest, kSteamB, 0);
		EXPECT(host.OnPacket(&validJoin, sizeof(validJoin), kSteamB, 100, 50, out));
		EXPECT(out.size() == 1);

		out.clear();
		EXPECT(host.OnPacket(&validJoin, sizeof(validJoin), kSteamB, 120, 50, out));
		EXPECT(out.empty());

		out.clear();
		EXPECT(host.OnPacket(&validJoin, sizeof(validJoin), kSteamB, 350, 50, out));
		EXPECT(out.size() == 1);

		GekkoAddon::Domain::SpectatorViewerBuffer viewer;
		viewer.Reset(kSteamB);

		GekkoAddon::Domain::SpectatorHeader spoofedAccept =
			GekkoAddon::Domain::SpectatorCodec::MakeControl(
				GekkoAddon::Domain::SpectatorPacketKind::JoinAccept, kSteamB, 10);
		EXPECT(!viewer.OnPacket(&spoofedAccept, sizeof(spoofedAccept), kSteamA));
		EXPECT(!viewer.OnPacket(&spoofedAccept, sizeof(spoofedAccept), 0));
		EXPECT(!viewer.HostAccepted());

		GekkoAddon::Core::InputHistory history;
		history.Allocate();
		uint8_t row[GekkoAddon::Core::kTotalInputBytes] = {};
		row[0] = 0x5A;
		history.Record(0, row, sizeof(row));

		std::vector<uint8_t> pkt0;
		int enc0 = 0;
		EXPECT(GekkoAddon::Domain::SpectatorCodec::EncodeBatch(kSteamA, 0, history, 0, 1, pkt0, enc0));
		EXPECT(viewer.OnPacket(pkt0.data(), pkt0.size(), kSteamA));
		EXPECT(viewer.ContiguousFrame() == 0);

		history.Record(GekkoAddon::Core::InputHistory::kSlotCount, row, sizeof(row));
		std::vector<uint8_t> pktAliased;
		int encA = 0;
		EXPECT(GekkoAddon::Domain::SpectatorCodec::EncodeBatch(
			kSteamA, GekkoAddon::Core::InputHistory::kSlotCount, history,
			GekkoAddon::Core::InputHistory::kSlotCount, 1, pktAliased, encA));
		EXPECT(!viewer.OnPacket(pktAliased.data(), pktAliased.size(), kSteamA));
		EXPECT(viewer.ContiguousFrame() == 0);
	}

	struct TimedPacket
	{
		uint32_t deliverAtMs = 0;
		std::vector<uint8_t> bytes;
	};

	struct LiveSpectateResult
	{
		int longestFreezeFrames = 0;
		int playedFrames = 0;
		int wrongInputs = 0;
		double bytesPerSecond = 0.0;
	};

	LiveSpectateResult RunLiveSpectate(uint32_t oneWayMs, bool (*dropBatch)(int batchIndex))
	{
		constexpr int kFrames = 3600;
		constexpr int kFrameUs = 16667;

		GekkoAddon::Core::InputHistory history;
		history.Allocate();
		GekkoAddon::Domain::SpectatorHostStream host;
		GekkoAddon::Domain::SpectatorViewerBuffer viewer;
		host.Reset(kSteamA);
		viewer.Reset(kSteamB);
		host.AddViewer(kSteamB, 1);

		std::vector<TimedPacket> toViewer;
		std::vector<TimedPacket> toHost;
		std::vector<GekkoAddon::Domain::SpectatorHostStream::OutPacket> out;
		LiveSpectateResult result;
		int batchIndex = 0;
		int freeze = 0;

		for (int f = 0; f < kFrames; ++f)
		{
			const uint32_t nowMs = 1 + static_cast<uint32_t>(static_cast<int64_t>(f) * kFrameUs / 1000);
			uint8_t row[GekkoAddon::Core::kTotalInputBytes] = {};
			row[0] = static_cast<uint8_t>((f / 5) % 9);
			row[1] = (f % 7 == 0) ? 1 : 0;
			row[16] = static_cast<uint8_t>((f / 4) % 9);
			row[17] = (f % 11 == 0) ? 2 : 0;
			history.Record(f, row, sizeof(row));

			for (const TimedPacket& ack : toHost)
			{
				if (ack.deliverAtMs == nowMs || (ack.deliverAtMs < nowMs && ack.deliverAtMs + 17 > nowMs))
					host.OnPacket(ack.bytes.data(), ack.bytes.size(), kSteamB, nowMs, f, out);
			}

			out.clear();
			host.Pump(history, f, nowMs, out);
			for (const auto& pkt : out)
			{
				if (!dropBatch(batchIndex++))
					toViewer.push_back({ nowMs + oneWayMs, pkt.bytes });
			}

			for (const TimedPacket& pkt : toViewer)
			{
				if (pkt.deliverAtMs <= nowMs && pkt.deliverAtMs + 17 > nowMs)
					viewer.OnPacket(pkt.bytes.data(), pkt.bytes.size(), kSteamA);
			}

			GekkoAddon::Domain::SpectatorHeader ack = {};
			if (viewer.BuildAckIfDue(nowMs, ack))
			{
				const auto* const bytes = reinterpret_cast<const uint8_t*>(&ack);
				toHost.push_back({ nowMs + oneWayMs, std::vector<uint8_t>(bytes, bytes + sizeof(ack)) });
			}

			uint8_t played[GekkoAddon::Core::kTotalInputBytes] = {};
			uint8_t expected[GekkoAddon::Core::kTotalInputBytes] = {};
			const int steps = viewer.ShouldCatchUp() ? 3 : 1;
			bool advanced = false;
			for (int s = 0; s < steps; ++s)
			{
				int frame = -1;
				if (!viewer.PopNextFrame(played, frame))
					break;

				advanced = true;
				++result.playedFrames;
				if (!history.Read(frame, f, expected) || std::memcmp(expected, played, sizeof(expected)) != 0)
					++result.wrongInputs;
			}

			freeze = advanced || result.playedFrames == 0 ? 0 : freeze + 1;
			result.longestFreezeFrames = (std::max)(result.longestFreezeFrames, freeze);
		}

		result.bytesPerSecond = static_cast<double>(host.BytesSent()) / (kFrames / 60.0);
		return result;
	}

	void TestSpectatorLostBatchDoesNotFreezeTheViewer()
	{
		constexpr int kMaxFreezeFrames = 12;
		constexpr double kMaxBytesPerSecond = 12000.0;

		for (const uint32_t oneWayMs : { 25u, 60u, 120u })
		{
			const LiveSpectateResult clean = RunLiveSpectate(oneWayMs, [](int) { return false; });
			EXPECT(clean.longestFreezeFrames <= 3);

			const LiveSpectateResult single = RunLiveSpectate(oneWayMs, [](int i) { return i % 40 == 20; });
			EXPECT(single.longestFreezeFrames <= kMaxFreezeFrames);

			const LiveSpectateResult burst = RunLiveSpectate(oneWayMs, [](int i) { return i % 60 == 20 || i % 60 == 21; });
			EXPECT(burst.longestFreezeFrames <= kMaxFreezeFrames);

			for (const LiveSpectateResult& result : { clean, single, burst })
			{
				EXPECT(result.wrongInputs == 0);
				EXPECT(result.playedFrames >= 3500);
				EXPECT(result.bytesPerSecond <= kMaxBytesPerSecond);
			}

			printf("LiveSpectate(one way %u ms): freeze clean=%d single=%d burst=%d frames, %.0f B/s\n", oneWayMs,
				clean.longestFreezeFrames, single.longestFreezeFrames, burst.longestFreezeFrames, clean.bytesPerSecond);
		}
	}

	void TestSpectatorHostViewerIdsIncludesLateJoiners()
	{
		constexpr uint64_t kSteamC = 76561198000000003ull;

		GekkoAddon::Domain::SpectatorHostStream host;
		host.Reset(kSteamA);
		host.AddViewer(kSteamB, 100);

		const GekkoAddon::Domain::SpectatorHeader lateJoin =
			GekkoAddon::Domain::SpectatorCodec::MakeControl(
				GekkoAddon::Domain::SpectatorPacketKind::JoinRequest, kSteamC, 0);
		std::vector<GekkoAddon::Domain::SpectatorHostStream::OutPacket> out;
		EXPECT(host.OnPacket(&lateJoin, sizeof(lateJoin), kSteamC, 500, 600, out));

		const std::vector<uint64_t> ids = host.ViewerIds();
		EXPECT(ids.size() == 2);
		EXPECT(std::find(ids.begin(), ids.end(), kSteamB) != ids.end());
		EXPECT(std::find(ids.begin(), ids.end(), kSteamC) != ids.end());

		const GekkoAddon::Domain::SpectatorHeader leave =
			GekkoAddon::Domain::SpectatorCodec::MakeControl(
				GekkoAddon::Domain::SpectatorPacketKind::Leave, kSteamC, 600);
		EXPECT(host.OnPacket(&leave, sizeof(leave), kSteamC, 600, 600, out));
		const std::vector<uint64_t> afterLeave = host.ViewerIds();
		EXPECT(afterLeave.size() == 1 && afterLeave[0] == kSteamB);
	}

	void TestClockKeepsRunningOnAPcLeftOnForWeeks()
	{
		using GekkoAddon::Infra::Clock::TicksToMicros;

		constexpr int64_t kFrequency = 10000000;
		constexpr int64_t kSecondsPerDay = 86400;
		constexpr int64_t kMicrosPerSecond = 1000000;

		EXPECT(TicksToMicros(15, kFrequency) == 1);
		EXPECT(TicksToMicros(25000000, kFrequency) == 2500000);

		for (const int64_t days : { 1, 10, 11, 60, 3650 })
		{
			const int64_t seconds = days * kSecondsPerDay;
			EXPECT(TicksToMicros(seconds * kFrequency + 160000, kFrequency) == seconds * kMicrosPerSecond + 16000);
		}
	}

	void TestSpectatorSyncPolicy()
	{
		using GekkoAddon::Domain::SpectatorSyncAction;
		using GekkoAddon::Domain::SpectatorSyncPolicy;
		using GekkoAddon::Domain::SpectatorSyncState;

		SpectatorSyncState state;
		EXPECT(SpectatorSyncPolicy::Next(state) == SpectatorSyncAction::Wait);

		state.readyToPlay = true;
		state.hostLeft = true;
		EXPECT(SpectatorSyncPolicy::Next(state) == SpectatorSyncAction::Play);

		state = {};
		state.hostLeft = true;
		state.elapsedMs = 5013;
		EXPECT(SpectatorSyncPolicy::Next(state) == SpectatorSyncAction::UseGameBackend);

		state.hostAccepted = true;
		EXPECT(SpectatorSyncPolicy::Next(state) == SpectatorSyncAction::Abort);

		state = {};
		state.hostOnGgpo = true;
		EXPECT(SpectatorSyncPolicy::Next(state) == SpectatorSyncAction::UseGameBackend);

		state = {};
		state.elapsedMs = SpectatorSyncPolicy::kAcceptTimeoutMs - 1;
		EXPECT(SpectatorSyncPolicy::Next(state) == SpectatorSyncAction::Wait);
		state.elapsedMs = SpectatorSyncPolicy::kAcceptTimeoutMs;
		EXPECT(SpectatorSyncPolicy::Next(state) == SpectatorSyncAction::Abort);

		state.hostAccepted = true;
		EXPECT(SpectatorSyncPolicy::Next(state) == SpectatorSyncAction::Wait);
		state.elapsedMs = SpectatorSyncPolicy::kSyncTimeoutMs;
		EXPECT(SpectatorSyncPolicy::Next(state) == SpectatorSyncAction::Abort);
	}

	void TestFallbackKeepsEveryRoomSpectator()
	{
		EXPECT(GekkoAddon::Core::kMaxGgpoPlayers >= 2 + GekkoAddon::Core::kMaxRoomSpectators);
	}

	void TestDescriptionSizeCoversTheSpectatorList()
	{
		for (const auto* profile : { &GekkoAddon::Infra::kUni2Profile, &GekkoAddon::Infra::kMbtlProfile })
		{
			EXPECT(profile->description.bytes >= profile->description.spectatorCount + sizeof(int32_t));
			EXPECT(profile->description.bytes <= GekkoAddon::Core::kMaxDescriptionBytes);
		}
	}

	void TestNegotiationReportsWhetherThePeerWasHeard()
	{
		NegotiationProtocol a;
		a.Begin(kSteamA, kSteamB, true, LobbyPeerKnowledge::HasGekkoNet, 0);
		EXPECT(!a.HeardPeer());

		NegotiationProtocol b;
		b.Begin(kSteamB, kSteamA, true, LobbyPeerKnowledge::HasGekkoNet, 0);
		a.OnPacket(b.Tick(0, false).packets[0], kSteamB, 1);
		EXPECT(a.HeardPeer());
	}

	void TestNegotiationWorksWhenOnePeerHasZeroLocalId()
	{
		NegotiationProtocol a;
		NegotiationProtocol b;
		a.Begin(kSteamA, kSteamB, true, LobbyPeerKnowledge::HasGekkoNet, 0);
		b.Begin(0, kSteamA, true, LobbyPeerKnowledge::HasGekkoNet, 0);

		EXPECT(RunHandshake(a, b, 28, 3000));
		EXPECT(a.Mode() == BackendMode::GekkoNet);
		EXPECT(b.Mode() == BackendMode::GekkoNet);
	}

	void TestNegotiationVersionMismatchBeforeSenderCheck()
	{
		NegotiationProtocol proto;
		proto.Begin(kSteamA, kSteamB, true, LobbyPeerKnowledge::HasGekkoNet, 0);

		WirePacket shiftedOld = PacketFrom(0x12345678ull, 0x87654321ull, WireKind::Hello);
		shiftedOld.version = 2;
		proto.OnPacket(shiftedOld, kSteamB, 5);
		EXPECT(proto.Mode() == BackendMode::FallbackGgpo);
		EXPECT(proto.Reason() == FallbackReason::ProtocolMismatch);
	}

	void TestSpectatorAcceptsZeroSenderIdFromAuthenticatedPeer()
	{
		GekkoAddon::Domain::SpectatorHostStream host;
		host.Reset(0);

		GekkoAddon::Domain::SpectatorHeader zeroJoin =
			GekkoAddon::Domain::SpectatorCodec::MakeControl(
				GekkoAddon::Domain::SpectatorPacketKind::JoinRequest, 0, 0);
		std::vector<GekkoAddon::Domain::SpectatorHostStream::OutPacket> out;
		EXPECT(host.OnPacket(&zeroJoin, sizeof(zeroJoin), kSteamB, 100, 50, out));
		EXPECT(host.ViewerCount() == 1);
		EXPECT(out.size() == 1);

		GekkoAddon::Domain::SpectatorViewerBuffer viewer;
		viewer.Reset(kSteamB);
		EXPECT(viewer.OnPacket(out[0].bytes.data(), out[0].bytes.size(), kSteamA));
		EXPECT(viewer.HostAccepted());
	}

	void TestNegotiationSeededKnownPeerCommitsInOneWayTrip()
	{
		NegotiationProtocol a;
		NegotiationProtocol b;
		a.Begin(kSteamA, kSteamB, true, LobbyPeerKnowledge::HasGekkoNet, 0);
		b.Begin(kSteamB, kSteamA, true, LobbyPeerKnowledge::HasGekkoNet, 0);
		a.SeedMeasuredPing(240);
		b.SeedMeasuredPing(240);

		FakeWire wire(120);
		uint32_t finishedAt = 9999;
		for (uint32_t now = 0; now <= 1000; ++now)
		{
			wire.Deliver(now, a, b);
			wire.Send(a.Tick(now, false), false, now);
			wire.Send(b.Tick(now, false), true, now);
			if (finishedAt == 9999 && a.Mode() == BackendMode::GekkoNet && b.Mode() == BackendMode::GekkoNet)
				finishedAt = now;
		}

		EXPECT(finishedAt == 120);
		EXPECT(a.AgreedLink().rttMs == 240);
		EXPECT(b.AgreedLink().rttMs == 240);
		EXPECT(wire.InFlightCount() == 0);
	}

	void TestNegotiationSeededKnownPeerFallbackAndCompat()
	{
		NegotiationProtocol ggpoPeer;
		ggpoPeer.Begin(kSteamA, kSteamB, true, LobbyPeerKnowledge::HasGekkoNet, 0);
		ggpoPeer.SeedMeasuredPing(150);
		const Outbox first = ggpoPeer.Tick(0, false);
		EXPECT(first.count == 1 && first.packets[0].kind == static_cast<uint8_t>(WireKind::Commit));
		ggpoPeer.Tick(16, true);
		EXPECT(ggpoPeer.Mode() == BackendMode::FallbackGgpo);
		EXPECT(ggpoPeer.Reason() == FallbackReason::Channel1GgpoTraffic);

		NegotiationProtocol compat;
		compat.Begin(kSteamA, kSteamB, true, LobbyPeerKnowledge::HasGekkoNet, 0);
		compat.SeedMeasuredPing(150);
		compat.Tick(0, false);

		WirePacket ping = PacketFrom(kSteamB, kSteamA, WireKind::Ping);
		ping.stamp = 42;
		const Outbox pong = compat.OnPacket(ping, kSteamB, 80);
		EXPECT(pong.count == 1 && pong.packets[0].kind == static_cast<uint8_t>(WireKind::Pong));
		EXPECT(pong.packets[0].stamp == 42);
		EXPECT(compat.Mode() == BackendMode::Negotiating);

		WirePacket commit = PacketFrom(kSteamB, kSteamA, WireKind::Commit);
		commit.rttMs = 150;
		commit.samples = 8;
		compat.OnPacket(commit, kSteamB, 160);
		EXPECT(compat.Mode() == BackendMode::GekkoNet);
	}

	void TestAutoMax2DelayAndRunahead()
	{
		const int mode = AutoTuning::ParseDelaySetting("Auto (max 2F)");
		EXPECT(mode == GekkoAddon::Core::kAutoMax2InputDelay);
		EXPECT(AutoTuning::ParseDelaySetting("auto (max 2f)") == GekkoAddon::Core::kAutoMax2InputDelay);
		EXPECT(AutoTuning::IsAutoDelay(mode));

		const auto resolveFor = [&](int rttMs) {
			const LinkQuality link = Link(rttMs, 0);
			return AutoTuning::ResolveDelay(mode, AutoTuning::ForLink(link), link);
		};
		EXPECT(resolveFor(30) == 1);
		EXPECT(resolveFor(65) == 1);
		EXPECT(resolveFor(100) == 1);
		EXPECT(resolveFor(150) == 2);
		EXPECT(resolveFor(250) == 2);
		EXPECT(resolveFor(300) == 2);
		EXPECT(resolveFor(301) == 3);

		EXPECT(AutoTuning::ResolveAutoMax2Runahead(Link(30, 0), 1) == 0);
		EXPECT(AutoTuning::ResolveAutoMax2Runahead(Link(65, 0), 1) == 1);
		EXPECT(AutoTuning::ResolveAutoMax2Runahead(Link(100, 0), 1) == 2);
		EXPECT(AutoTuning::ResolveAutoMax2Runahead(Link(160, 0), 2) == 3);
		EXPECT(AutoTuning::ResolveAutoMax2Runahead(Link(250, 0), 2) == 4);
		EXPECT(AutoTuning::ResolveAutoMax2Runahead(Link(350, 0), 3) == 4);

		GekkoAddon::Domain::AdaptiveTuning adaptive;
		adaptive.Reset(1, 6, true, true);
		EXPECT(adaptive.EvaluateRoundBoundaryDelay(0) == 1);
		for (int i = 0; i < 20; ++i)
			adaptive.AddRttSampleMs(65.0);
		EXPECT(adaptive.EvaluateRoundBoundaryDelay(1) == 1);
		for (int i = 0; i < 40; ++i)
			adaptive.AddRttSampleMs(250.0);
		EXPECT(adaptive.EvaluateRoundBoundaryDelay(2) == 2);
		for (int i = 0; i < 60; ++i)
			adaptive.AddRttSampleMs(330.0);
		EXPECT(adaptive.EvaluateRoundBoundaryDelay(3) == 3);
		for (int i = 0; i < 120; ++i)
			adaptive.AddRttSampleMs(260.0);
		EXPECT(adaptive.EvaluateRoundBoundaryDelay(4) == 2);
	}

	void TestVanillaSpectatorRelayHandshakeAndRoundTrip()
	{
		using GekkoAddon::Domain::VanillaSpectatorRelay;
		constexpr uint64_t kSpec = 0x0110000100000077ull;
		VanillaSpectatorRelay relay;
		relay.Reset(0x1234u, &kSpec, 1, 100);
		EXPECT(relay.Tracks(kSpec));
		EXPECT(relay.ActiveCount() == 1);

		std::vector<VanillaSpectatorRelay::OutPacket> out;
		for (uint32_t i = 0; i < 5; ++i)
		{
			uint8_t req[12] = { 0xAB, 0xCD, 0x00, static_cast<uint8_t>(i + 1), 1, 0xDE, 0xAD, 0xBE,
				static_cast<uint8_t>(i), 0, 0, 0 };
			out.clear();
			relay.OnPacket(kSpec, req, sizeof(req), 100 + i * 20, out);
			EXPECT(out.size() == 1);
			EXPECT(out[0].bytes.size() == 9);
			EXPECT(out[0].bytes[0] == 0x12 && out[0].bytes[1] == 0x34);
			EXPECT(out[0].bytes[4] == 2);
			EXPECT(out[0].bytes[5] == 0xDE && out[0].bytes[8] == static_cast<uint8_t>(i));
		}

		GekkoAddon::Core::InputHistory history;
		history.Allocate();
		uint8_t expected[4][32] = {};
		expected[0][0] = 0x01;
		expected[1][0] = 0x05;
		expected[1][16] = 0x80;
		expected[2][0] = 0x05;
		expected[2][16] = 0x80;
		expected[3][31] = 0xFF;
		for (int f = 0; f < 4; ++f)
			history.Record(f, expected[f], 32);

		out.clear();
		relay.Pump(history, 3, 250, out);
		EXPECT(out.size() == 1);
		const std::vector<uint8_t>& pkt = out[0].bytes;
		EXPECT(pkt.size() > VanillaSpectatorRelay::kInputHeaderBytes);
		EXPECT(pkt[4] == 3);
		EXPECT(pkt[37] == 0 && pkt[38] == 0 && pkt[39] == 0 && pkt[40] == 0);
		EXPECT(pkt[51] == 32);
		const int numBits = (static_cast<int>(pkt[49]) << 8) | pkt[50];
		const uint8_t* bits = pkt.data() + VanillaSpectatorRelay::kInputHeaderBytes;
		int pos = 0;
		auto readBit = [&]() -> int {
			const int v = (bits[pos >> 3] >> (pos & 7)) & 1;
			++pos;
			return v;
		};
		uint8_t cur[32] = {};
		int decodedFrames = 0;
		while (pos < numBits)
		{
			while (readBit() != 0)
			{
				const int val = readBit();
				int idx = 0;
				for (int b = 0; b < 16; ++b)
					idx |= readBit() << b;
				EXPECT(idx >= 0 && idx < 256);
				if (val)
					cur[idx >> 3] |= static_cast<uint8_t>(1u << (idx & 7));
				else
					cur[idx >> 3] &= static_cast<uint8_t>(~(1u << (idx & 7)));
			}
			EXPECT(decodedFrames < 4);
			EXPECT(memcmp(cur, expected[decodedFrames], 32) == 0);
			++decodedFrames;
		}
		EXPECT(decodedFrames == 4);

		uint8_t ack[9] = { 0xAB, 0xCD, 0x00, 0x09, 7, 0, 0, 0, 1 };
		out.clear();
		relay.OnPacket(kSpec, ack, sizeof(ack), 300, out);
		relay.Pump(history, 3, 360, out);
		EXPECT(out.size() == 1);
		EXPECT(out[0].bytes[40] == 2);

		out.clear();
		relay.BuildDisconnects(out);
		EXPECT(out.size() == 1);
		EXPECT(out[0].bytes[41] == 0xFF && out[0].bytes[44] == 0xFF);
	}

	void TestVsSyncPolicy()
	{
		using GekkoAddon::Domain::VsSyncAction;
		using GekkoAddon::Domain::VsSyncSnapshot;
		namespace Policy = GekkoAddon::Domain::VsSyncPolicy;

		VsSyncSnapshot room = {};
		room.enabled = true;
		room.sceneId = Policy::kSceneBattleStart;
		room.onlineMatch = true;
		room.battleStartState = Policy::kStateVsScreen;
		room.matchKind = Policy::kMatchKindRoom;
		room.localSide = 0;
		room.roomTask = Policy::kRoomTaskStarting;
		room.roomSessionStep = 1;

		EXPECT(Policy::Evaluate(room) == VsSyncAction::EnterRoomBarrier);

		room.roomTask = Policy::kRoomTaskBattle;
		EXPECT(Policy::Evaluate(room) == VsSyncAction::BuildRoomSession);

		room.roomSessionStep = 2;
		EXPECT(Policy::Evaluate(room) == VsSyncAction::PollRoomSession);
		room.roomSessionStep = 3;
		EXPECT(Policy::Evaluate(room) == VsSyncAction::PollRoomSession);

		room.battleStartState = Policy::kStateSync;
		EXPECT(Policy::Evaluate(room) == VsSyncAction::None);

		room.battleStartState = Policy::kStateVsScreen;
		room.localSide = -1;
		room.roomTask = Policy::kRoomTaskStarting;
		EXPECT(Policy::Evaluate(room) == VsSyncAction::EnterRoomBarrier);
		room.roomTask = Policy::kRoomTaskBattle;
		room.roomSessionStep = 1;
		EXPECT(Policy::Evaluate(room) == VsSyncAction::BuildRoomSession);
		room.roomSessionStep = 2;
		EXPECT(Policy::Evaluate(room) == VsSyncAction::PollRoomSession);
		room.battleStartState = Policy::kStateFadeBegin;
		room.roomSessionStep = 1;
		EXPECT(Policy::Evaluate(room) == VsSyncAction::BuildRoomSession);

		room.replay = true;
		EXPECT(Policy::Evaluate(room) == VsSyncAction::None);

		VsSyncSnapshot ranked = {};
		ranked.enabled = true;
		ranked.sceneId = Policy::kSceneBattleStart;
		ranked.onlineMatch = true;
		ranked.battleStartState = Policy::kStateVsScreen;
		ranked.matchKind = Policy::kMatchKindRank;
		ranked.localSide = 1;
		ranked.rankedSessionStep = 1;

		EXPECT(Policy::Evaluate(ranked) == VsSyncAction::None);
		ranked.battleStartState = Policy::kStateFadeBegin;
		EXPECT(Policy::Evaluate(ranked) == VsSyncAction::BuildRankedSession);
		ranked.rankedSessionStep = 2;
		EXPECT(Policy::Evaluate(ranked) == VsSyncAction::PollRankedSession);

		ranked.enabled = false;
		EXPECT(Policy::Evaluate(ranked) == VsSyncAction::None);

		VsSyncSnapshot mbtlRoom = {};
		mbtlRoom.enabled = true;
		mbtlRoom.sceneId = Policy::kSceneBattleStart;
		mbtlRoom.onlineMatch = true;
		mbtlRoom.battleStartState = Policy::kStateVsScreen;
		mbtlRoom.matchKind = Policy::kMatchKindRoom;
		mbtlRoom.localSide = 0;
		mbtlRoom.roomTaskStarting = 0x14;
		mbtlRoom.roomTaskBattle = 0x16;
		mbtlRoom.roomTask = 0x14;
		mbtlRoom.roomSessionStep = 1;
		EXPECT(Policy::Evaluate(mbtlRoom) == VsSyncAction::EnterRoomBarrier);

		mbtlRoom.roomTask = 0x15;
		EXPECT(Policy::Evaluate(mbtlRoom) == VsSyncAction::None);

		mbtlRoom.roomTask = 0x16;
		EXPECT(Policy::Evaluate(mbtlRoom) == VsSyncAction::BuildRoomSession);

		mbtlRoom.roomSessionStep = 2;
		EXPECT(Policy::Evaluate(mbtlRoom) == VsSyncAction::PollRoomSession);

		mbtlRoom.localSide = -1;
		mbtlRoom.roomTask = 0x14;
		mbtlRoom.roomSessionStep = 1;
		EXPECT(Policy::Evaluate(mbtlRoom) == VsSyncAction::EnterRoomBarrier);
		mbtlRoom.roomTask = 0x16;
		EXPECT(Policy::Evaluate(mbtlRoom) == VsSyncAction::BuildRoomSession);
		mbtlRoom.roomSessionStep = 2;
		EXPECT(Policy::Evaluate(mbtlRoom) == VsSyncAction::PollRoomSession);

		EXPECT(std::strcmp(GekkoAddon::Infra::kUni2Profile.lobbyOwnerKey, "RoomPropertyKey_OwnerId") == 0);
		EXPECT(std::strcmp(GekkoAddon::Infra::kMbtlProfile.lobbyOwnerKey, "MD09") == 0);
	}

	void TestSpectatorCatchUpReportAndIdleKeepalive()
	{
		GekkoAddon::Core::InputHistory history;
		history.Allocate();
		uint8_t row[GekkoAddon::Core::kTotalInputBytes] = {};
		for (int f = 0; f < 40; ++f)
		{
			row[0] = static_cast<uint8_t>(f);
			history.Record(f, row, sizeof(row));
		}

		GekkoAddon::Domain::SpectatorHostStream host;
		GekkoAddon::Domain::SpectatorViewerBuffer viewer;
		host.Reset(kSteamA);
		viewer.Reset(kSteamB);
		host.AddViewer(kSteamB, 100);

		std::vector<GekkoAddon::Domain::SpectatorHostStream::OutPacket> out;
		host.Pump(history, 15, 200, out);
		EXPECT(out.size() == 1);
		EXPECT(viewer.OnPacket(out[0].bytes.data(), out[0].bytes.size(), kSteamA));
		EXPECT(viewer.BufferedFrames() == 16);
		EXPECT(viewer.ReadyToPlay());
		EXPECT(!viewer.ShouldCatchUp());
		EXPECT(viewer.CatchUpReportFrames() == 0);

		GekkoAddon::Domain::SpectatorHeader ack = {};
		EXPECT(viewer.BuildAckIfDue(250, ack));
		std::vector<GekkoAddon::Domain::SpectatorHostStream::OutPacket> replies;
		EXPECT(host.OnPacket(&ack, sizeof(ack), kSteamB, 250, 15, replies));

		out.clear();
		host.Pump(history, 15, 1000, out);
		EXPECT(out.empty());
		host.Pump(history, 15, 3300, out);
		EXPECT(out.size() == 1);
		EXPECT(viewer.OnPacket(out[0].bytes.data(), out[0].bytes.size(), kSteamA));
		EXPECT(viewer.HostAccepted());

		out.clear();
		host.Pump(history, 30, 3400, out);
		EXPECT(out.size() == 1);
		EXPECT(viewer.OnPacket(out[0].bytes.data(), out[0].bytes.size(), kSteamA));
		EXPECT(viewer.BufferedFrames() == 31);
		EXPECT(viewer.ShouldCatchUp());
		EXPECT(viewer.CatchUpReportFrames() == 31);

		uint8_t got[GekkoAddon::Core::kTotalInputBytes] = {};
		int frame = -1;
		while (viewer.BufferedFrames() > GekkoAddon::Domain::SpectatorViewerBuffer::kCatchUpStopBuffer)
			EXPECT(viewer.PopNextFrame(got, frame));
		EXPECT(!viewer.ShouldCatchUp());
		EXPECT(viewer.CatchUpReportFrames() == 0);
		EXPECT(viewer.BufferedFrames() == GekkoAddon::Domain::SpectatorViewerBuffer::kCatchUpStopBuffer);
	}

	void TestDelayHudModel()
	{
		namespace Model = GekkoAddon::Domain::DelayHudModel;

		EXPECT(Model::DelayIndexFromSetting("Auto") == 0);
		EXPECT(Model::DelayIndexFromSetting("Auto (max 2F)") == 1);
		EXPECT(Model::DelayIndexFromSetting("0") == 2);
		EXPECT(Model::DelayIndexFromSetting("4") == 6);
		EXPECT(Model::DelayIndexFromSetting("unknown") == 0);

		EXPECT(Model::StepDelayIndex(0, -1) == 0);
		EXPECT(Model::StepDelayIndex(0, 1) == 1);
		EXPECT(Model::StepDelayIndex(1, 1) == 2);
		EXPECT(Model::StepDelayIndex(6, 1) == 6);
		EXPECT(std::strcmp(Model::DelaySettingAt(1), "Auto (max 2F)") == 0);

		EXPECT(Model::RunaheadIndexFromSetting("Auto") == 0);
		EXPECT(Model::RunaheadIndexFromSetting("0") == 1);
		EXPECT(Model::RunaheadIndexFromSetting("8") == 9);
		EXPECT(Model::StepRunaheadIndex(0, -1) == 0);
		EXPECT(Model::StepRunaheadIndex(0, 1) == 1);
		EXPECT(Model::StepRunaheadIndex(9, 1) == 9);
		EXPECT(std::strcmp(Model::RunaheadSettingAt(0), "Auto") == 0);
		EXPECT(std::strcmp(Model::RunaheadSettingAt(3), "2") == 0);

		char buf[256] = {};
		EXPECT(Model::FormatDelayBar("%L2%+%DPAD_H% Input lag(", ")", 0, 0, buf, sizeof(buf)));
		EXPECT(std::strcmp(buf, "%L2%+%DPAD_H% Delay(Auto) | %L2%+%DPAD_V% RH(Auto)") == 0);

		EXPECT(Model::FormatDelayBar("%OK%Select  %L2%+%DPAD_H% Input lag(", ")  %R1%Member", 1, 2, buf, sizeof(buf)));
		EXPECT(std::strcmp(buf, "%OK%Select  %L2%+%DPAD_H% Delay(Auto 2F) | %L2%+%DPAD_V% RH(1F)  %R1%Member") == 0);

		EXPECT(Model::FormatDelayBar("%L2%+%DPAD_H% Input lag(", "F)", 4, 1, buf, sizeof(buf)));
		EXPECT(std::strcmp(buf, "%L2%+%DPAD_H% Delay(2F) | %L2%+%DPAD_V% RH(0F)") == 0);

		EXPECT(Model::FormatDelayBar("%L2%+%DPAD_H%Delay: ", " frames", 0, 0, buf, sizeof(buf)));
		EXPECT(std::strcmp(buf, "%L2%+%DPAD_H% Delay(Auto) | %L2%+%DPAD_V% RH(Auto)") == 0);

		EXPECT(Model::FormatRematchDelayBar("%L2%+%DPAD_H% Input lag(", "F)", 1, 0, buf, sizeof(buf)));
		EXPECT(std::strcmp(buf, "%L2%+%DPAD_H% D:Auto 2F %DPAD_V% RH:Auto") == 0);
	}

	void TestSpectatorMatchTuningSync()
	{
		using namespace GekkoAddon::Domain;

		const SpectatorMatchTuning packedIn = { 1, 2, 3, 0 };
		const SpectatorMatchTuning unpacked = SpectatorCodec::UnpackMatchTuning(
			SpectatorCodec::PackMatchTuning(packedIn));
		EXPECT(unpacked == packedIn);

		const SpectatorMatchTuning partialIn = { 2, 1, -1, -1, 55 };
		const SpectatorMatchTuning partialUnpacked = SpectatorCodec::UnpackMatchTuning(
			SpectatorCodec::PackMatchTuning(partialIn));
		EXPECT(partialUnpacked.p1Delay == 2 && partialUnpacked.p1Runahead == 1 &&
			partialUnpacked.p2Delay == -1 && partialUnpacked.p2Runahead == -1);

		const SpectatorHeader peerPkt = SpectatorCodec::MakePeerTuning(kSteamB, 2, 1);
		uint64_t parsedSender = 0;
		int8_t parsedDelay = -1;
		int8_t parsedRa = -1;
		EXPECT(SpectatorCodec::ParsePeerTuning(&peerPkt, sizeof(peerPkt), parsedSender, parsedDelay, parsedRa));
		EXPECT(parsedSender == kSteamB);
		EXPECT(parsedDelay == 2);
		EXPECT(parsedRa == 1);

		GekkoAddon::Core::InputHistory history;
		history.Allocate();
		uint8_t row[GekkoAddon::Core::kTotalInputBytes] = {};
		for (int f = 0; f < 5; ++f)
			history.Record(f, row, sizeof(row));

		const uint64_t kViewer = kSteamB + 1;
		SpectatorHostStream host;
		SpectatorViewerBuffer viewer;
		host.Reset(kSteamA);
		viewer.Reset(kViewer);
		host.SetMatchTuning(partialIn);

		const SpectatorHeader join = SpectatorCodec::MakeControl(SpectatorPacketKind::JoinRequest, kViewer, 0);
		std::vector<SpectatorHostStream::OutPacket> replies;
		EXPECT(host.OnPacket(&join, sizeof(join), kViewer, 100, 0, replies));
		EXPECT(replies.size() == 1);
		EXPECT(viewer.OnPacket(replies[0].bytes.data(), replies[0].bytes.size(), kSteamA));
		EXPECT(viewer.MatchTuning() == partialIn);

		const SpectatorMatchTuning updated = { 2, 1, 1, 0, 62 };
		host.SetMatchTuning(updated);
		std::vector<SpectatorHostStream::OutPacket> out;
		host.Pump(history, 4, 200, out);
		EXPECT(out.size() >= 2);
		for (const auto& pkt : out)
			EXPECT(viewer.OnPacket(pkt.bytes.data(), pkt.bytes.size(), kSteamA));
		EXPECT(viewer.MatchTuning() == updated);
	}
}

int main()
{
	TestSteamIdHelpers();
	TestInputHistoryRecordAndRead();
	TestLinkProbeEmpty();
	TestLinkProbeMedianIgnoresOutlier();
	TestLinkProbeCapacity();
	TestWorstOfTakesTheSlowerSide();
	TestAutoTuningUnmeasuredUsesDefaults();
	TestAutoTuningByPing();
	TestResolveRunahead();
	TestParseRunaheadSetting();
	TestResolveDelay();
	TestParseDelaySetting();
	TestNegotiationEarlyFallbacks();
	TestNegotiationChannel1AndTimeout();
	TestNegotiationChannel1IgnoredOncePeerAnswered();
	TestNegotiationHandshakeMeasuresTheLink();
	TestNegotiationHandshakeOverHighPing();
	TestNegotiationGoesQuietAfterHandshake();
	TestNegotiationRejectsOtherVersionsAndDecline();
	TestNegotiationIgnoresStrangers();
	TestGameProfiles();
	TestMbtlPlayerRoundTrip();
	TestAddPlayerUsesTheGamesSignature();
	TestNegotiationAnswersPingAndLateCommit();
	TestNegotiationDropsImplausiblePong();
	TestParseWirePacket();
	TestPacingPolicy();
	TestTwoPeerPacing50msTo250ms();
	TestResolvePredictionWindowManualDelay();
	TestRollbackWindow();
	TestReadoutText();
	TestSoundRewindFramesRolledBack();
	TestSoundRewindSimFrameBefore();
	TestSoundRewindOpenAndClose();
	TestRunaheadAudioPlaysEachSoundOnce();
	TestRunaheadAudioModelReproducesTheReportedBug();
	TestAutoTuningAcrossTestedPings();
	TestManualDelayKeepsFourFrames();
	TestMicroProfilerAndStrideRecommendation();
	TestPhaseAlignerAsymmetricWasteReducesCombined();
	TestClockFilterControlHoldDoesNotDoublePredict();
	TestSpectatorAckClampsOverflow();
	TestPacketDeduplicatorWrapAndWindow();
	TestClockFilterDriftAndOutlierRejection();
	TestPhaseAligner60HzVs120Hz();
	TestStreamingQuantileP50AndP99();
	TestAdaptiveTuningWindowAndRoundBoundary();
	TestSpectatorStreamCompressionAndMidMatchJoin();
	TestNegotiationClampsHostileCommitLink();
	TestPacingPolicyClampsHostileRtt();
	TestSpectatorHardeningChecks();
	TestSpectatorHostViewerIdsIncludesLateJoiners();
	TestSpectatorLostBatchDoesNotFreezeTheViewer();
	TestClockKeepsRunningOnAPcLeftOnForWeeks();
	TestSpectatorSyncPolicy();
	TestFallbackKeepsEveryRoomSpectator();
	TestDescriptionSizeCoversTheSpectatorList();
	TestNegotiationReportsWhetherThePeerWasHeard();
	TestNegotiationWorksWhenOnePeerHasZeroLocalId();
	TestNegotiationVersionMismatchBeforeSenderCheck();
	TestSpectatorAcceptsZeroSenderIdFromAuthenticatedPeer();
	TestNegotiationSeededKnownPeerCommitsInOneWayTrip();
	TestNegotiationSeededKnownPeerFallbackAndCompat();
	TestAutoMax2DelayAndRunahead();
	TestVanillaSpectatorRelayHandshakeAndRoundTrip();
	TestVsSyncPolicy();
	TestSpectatorCatchUpReportAndIdleKeepalive();
	TestDelayHudModel();
	TestSpectatorMatchTuningSync();

	printf("UnitTests: %d checks, %d failure(s)\n", g_checks, g_failures);
	return g_failures == 0 ? 0 : 1;
}
