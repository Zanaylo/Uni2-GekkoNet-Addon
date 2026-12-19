#include "Session/HybridSpectatorSession.h"

#include "Domain/SpectatorSyncPolicy.h"
#include "Infra/Clock.h"
#include "Infra/GameMemory.h"
#include "Session/GekkoHelpers.h"
#include "Session/HybridSession.h"

#include <algorithm>
#include <cstring>

namespace
{
	constexpr uint32_t kJoinRetryMs = 250;
	constexpr uint32_t kDefaultHostTimeoutMs = 15000;
	constexpr uint32_t kWinDemoLeaveGraceMs = 3000;
	constexpr uint32_t kAbortGraceMs = 1000;
	constexpr int kHostHandle = 1;
	constexpr int kMaxSpectatorPacketsPerPoll = 32;
	constexpr int kMaxConsecutivePresentSkips = 3;
	constexpr int kMaxTurboFramesPerTick = 48;
	constexpr int64_t kMaxTurboBudgetUs = 10000;

	bool MatchesAdvanceFramePrologue(const GekkoAddon::Core::AddonHost& host, uintptr_t targetAddr,
		uintptr_t pollGuardRva)
	{
		static constexpr uint8_t kHead[7] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x2C, 0xA1 };
		static constexpr uint8_t kMid[7] = { 0x33, 0xC5, 0x89, 0x45, 0xF8, 0x80, 0x3D };
		uint8_t bytes[23] = {};
		const uintptr_t pollGuardAddr = host.RvaToAddress(pollGuardRva);
		if (targetAddr == 0 || pollGuardAddr == 0 || !host.ReadMemory(bytes, targetAddr, sizeof(bytes)))
			return false;

		if (std::memcmp(bytes, kHead, sizeof(kHead)) != 0 ||
			std::memcmp(bytes + 11, kMid, sizeof(kMid)) != 0 ||
			bytes[22] != 0x00)
		{
			return false;
		}

		uint32_t encodedGuard = 0;
		std::memcpy(&encodedGuard, bytes + 18, sizeof(encodedGuard));
		return encodedGuard == static_cast<uint32_t>(pollGuardAddr);
	}
}

namespace GekkoAddon::Session
{
	template <typename AddPlayer>
	constexpr Infra::SessionVTableOf<AddPlayer> HybridSpectatorSession::MakeVTable(AddPlayer addPlayer)
	{
		return {
			&HybridSpectatorSession::ThunkDtor,
			&HybridSpectatorSession::ThunkDoPoll,
			addPlayer,
			&HybridSpectatorSession::ThunkAddLocalInput,
			&HybridSpectatorSession::ThunkSyncInput,
			&HybridSpectatorSession::ThunkIncrementFrame,
			&HybridSpectatorSession::ThunkChat,
			&HybridSpectatorSession::ThunkDisconnectPlayer,
			&HybridSpectatorSession::ThunkGetNetworkStats,
			&HybridSpectatorSession::ThunkLogv,
			&HybridSpectatorSession::ThunkSetFrameDelay,
			&HybridSpectatorSession::ThunkSetDisconnectTimeout,
			&HybridSpectatorSession::ThunkSetDisconnectNotifyStart,
			&HybridSpectatorSession::ThunkSetExtraTimeout,
			&HybridSpectatorSession::ThunkIsSynchronizing,
			&HybridSpectatorSession::ThunkOnLoopPoll
		};
	}

	const Infra::GgpoSessionVTable HybridSpectatorSession::kVTable =
		HybridSpectatorSession::MakeVTable<Infra::AddPlayerFn>(&HybridSpectatorSession::ThunkAddPlayer);
	const Infra::GgpoSessionVTableWithSteamId HybridSpectatorSession::kVTableWithSteamId =
		HybridSpectatorSession::MakeVTable<Infra::AddPlayerWithSteamIdFn>(
			&HybridSpectatorSession::ThunkAddPlayerWithSteamId);

	const void* HybridSpectatorSession::VTableFor(const Infra::GameProfile& profile)
	{
		return profile.addPlayerTakesSteamId
			? static_cast<const void*>(&kVTableWithSteamId)
			: static_cast<const void*>(&kVTable);
	}

