#pragma once

#include "Core/AddonHost.h"
#include "Core/Config.h"
#include "Domain/NegotiationProtocol.h"
#include "Infra/GgpoAbi.h"
#include "Infra/ITransport.h"

#include <Addons/AddonApi.h>
#include <Windows.h>

#include <atomic>
#include <cstdint>

namespace GekkoAddon::Session
{
	class HybridSession;
	class HybridSpectatorSession;

	using SpectatorFactoryCallFn = int (__cdecl*)(
		void** outSession,
		Infra::GgpoCallbacks* callbacks,
		const char* game,
		uint32_t numPlayers,
		uint32_t inputSize,
		uint32_t localPort,
		const char* hostIp,
		uint32_t hostPort,
		uint32_t hostSteamLow,
		uint32_t hostSteamHigh);

	struct PendingSessionContext
	{
		bool armed = false;
		uint64_t localSteamId = 0;
		uint64_t remoteSteamId = 0;
		Domain::LobbyPeerKnowledge lobbyKnowledge = Domain::LobbyPeerKnowledge::Unknown;
		int spectatorCount = 0;
		uint64_t spectators[Core::kMaxSpectators] = {};
	};

	class SessionRegistry
	{
	public:
		void LockExclusive() { AcquireSRWLockExclusive(&m_lock); }
		void UnlockExclusive() { ReleaseSRWLockExclusive(&m_lock); }
		void LockShared() { AcquireSRWLockShared(&m_lock); }
		void UnlockShared() { ReleaseSRWLockShared(&m_lock); }

		void SetActiveP2P(HybridSession* session)
		{
			m_activeP2P.store(session, std::memory_order_release);
		}

		void ClearActiveP2PIfMatches(HybridSession* session)
		{
			if (m_activeP2P.load(std::memory_order_acquire) == session)
				m_activeP2P.store(nullptr, std::memory_order_release);
		}

		void SetActiveSpectator(HybridSpectatorSession* session)
		{
			m_activeSpectator.store(session, std::memory_order_release);
		}

		void ClearActiveSpectatorIfMatches(HybridSpectatorSession* session)
		{
			if (m_activeSpectator.load(std::memory_order_acquire) == session)
				m_activeSpectator.store(nullptr, std::memory_order_release);
		}

		void ClearAll()
		{
			LockExclusive();
			m_activeP2P.store(nullptr, std::memory_order_release);
			m_activeSpectator.store(nullptr, std::memory_order_release);
			UnlockExclusive();
		}

		HybridSession* ActiveP2P() const
		{
			return m_activeP2P.load(std::memory_order_acquire);
		}

		HybridSpectatorSession* ActiveSpectator() const
		{
			return m_activeSpectator.load(std::memory_order_acquire);
		}

	private:
		SRWLOCK m_lock = SRWLOCK_INIT;
		std::atomic<HybridSession*> m_activeP2P{ nullptr };
		std::atomic<HybridSpectatorSession*> m_activeSpectator{ nullptr };
	};

	struct SessionDependencies
	{
		Core::AddonHost* host = nullptr;
		Infra::ITransport* transport = nullptr;
		const Core::Config* config = nullptr;
		SessionRegistry* registry = nullptr;

		Infra::Peer2PeerCtorFn origPeer2PeerCtor = nullptr;
		Infra::OperatorDeleteSizedFn fnOperatorDelete = nullptr;
		Infra::SerializeBattleStateFn fnSerializeState = nullptr;
		SpectatorFactoryCallFn callOrigSpectatorFactory = nullptr;
		void* origSpectatorFactoryPtr = nullptr;
	};
}
