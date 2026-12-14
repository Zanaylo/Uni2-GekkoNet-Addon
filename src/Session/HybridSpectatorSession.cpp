#include "Session/HybridSpectatorSession.h"

#include "Infra/Clock.h"
#include "Session/GekkoHelpers.h"

#include <algorithm>
#include <cstring>

namespace
{
	constexpr uint32_t kJoinRetryMs = 250;
	constexpr uint32_t kDefaultHostTimeoutMs = 15000;
	constexpr int kHostHandle = 1;
	constexpr int kMaxSpectatorPacketsPerPoll = 32;
}

namespace GekkoAddon::Session
{
	const Infra::GgpoSessionVTable HybridSpectatorSession::kVTable = {
		&HybridSpectatorSession::ThunkDtor,
		&HybridSpectatorSession::ThunkDoPoll,
		&HybridSpectatorSession::ThunkAddPlayer,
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

	HybridSpectatorSession::HybridSpectatorSession(
		const SessionDependencies& deps,
		const Infra::GgpoCallbacks& callbacks,
		const PendingSessionContext& ctx)
		: m_vtable(&kVTable)
		, m_deps(&deps)
		, m_config(ctx.config)
		, m_callbacks(callbacks)
		, m_localSteamId(ctx.localSteamId)
		, m_hostSteamId(ctx.remoteSteamId)
		, m_createdMs(Infra::Clock::NowMs())
	{
		m_buffer.Reset(m_localSteamId);
		m_deps->transport->SetPeer(m_hostSteamId);
		m_deps->transport->DrainSessionChannels();

		SendControl(Domain::SpectatorPacketKind::JoinRequest, 0);
		m_lastJoinReqMs = m_createdMs;

		m_deps->host->SetCatchUp(&HybridSpectatorSession::CatchUpPredicate, this);
		m_deps->host->SetPresentSkip(&HybridSpectatorSession::PresentSkipPredicate, this);
		m_deps->registry->SetActiveSpectator(this);

		m_deps->host->Log(UNI2_LOG_INFO, "GekkoNet: spectating host %llu",
			static_cast<unsigned long long>(m_hostSteamId));
	}

	HybridSpectatorSession::~HybridSpectatorSession()
	{
		SendControl(Domain::SpectatorPacketKind::Leave, m_buffer.ContiguousFrame());

		m_deps->host->SetCatchUp(nullptr, nullptr);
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
		out.localFramesBehind = m_buffer.BufferedFrames();
		out.pingMs = (std::max)(0, m_deps->transport->QueryMeasuredPingMs());

		if (m_hostDisconnected)
			out.peerState = Infra::kPeerStateDisconnected;
		else if (!m_synchronizing)
			out.peerState = Infra::kPeerStateRunning;
		else
			out.peerState = Infra::kPeerStateSyncing;

		return true;
	}

	void HybridSpectatorSession::SendControl(Domain::SpectatorPacketKind kind, int frame) const
	{
		if (m_hostSteamId == 0)
			return;

		const Domain::SpectatorHeader hdr = Domain::SpectatorCodec::MakeControl(kind, m_localSteamId, frame);
		m_deps->transport->SendSpectator(m_hostSteamId, &hdr, static_cast<int>(sizeof(hdr)));
	}

	void HybridSpectatorSession::PollSpectator()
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

		if (m_synchronizing && m_buffer.ReadyToPlay())
			MarkRunning();

		if (m_buffer.HostLeft())
		{
			MarkDisconnected("host ended match");
			return;
		}

		const uint32_t timeoutMs = m_disconnectTimeout > 0
			? static_cast<uint32_t>((std::max)(m_disconnectTimeout, static_cast<int>(kDefaultHostTimeoutMs)))
			: kDefaultHostTimeoutMs;
		const uint32_t referenceMs = m_lastPacketMs != 0 ? m_lastPacketMs : m_createdMs;
		if (!m_hostDisconnected && now - referenceMs >= timeoutMs)
			MarkDisconnected("host timed out");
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

	void HybridSpectatorSession::MarkDisconnected(const char* reason)
	{
		if (m_hostDisconnected)
			return;

		m_hostDisconnected = true;
		FireGgpoEvent(m_callbacks, Infra::kGgpoEventDisconnected, kHostHandle);
		m_deps->host->Log(UNI2_LOG_INFO, "GekkoNet: spectator disconnected from %llu (%s)",
			static_cast<unsigned long long>(m_hostSteamId), reason != nullptr ? reason : "unknown");
	}

	bool __stdcall HybridSpectatorSession::CatchUpPredicate(void* user)
	{
		auto* const self = static_cast<HybridSpectatorSession*>(user);
		return self != nullptr && !self->m_synchronizing && self->m_buffer.ShouldCatchUp();
	}

	bool __stdcall HybridSpectatorSession::PresentSkipPredicate(void* user)
	{
		auto* const self = static_cast<HybridSpectatorSession*>(user);
		return self != nullptr && !self->m_synchronizing && self->m_buffer.ShouldSkipPresent();
	}

	void* __fastcall HybridSpectatorSession::ThunkDtor(void* raw, void*, uint32_t flags)
	{
		auto* const self = static_cast<HybridSpectatorSession*>(raw);
		const Infra::OperatorDeleteSizedFn fnDelete = self->m_deps->fnOperatorDelete;
		self->~HybridSpectatorSession();

		if ((flags & 1u) != 0 && fnDelete != nullptr)
			fnDelete(raw, Infra::GameOffsets::kSpectatorBackendAllocationBytes);

		return raw;
	}

	int __fastcall HybridSpectatorSession::ThunkDoPoll(void* raw, void*, int, int)
	{
		static_cast<HybridSpectatorSession*>(raw)->PollSpectator();
		return Infra::kGgpoOk;
	}

	int __fastcall HybridSpectatorSession::ThunkAddPlayer(void*, void*, const Infra::GgpoPlayer*, int* handle)
	{
		if (handle != nullptr)
			*handle = kHostHandle;
		return Infra::kGgpoOk;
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

		uint8_t frameBytes[Core::kTotalInputBytes] = {};
		int frame = -1;
		if (!self->m_buffer.PopNextFrame(frameBytes, frame))
			return Infra::kGgpoErrorNotSynchronized;

		const size_t copyBytes = (std::min)(static_cast<size_t>(size), Core::kTotalInputBytes);
		std::memcpy(values, frameBytes, copyBytes);
		++self->m_playedFrames;
		return Infra::kGgpoOk;
	}

	int __fastcall HybridSpectatorSession::ThunkIncrementFrame(void*, void*)
	{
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