	HybridSpectatorSession::HybridSpectatorSession(
		const SessionDependencies& deps,
		const Infra::GgpoCallbacks& callbacks,
		const PendingSessionContext& ctx)
		: m_vtable(VTableFor(*deps.game.profile))
		, m_deps(&deps)
		, m_config(ctx.config)
		, m_callbacks(callbacks)
		, m_localSteamId(ctx.localSteamId)
		, m_hostSteamId(ctx.remoteSteamId)
		, m_createdMs(Infra::Clock::NowMs())
		, m_syncWaitStartMs(m_createdMs)
	{
		std::memcpy(m_description, ctx.description, sizeof(m_description));
		m_buffer.Reset(m_localSteamId);
		m_deps->transport->SetPeer(m_hostSteamId);
		m_deps->transport->DrainSessionChannels();

		SendControl(Domain::SpectatorPacketKind::JoinRequest, 0);
		m_lastJoinReqMs = m_createdMs;

		// Do not register SetCatchUp here: FrameStepper loops kFnFrameUpdate below SyncInput, which
		// burns CPU without consuming extra netplay frames. FrameWaitSkip drives real fast-forward.
		m_deps->host->SetPresentSkip(&HybridSpectatorSession::PresentSkipPredicate, this);
		if (m_deps->game.profile == &Infra::kUni2Profile)
		{
			const uintptr_t advanceAddr = m_deps->host->RvaToAddress(Infra::GameOffsets::kFnAdvanceBattleFrame);
			if (MatchesAdvanceFramePrologue(*m_deps->host, advanceAddr, Infra::GameOffsets::kGgpoPollGuard))
				m_fnAdvanceFrame = reinterpret_cast<AdvanceBattleFrameFn>(advanceAddr);
		}
		else if (m_deps->game.profile == &Infra::kMbtlProfile)
		{
			const uintptr_t advanceAddr = m_deps->host->RvaToAddress(Infra::MbtlOffsets::kFnAdvanceBattleFrame);
			if (MatchesAdvanceFramePrologue(*m_deps->host, advanceAddr, Infra::MbtlOffsets::kGgpoPollGuard))
				m_fnAdvanceFrame = reinterpret_cast<AdvanceBattleFrameFn>(advanceAddr);
		}
		m_deps->registry->SetActiveSpectator(this);

		m_deps->host->Log(UNI2_LOG_INFO, "GekkoNet: spectating host %llu",
			static_cast<unsigned long long>(m_hostSteamId));
	}

	HybridSpectatorSession::~HybridSpectatorSession()
	{
		SendControl(Domain::SpectatorPacketKind::Leave, m_buffer.ContiguousFrame());

		m_deps->host->SetPresentSkip(nullptr, nullptr);

		m_deps->registry->LockExclusive();
		m_deps->registry->ClearActiveSpectatorIfMatches(this);
		m_deps->registry->UnlockExclusive();

		m_deps->host->Log(UNI2_LOG_INFO,
			"GekkoNet: spectator session end vs %llu: played %d frames, contiguous %d, buffered %d",
			static_cast<unsigned long long>(m_hostSteamId), m_playedFrames,
			m_buffer.ContiguousFrame(), m_buffer.BufferedFrames());

		m_deps->transport->SetPeer(0);
	}

	bool HybridSpectatorSession::QueryStatus(Uni2NetSessionStatus& out) const
	{
		out = {};
		out.peerSteamId = m_hostSteamId;
		out.players = 2;
		out.spectators = 1;
		out.synchronizing = m_synchronizing;
		out.isSpectator = true;
		out.localFramesBehind = m_buffer.CatchUpReportFrames();
		out.pingMs = (std::max)(0, m_deps->transport->QueryMeasuredPingMs());

		if (m_hostDisconnected)
			out.peerState = Infra::kPeerStateDisconnected;
		else if (!m_synchronizing)
			out.peerState = Infra::kPeerStateRunning;
		else
			out.peerState = Infra::kPeerStateSyncing;

		return true;
	}

	bool HybridSpectatorSession::ReadReadout(ReadoutState& out) const
	{
		if (!m_config.showReadout || m_synchronizing)
			return false;

		const Domain::SpectatorMatchTuning& tuning = m_buffer.MatchTuning();
		if (!tuning.HasAny())
			return false;

		out = {};
		out.isSpectator = true;
		out.p1Delay = tuning.p1Delay;
		out.p1Runahead = tuning.p1Runahead;
		out.p2Delay = tuning.p2Delay;
		out.p2Runahead = tuning.p2Runahead;
		out.matchPingMs = tuning.pingMs;
		return true;
	}

