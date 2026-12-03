#include "Session/HybridSpectatorSession.h"

#include "Core/SteamId.h"
#include "Session/GekkoHelpers.h"

#include <Windows.h>

#include <cstring>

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

	HybridSpectatorSession::HybridSpectatorSession(const SessionDependencies& deps, const SpectatorLaunchArgs& args)
		: m_vtable(&kVTable)
		, m_deps(&deps)
		, m_outSessionSlot(args.outSessionSlot)
		, m_callbacks(args.callbacks)
		, m_numPlayers(args.numPlayers)
		, m_inputSize(args.inputSize)
		, m_localPort(args.localPort)
		, m_hostPort(args.hostPort)
		, m_hostSteamLow(args.hostSteamLow)
		, m_hostSteamHigh(args.hostSteamHigh)
		, m_hostSteamId(Core::CombineSteamId(args.hostSteamLow, args.hostSteamHigh))
		, m_startedAtMs(GetTickCount())
	{
		strncpy_s(m_gameName, args.game != nullptr ? args.game : "battle", _TRUNCATE);
		strncpy_s(m_hostIp, args.hostIp != nullptr ? args.hostIp : "127.0.0.1", _TRUNCATE);

		Infra::ITransport& transport = *m_deps->transport;
		transport.ClearAllowedPeers();
		transport.AddAllowedPeer(m_hostSteamId);
		transport.DrainGekkoChannel();

		InitializeGekko();

		if (m_callbacks.beginGame != nullptr)
			m_callbacks.beginGame(m_gameName);

		m_deps->registry->SetActiveSpectator(this);
		m_deps->host->Log(UNI2_LOG_INFO, "GekkoNet: spectating host %llu (inputs-only)",
			static_cast<unsigned long long>(m_hostSteamId));
	}

	HybridSpectatorSession::~HybridSpectatorSession()
	{
		m_deps->registry->LockExclusive();
		m_deps->registry->ClearActiveSpectatorIfMatches(this);
		DestroyGekkoSession(m_gekko, m_hostGekkoHandle);
		void* const stock = m_fallbackStock;
		m_fallbackStock = nullptr;
		m_deps->registry->UnlockExclusive();

		if (stock != nullptr)
		{
			const Infra::GgpoSessionVTable* const vt = Infra::ReadSessionVTable(stock);
			if (vt != nullptr && vt->scalarDeletingDtor != nullptr)
				vt->scalarDeletingDtor(stock, nullptr, 1u);
		}

		m_deps->transport->ClearAllowedPeers();
	}

	void HybridSpectatorSession::InitializeGekko()
	{
		GekkoNetAdapter* const adapter = m_deps->transport->Adapter();
		if (adapter == nullptr || !gekko_create(&m_gekko, GekkoSpectateSession) || m_gekko == nullptr)
			return;

		GekkoConfig cfg = {};
		cfg.num_players = 2;
		cfg.max_spectators = 0;
		cfg.max_input_prediction_window = 0;
		cfg.spectator_delay = kBufferFrames;
		cfg.input_size = Core::kInputBytesPerPlayer;
		// Never accept remote raw battle snapshots into UNI2's load_game_state.
		cfg.state_size = 0;
		cfg.limited_saving = false;
		cfg.desync_detection = false;
		cfg.check_distance = 0;

		gekko_start(m_gekko, &cfg);
		gekko_net_adapter_set(m_gekko, adapter);

		GekkoNetAddress hostAddr = {};
		hostAddr.data = &m_hostSteamId;
		hostAddr.size = sizeof(m_hostSteamId);
		m_hostGekkoHandle = gekko_add_actor(m_gekko, GekkoRemotePlayer, &hostAddr);
		gekko_set_disconnect_timeout(m_gekko, static_cast<unsigned int>(m_disconnectTimeout));
	}

	bool HybridSpectatorSession::QueryStatus(Uni2NetSessionStatus& out) const
	{
		if (m_fallbackStock != nullptr)
			return false;

		out = {};
		out.peerSteamId = m_hostSteamId;
		out.players = 2;
		out.spectators = 1;
		out.synchronizing = m_synchronizing;
		out.isSpectator = true;

		if (m_gekko == nullptr || m_hostGekkoHandle < 0)
		{
			out.peerState = Infra::kPeerStateSyncing;
			return true;
		}

		out.peerState = m_disconnected
			? Infra::kPeerStateDisconnected
			: (m_synchronizing ? Infra::kPeerStateSyncing : Infra::kPeerStateRunning);

		ReadNetworkStats(m_gekko, m_hostGekkoHandle, out.pingMs, out.kbpsSent);
		return true;
	}

	void HybridSpectatorSession::HandleEvent(const GekkoSessionEvent& ev)
	{
		if (ev.type == GekkoPlayerDisconnected)
		{
			m_disconnected = true;
			FireGgpoEvent(m_callbacks, Infra::kGgpoEventDisconnected, 1);
			m_deps->host->Log(UNI2_LOG_WARN, "GekkoNet: spectator lost host %llu",
				static_cast<unsigned long long>(m_hostSteamId));
			return;
		}

		if (ev.type != GekkoPlayerConnected && ev.type != GekkoSessionStarted)
			return;

		if (!m_synchronizing)
			return;

		m_synchronizing = false;
		FireGgpoEvent(m_callbacks, Infra::kGgpoEventConnected, 1);
		FireGgpoEvent(m_callbacks, Infra::kGgpoEventSynchronized, 1);
		FireGgpoEvent(m_callbacks, Infra::kGgpoEventRunning);
		m_deps->host->Log(UNI2_LOG_INFO, "GekkoNet: spectator synchronized with host %llu",
			static_cast<unsigned long long>(m_hostSteamId));
		m_deps->host->ShowToast(m_deps->config->showToast, UNI2_TOAST_SUCCESS, "Spectating via GekkoNet");
	}

	void HybridSpectatorSession::ProcessEvents(bool fromUpdate)
	{
		if (m_gekko == nullptr)
			return;

		int count = 0;
		GekkoSessionEvent** const events = gekko_session_events(m_gekko, &count);
		const int startIndex = fromUpdate ? 0 : m_processedPollEvents;

		if (fromUpdate)
			m_processedPollEvents = 0;

		for (int i = startIndex; i < count; ++i)
		{
			if (events[i] != nullptr)
				HandleEvent(*events[i]);
		}

		if (!fromUpdate)
			m_processedPollEvents = count;
	}

	void HybridSpectatorSession::FallbackToStockSpectator(const char* reason)
	{
		// Never delete `this` or write through the caller's expired stack pointer `m_outSessionSlot`.
		// Create stock SpectatorBackend inside `m_fallbackStock` and forward all vtable calls.
		m_deps->host->Log(UNI2_LOG_INFO, "GekkoNet: spectator falling back to vanilla GGPO for host %llu (%s)",
			static_cast<unsigned long long>(m_hostSteamId), reason);
		m_deps->host->ShowToast(m_deps->config->showToast, UNI2_TOAST_INFO,
			"Spectator fallback to GGPO (%s)", reason);

		m_deps->registry->LockExclusive();
		DestroyGekkoSession(m_gekko, m_hostGekkoHandle);
		m_hostGekkoHandle = -1;
		m_deps->registry->UnlockExclusive();

		m_deps->transport->ClearAllowedPeers();

		if (m_deps->origSpectatorFactoryPtr == nullptr || m_deps->callOrigSpectatorFactory == nullptr)
			return;

		void* stock = nullptr;
		m_deps->callOrigSpectatorFactory(&stock, &m_callbacks, m_gameName, m_numPlayers,
			m_inputSize, m_localPort, m_hostIp, m_hostPort, m_hostSteamLow, m_hostSteamHigh);

		if (stock == nullptr)
			return;

		m_deps->registry->LockExclusive();
		m_fallbackStock = stock;
		m_deps->registry->UnlockExclusive();

		const Infra::GgpoSessionVTable* const vt = Infra::ReadSessionVTable(stock);
		if (vt == nullptr)
			return;

		if (m_disconnectTimeout > 0 && vt->setDisconnectTimeout != nullptr)
			vt->setDisconnectTimeout(stock, nullptr, m_disconnectTimeout);

		if (vt->setExtraTimeout != nullptr)
			vt->setExtraTimeout(stock, nullptr, m_extraTimeout);

		if (vt->doPoll != nullptr)
			vt->doPoll(stock, nullptr, 0, 0);
	}

	void* __fastcall HybridSpectatorSession::ThunkDtor(void* raw, void*, uint32_t flags)
	{
		auto* const self = static_cast<HybridSpectatorSession*>(raw);
		if ((flags & 1u) != 0)
		{
			delete self;
			return raw;
		}

		self->~HybridSpectatorSession();
		return raw;
	}

	int __fastcall HybridSpectatorSession::ThunkDoPoll(void* raw, void*, int timeout, int extra)
	{
		auto* const self = static_cast<HybridSpectatorSession*>(raw);

		if (self->m_fallbackStock != nullptr)
			return Infra::ReadSessionVTable(self->m_fallbackStock)->doPoll(self->m_fallbackStock, nullptr, timeout, extra);

		if (self->m_synchronizing)
		{
			if (self->m_deps->transport->HasChannel1Packet())
			{
				self->FallbackToStockSpectator("host uses GGPO");
				return Infra::kGgpoOk;
			}

			if (GetTickCount() - self->m_startedAtMs >= kFallbackTimeoutMs)
			{
				self->FallbackToStockSpectator("sync timeout");
				return Infra::kGgpoOk;
			}
		}

		if (self->m_gekko == nullptr)
			return Infra::kGgpoOk;

		try
		{
			gekko_network_poll(self->m_gekko);
			self->ProcessEvents(false);
		}
		catch (...)
		{
		}

		return Infra::kGgpoOk;
	}

	int __fastcall HybridSpectatorSession::ThunkAddPlayer(
		void* raw, void*, const Infra::GgpoPlayer* player, int* handle)
	{
		auto* const self = static_cast<HybridSpectatorSession*>(raw);
		if (self->m_fallbackStock != nullptr)
			return Infra::ReadSessionVTable(self->m_fallbackStock)->addPlayer(self->m_fallbackStock, nullptr, player, handle);

		return Infra::kGgpoOk;
	}

	int __fastcall HybridSpectatorSession::ThunkAddLocalInput(void* raw, void*, int handle, void* values, int size)
	{
		auto* const self = static_cast<HybridSpectatorSession*>(raw);
		if (self->m_fallbackStock != nullptr)
			return Infra::ReadSessionVTable(self->m_fallbackStock)->addLocalInput(self->m_fallbackStock, nullptr, handle, values, size);

		return Infra::kGgpoOk;
	}

	int __fastcall HybridSpectatorSession::ThunkSyncInput(void* raw, void*, void* values, int size, int* disconnectFlags)
	{
		auto* const self = static_cast<HybridSpectatorSession*>(raw);

		if (self->m_fallbackStock != nullptr)
			return Infra::ReadSessionVTable(self->m_fallbackStock)->syncInput(self->m_fallbackStock, nullptr, values, size, disconnectFlags);

		if (disconnectFlags != nullptr)
			*disconnectFlags = 0;

		if (self->m_synchronizing || self->m_gekko == nullptr || values == nullptr || size <= 0)
			return Infra::kGgpoErrorNotSynchronized;

		int count = 0;
		GekkoGameEvent** events = nullptr;
		try
		{
			events = gekko_update_session(self->m_gekko, &count);
			self->ProcessEvents(true);
		}
		catch (...)
		{
			return Infra::kGgpoErrorNotSynchronized;
		}

		for (int i = 0; i < count; ++i)
		{
			GekkoGameEvent* const ev = events[i];
			if (ev == nullptr || ev->type != GekkoAdvanceEvent)
				continue;

			CopyBoundedInputs(values, static_cast<size_t>(size), ev->data.adv.inputs, ev->data.adv.input_len);
			return Infra::kGgpoOk;
		}

		return Infra::kGgpoErrorNotSynchronized;
	}

	int __fastcall HybridSpectatorSession::ThunkIncrementFrame(void* raw, void*)
	{
		auto* const self = static_cast<HybridSpectatorSession*>(raw);
		if (self->m_fallbackStock != nullptr)
			return Infra::ReadSessionVTable(self->m_fallbackStock)->incrementFrame(self->m_fallbackStock, nullptr);

		return Infra::kGgpoOk;
	}

	int __fastcall HybridSpectatorSession::ThunkChat(void* raw, void*, const char* text)
	{
		auto* const self = static_cast<HybridSpectatorSession*>(raw);
		if (self->m_fallbackStock != nullptr)
			return Infra::ReadSessionVTable(self->m_fallbackStock)->chat(self->m_fallbackStock, nullptr, text);

		return Infra::kGgpoOk;
	}

	int __fastcall HybridSpectatorSession::ThunkDisconnectPlayer(void* raw, void*, int handle)
	{
		auto* const self = static_cast<HybridSpectatorSession*>(raw);
		if (self->m_fallbackStock != nullptr)
			return Infra::ReadSessionVTable(self->m_fallbackStock)->disconnectPlayer(self->m_fallbackStock, nullptr, handle);

		return Infra::kGgpoOk;
	}

	int __fastcall HybridSpectatorSession::ThunkGetNetworkStats(
		void* raw, void*, int handle, Infra::GgpoNetworkStats* stats)
	{
		auto* const self = static_cast<HybridSpectatorSession*>(raw);

		if (self->m_fallbackStock != nullptr)
			return Infra::ReadSessionVTable(self->m_fallbackStock)->getNetworkStats(self->m_fallbackStock, nullptr, handle, stats);

		if (stats == nullptr)
			return Infra::kGgpoErrorInvalidHandle;

		memset(stats, 0, sizeof(*stats));

		if (self->m_gekko != nullptr && self->m_hostGekkoHandle >= 0)
			ReadNetworkStats(self->m_gekko, self->m_hostGekkoHandle, stats->network.ping, stats->network.kbpsSent);

		return Infra::kGgpoOk;
	}

	int __fastcall HybridSpectatorSession::ThunkLogv(void*, void*, const char*, void*)
	{
		return Infra::kGgpoOk;
	}

	int __fastcall HybridSpectatorSession::ThunkSetFrameDelay(void* raw, void*, int handle, int delay)
	{
		auto* const self = static_cast<HybridSpectatorSession*>(raw);
		if (self->m_fallbackStock != nullptr)
			return Infra::ReadSessionVTable(self->m_fallbackStock)->setFrameDelay(self->m_fallbackStock, nullptr, handle, delay);

		return Infra::kGgpoOk;
	}

	int __fastcall HybridSpectatorSession::ThunkSetDisconnectTimeout(void* raw, void*, int timeout)
	{
		auto* const self = static_cast<HybridSpectatorSession*>(raw);
		self->m_disconnectTimeout = timeout;

		if (self->m_fallbackStock != nullptr)
			return Infra::ReadSessionVTable(self->m_fallbackStock)->setDisconnectTimeout(self->m_fallbackStock, nullptr, timeout);

		if (self->m_gekko != nullptr && timeout > 0)
			gekko_set_disconnect_timeout(self->m_gekko, static_cast<unsigned int>(timeout));

		return Infra::kGgpoOk;
	}

	int __fastcall HybridSpectatorSession::ThunkSetDisconnectNotifyStart(void* raw, void*, int timeout)
	{
		auto* const self = static_cast<HybridSpectatorSession*>(raw);
		if (self->m_fallbackStock != nullptr)
			return Infra::ReadSessionVTable(self->m_fallbackStock)->setDisconnectNotifyStart(self->m_fallbackStock, nullptr, timeout);

		return Infra::kGgpoOk;
	}

	int __fastcall HybridSpectatorSession::ThunkSetExtraTimeout(void* raw, void*, int timeout)
	{
		auto* const self = static_cast<HybridSpectatorSession*>(raw);
		self->m_extraTimeout = timeout;

		if (self->m_fallbackStock != nullptr)
			return Infra::ReadSessionVTable(self->m_fallbackStock)->setExtraTimeout(self->m_fallbackStock, nullptr, timeout);

		return Infra::kGgpoOk;
	}

	bool __fastcall HybridSpectatorSession::ThunkIsSynchronizing(void* raw, void*)
	{
		auto* const self = static_cast<HybridSpectatorSession*>(raw);
		if (self->m_fallbackStock != nullptr)
			return Infra::ReadSessionVTable(self->m_fallbackStock)->isSynchronizing(self->m_fallbackStock, nullptr);

		return self->m_synchronizing;
	}

	void __fastcall HybridSpectatorSession::ThunkOnLoopPoll(void*, void*, void*)
	{
	}
}