	void HybridSpectatorSession::SendControl(Domain::SpectatorPacketKind kind, int frame) const
	{
		if (m_hostSteamId == 0)
			return;

		const Domain::SpectatorHeader hdr = Domain::SpectatorCodec::MakeControl(kind, m_localSteamId, frame);
		m_deps->transport->SendSpectator(m_hostSteamId, &hdr, static_cast<int>(sizeof(hdr)));
	}

	bool HybridSpectatorSession::PollSpectator()
	{
		const uint32_t now = Infra::Clock::NowMs();

		uint32_t bytes = 0;
		uint64_t sender = 0;
		for (int n = 0; n < kMaxSpectatorPacketsPerPoll; ++n)
		{
			if (!m_deps->transport->ReceiveSpectator(m_rxBuf, sizeof(m_rxBuf), bytes, sender))
				break;

			if (m_hostSteamId == 0 || sender != m_hostSteamId)
				continue;

			if (m_buffer.OnPacket(m_rxBuf, bytes, sender))
				m_lastPacketMs = now;
		}

		if (!m_buffer.HostAccepted() && now - m_lastJoinReqMs >= kJoinRetryMs)
		{
			SendControl(Domain::SpectatorPacketKind::JoinRequest, 0);
			m_lastJoinReqMs = now;
		}

		Domain::SpectatorHeader ack = {};
		if (m_buffer.BuildAckIfDue(now, ack))
			m_deps->transport->SendSpectator(m_hostSteamId, &ack, static_cast<int>(sizeof(ack)));

		if (m_abortAfterSync)
		{
			if (!m_hostDisconnected && now - m_abortStartedMs >= kAbortGraceMs)
				MarkDisconnected(m_abortReason);
			return true;
		}

		if (m_synchronizing)
			return StepSync(now);

		if (m_buffer.HostLeft())
		{
			if (m_buffer.BufferedFrames() == 0)
			{
				// Host tears down its session on win-demo rematch slightly before the room rematch packet arrives.
				if (IsOnWinDemoScreen())
				{
					if (m_hostLeftMs == 0)
						m_hostLeftMs = now;
					if (now - m_hostLeftMs < kWinDemoLeaveGraceMs)
						return true;
				}
				MarkDisconnected("host ended match");
			}
			return true;
		}

		const uint32_t timeoutMs = m_disconnectTimeout > 0
			? static_cast<uint32_t>((std::max)(m_disconnectTimeout, static_cast<int>(kDefaultHostTimeoutMs)))
			: kDefaultHostTimeoutMs;
		const uint32_t referenceMs = m_lastPacketMs != 0 ? m_lastPacketMs : m_createdMs;
		if (!m_hostDisconnected && m_buffer.BufferedFrames() == 0 && now - referenceMs >= timeoutMs)
		{
			MarkDisconnected("host timed out");
		}

		return true;
	}

	bool HybridSpectatorSession::IsWaitingOnVsScreen() const
	{
		const bool isMbtl = m_deps->game.profile == &Infra::kMbtlProfile;
		const uintptr_t sceneRva = isMbtl ? Infra::MbtlOffsets::kSceneId : Infra::GameOffsets::kSceneId;
		const int32_t sceneBattleStart = isMbtl
			? Infra::MbtlOffsets::kSceneBattleStart
			: Infra::GameOffsets::kSceneBattleStart;
		const uintptr_t stateRva = isMbtl
			? Infra::MbtlOffsets::kBattleStartState
			: Infra::GameOffsets::kBattleStartState;

		return static_cast<int32_t>(m_deps->host->ReadDwordRva(sceneRva)) == sceneBattleStart &&
			static_cast<int32_t>(m_deps->host->ReadDwordRva(stateRva)) < Infra::GameOffsets::kBattleStartSync;
	}

	bool HybridSpectatorSession::IsOnWinDemoScreen() const
	{
		const bool isMbtl = m_deps->game.profile == &Infra::kMbtlProfile;
		const uintptr_t sceneRva = isMbtl ? Infra::MbtlOffsets::kSceneId : Infra::GameOffsets::kSceneId;
		const int32_t sceneWinDemo = isMbtl
			? Infra::MbtlOffsets::kSceneWinDemo
			: Infra::GameOffsets::kSceneWinDemo;
		return static_cast<int32_t>(m_deps->host->ReadDwordRva(sceneRva)) == sceneWinDemo;
	}

	bool HybridSpectatorSession::StepSync(uint32_t nowMs)
	{
		if (m_buffer.HostAccepted() && IsWaitingOnVsScreen())
			m_syncWaitStartMs = nowMs;

		Domain::SpectatorSyncState state;
		state.readyToPlay = m_buffer.ReadyToPlay();
		state.hostAccepted = m_buffer.HostAccepted();
		state.hostLeft = m_buffer.HostLeft();
		state.hostOnGgpo = !state.hostAccepted && m_deps->transport->HasGgpoTraffic();
		state.elapsedMs = state.hostAccepted ? (nowMs - m_syncWaitStartMs) : (nowMs - m_createdMs);

		switch (Domain::SpectatorSyncPolicy::Next(state))
		{
		case Domain::SpectatorSyncAction::Play:
			MarkRunning();
			return true;

		case Domain::SpectatorSyncAction::UseGameBackend:
			return false;

		case Domain::SpectatorSyncAction::Abort:
			BeginAbortBeforeSync(state.hostLeft ? "host ended match" : "host unavailable before sync");
			return true;

		default:
			return true;
		}
	}

	void HybridSpectatorSession::ReturnToGameBackend(HybridSpectatorSession* self)
	{
		const SessionDependencies* const deps = self->m_deps;
		uint8_t description[Core::kMaxDescriptionBytes] = {};
		std::memcpy(description, self->m_description, sizeof(description));

		deps->host->Log(UNI2_LOG_INFO, "GekkoNet: host %llu is on GGPO, spectating through the game",
			static_cast<unsigned long long>(self->m_hostSteamId));

		self->~HybridSpectatorSession();
		deps->fnOperatorDelete(self, deps->game.profile->spectatorAllocationBytes);
		deps->host->WriteValue(deps->game.ggpoSession, uintptr_t{ 0 });

		// Both games' spectator start (MBTL 0x18b700, UNI2 1.43 0x1c1d50) read nothing from the holder but this pointer.
		void* holder = description;
		deps->origStartSession(&holder, nullptr);
	}

	void HybridSpectatorSession::MarkRunning()
	{
		if (!m_synchronizing)
			return;

		m_synchronizing = false;
		FireGgpoEvent(m_callbacks, Infra::kGgpoEventConnected, kHostHandle);
		FireGgpoEvent(m_callbacks, Infra::kGgpoEventSynchronized, kHostHandle);
		FireGgpoEvent(m_callbacks, Infra::kGgpoEventRunning);
		m_deps->host->Log(UNI2_LOG_INFO, "GekkoNet: spectator running (%d buffered frames)",
			m_buffer.BufferedFrames());
	}

	void HybridSpectatorSession::BeginAbortBeforeSync(const char* reason)
	{
		if (m_abortAfterSync || m_hostDisconnected)
			return;

		// UNI2's scene-15 battle-start loop ignores GGPO_EVENTCODE_DISCONNECTED_FROM_PEER while
		// IsSynchronizing() is true and tears down the room after 900 frames. Finish sync first so
		// UNI2 enters scene 1 and processes the disconnect cleanly back to the room.
		m_abortAfterSync = true;
		m_abortReason = reason != nullptr ? reason : "host ended match";
		m_abortStartedMs = Infra::Clock::NowMs();
		m_deps->host->Log(UNI2_LOG_INFO, "GekkoNet: spectator aborting cleanly before sync vs %llu (%s)",
			static_cast<unsigned long long>(m_hostSteamId), m_abortReason);
		MarkRunning();
	}

	void HybridSpectatorSession::MarkDisconnected(const char* reason)
	{
		if (m_hostDisconnected)
			return;

		m_hostDisconnected = true;
		FireGgpoEvent(m_callbacks, Infra::kGgpoEventDisconnected, kHostHandle);
		m_deps->host->Log(UNI2_LOG_INFO, "GekkoNet: spectator disconnected from %llu (%s)",
			static_cast<unsigned long long>(m_hostSteamId), reason != nullptr ? reason : "unknown");
	}

	bool __stdcall HybridSpectatorSession::PresentSkipPredicate(void* user)
	{
		auto* const self = static_cast<HybridSpectatorSession*>(user);
		if (self == nullptr || self->m_synchronizing || !self->m_buffer.ShouldSkipPresent())
		{
			if (self != nullptr)
				self->m_skippedPresents = 0;
			return false;
		}

		if (self->m_skippedPresents >= kMaxConsecutivePresentSkips)
		{
			self->m_skippedPresents = 0;
			return false;
		}

		++self->m_skippedPresents;
		return true;
	}

	void* __fastcall HybridSpectatorSession::ThunkDtor(void* raw, void*, uint32_t flags)
	{
		auto* const self = static_cast<HybridSpectatorSession*>(raw);
		const Infra::OperatorDeleteSizedFn fnDelete = self->m_deps->fnOperatorDelete;
		const size_t allocationBytes = self->m_deps->game.profile->spectatorAllocationBytes;
		self->~HybridSpectatorSession();

		if ((flags & 1u) != 0 && fnDelete != nullptr)
			fnDelete(raw, allocationBytes);

		return raw;
	}

	int __fastcall HybridSpectatorSession::ThunkDoPoll(void* raw, void*, int, int)
	{
		auto* const self = static_cast<HybridSpectatorSession*>(raw);
		if (!self->PollSpectator())
			ReturnToGameBackend(self);

		return Infra::kGgpoOk;
	}

	int __fastcall HybridSpectatorSession::ThunkAddPlayer(void*, void*, const Infra::GgpoPlayer*, int* handle)
	{
		if (handle != nullptr)
			*handle = kHostHandle;
		return Infra::kGgpoOk;
	}

	int __fastcall HybridSpectatorSession::ThunkAddPlayerWithSteamId(void* raw, void* edx,
		const Infra::MbtlGgpoPlayer*, int* handle, const uint64_t*)
	{
		return ThunkAddPlayer(raw, edx, nullptr, handle);
	}

	int __fastcall HybridSpectatorSession::ThunkAddLocalInput(void*, void*, int, void*, int)
	{
		return Infra::kGgpoOk;
	}

	int __fastcall HybridSpectatorSession::ThunkSyncInput(void* raw, void*, void* values, int size,
		int* disconnectFlags)
	{
		auto* const self = static_cast<HybridSpectatorSession*>(raw);
		if (disconnectFlags != nullptr)
			*disconnectFlags = self->m_hostDisconnected ? 1 : 0;

		if (values == nullptr || size <= 0)
			return Infra::kGgpoErrorInvalidHandle;

		if (self->m_synchronizing)
			return Infra::kGgpoErrorNotSynchronized;

		if (self->m_abortAfterSync && !self->m_hostDisconnected)
			self->MarkDisconnected(self->m_abortReason);

		if (disconnectFlags != nullptr)
			*disconnectFlags = self->m_hostDisconnected ? 1 : 0;

		uint8_t frameBytes[Core::kTotalInputBytes] = {};
		int frame = -1;
		if (!self->m_buffer.PopNextFrame(frameBytes, frame))
		{
			if (self->m_hostDisconnected)
			{
				std::memset(values, 0, static_cast<size_t>(size));
				return Infra::kGgpoOk;
			}
			return Infra::kGgpoErrorNotSynchronized;
		}

		const size_t copyBytes = (std::min)(static_cast<size_t>(size), Core::kTotalInputBytes);
		std::memcpy(values, frameBytes, copyBytes);
		++self->m_playedFrames;
		return Infra::kGgpoOk;
	}

	bool HybridSpectatorSession::CanRunTurboStep() const
	{
		const bool isMbtl = m_deps->game.profile == &Infra::kMbtlProfile;
		const uintptr_t sceneRva = isMbtl ? Infra::MbtlOffsets::kSceneId : Infra::GameOffsets::kSceneId;
		const int32_t sceneBattle = isMbtl ? Infra::MbtlOffsets::kSceneBattle : Infra::GameOffsets::kSceneBattle;
		const uintptr_t initFlagRva = isMbtl
			? Infra::MbtlOffsets::kBattleStartInitFlag
			: Infra::GameOffsets::kBattleStartInitFlag;
		const uintptr_t introSkipRva = isMbtl
			? Infra::MbtlOffsets::kIntroSkipFlag
			: Infra::GameOffsets::kIntroSkipFlag;

		if (static_cast<int32_t>(m_deps->host->ReadDwordRva(sceneRva)) != sceneBattle ||
			m_deps->host->ReadDwordRva(initFlagRva) != 0)
		{
			return false;
		}

		uint8_t introSkip = 0;
		return m_deps->host->ReadValue(m_deps->host->RvaToAddress(introSkipRva), introSkip) &&
			introSkip == 0;
	}

	void HybridSpectatorSession::RunTurboCatchUp()
	{
		if (m_inTurboAdvance || m_fnAdvanceFrame == nullptr || m_synchronizing || m_hostDisconnected ||
			!m_buffer.ShouldCatchUp())
		{
			return;
		}

		m_inTurboAdvance = true;
		const int64_t startUs = m_deps->transport->NowUs();
		int steps = 0;

		while (steps < kMaxTurboFramesPerTick &&
			m_buffer.BufferedFrames() > Domain::SpectatorViewerBuffer::kCatchUpStopBuffer &&
			CanRunTurboStep())
		{
			if (steps > 0 && (steps & 15) == 0)
				PollSpectator();

			if (m_hostDisconnected ||
				m_buffer.BufferedFrames() <= Domain::SpectatorViewerBuffer::kCatchUpStopBuffer)
			{
				break;
			}

			const int nextFrame = Infra::GameMemory::ReadNetplayFrame(*m_deps->host, m_deps->game) + 1;
			m_deps->host->WriteValue(m_deps->game.netplayFrame, static_cast<int32_t>(nextFrame));
			m_fnAdvanceFrame(0);
			++steps;

			if (m_deps->transport->NowUs() - startUs >= kMaxTurboBudgetUs)
				break;
		}

		m_inTurboAdvance = false;
		if (steps > 0)
			PollSpectator();
	}

	int __fastcall HybridSpectatorSession::ThunkIncrementFrame(void* raw, void*)
	{
		auto* const self = static_cast<HybridSpectatorSession*>(raw);
		if (self != nullptr)
			self->RunTurboCatchUp();
		return Infra::kGgpoOk;
	}

	int __fastcall HybridSpectatorSession::ThunkChat(void*, void*, const char*)
	{
		return Infra::kGgpoOk;
	}

	int __fastcall HybridSpectatorSession::ThunkDisconnectPlayer(void*, void*, int)
	{
		return Infra::kGgpoOk;
	}

	int __fastcall HybridSpectatorSession::ThunkGetNetworkStats(void* raw, void*, int, Infra::GgpoNetworkStats* stats)
	{
		if (stats == nullptr)
			return Infra::kGgpoErrorInvalidHandle;

		auto* const self = static_cast<HybridSpectatorSession*>(raw);
		std::memset(stats, 0, sizeof(*stats));
		stats->network.ping = (std::max)(0, self->m_deps->transport->QueryMeasuredPingMs());
		stats->timesync.localFramesBehind = self->m_buffer.BufferedFrames();
		return Infra::kGgpoOk;
	}

	int __fastcall HybridSpectatorSession::ThunkLogv(void*, void*, const char*, void*)
	{
		return Infra::kGgpoOk;
	}

	int __fastcall HybridSpectatorSession::ThunkSetFrameDelay(void*, void*, int, int)
	{
		return Infra::kGgpoOk;
	}

	int __fastcall HybridSpectatorSession::ThunkSetDisconnectTimeout(void* raw, void*, int timeout)
	{
		static_cast<HybridSpectatorSession*>(raw)->m_disconnectTimeout = timeout;
		return Infra::kGgpoOk;
	}

	int __fastcall HybridSpectatorSession::ThunkSetDisconnectNotifyStart(void*, void*, int)
	{
		return Infra::kGgpoOk;
	}

	int __fastcall HybridSpectatorSession::ThunkSetExtraTimeout(void*, void*, int)
	{
		return Infra::kGgpoOk;
	}

	bool __fastcall HybridSpectatorSession::ThunkIsSynchronizing(void* raw, void*)
	{
		return static_cast<HybridSpectatorSession*>(raw)->m_synchronizing;
	}

	void __fastcall HybridSpectatorSession::ThunkOnLoopPoll(void*, void*, void*)
	{
	}
}
