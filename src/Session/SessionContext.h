#pragma once

#include "Core/AddonHost.h"
#include "Core/Config.h"
#include "Domain/NegotiationProtocol.h"
#include "Infra/GameBinding.h"
#include "Infra/GgpoAbi.h"
#include "Infra/ITransport.h"

#include <Windows.h>

#include <atomic>
#include <cstdint>

namespace GekkoAddon::Session
{
	class HybridSession;
	class HybridSpectatorSession;

	struct PendingSessionContext
	{
		bool armed = false;
		bool spectatorArmed = false;
		uint64_t localSteamId = 0;
		uint64_t remoteSteamId = 0;
		uint64_t lobbyId = 0;
		uint64_t spectatorSteamIds[Core::kMaxRoomSpectators] = {};
		int spectatorCount = 0;
		uint64_t vanillaSpectatorSteamIds[Core::kMaxRoomSpectators] = {};
		int vanillaSpectatorCount = 0;
		uint8_t description[Core::kMaxDescriptionBytes] = {};
		Domain::LobbyPeerKnowledge lobbyKnowledge = Domain::LobbyPeerKnowledge::Unknown;
		Core::Config config;
	};

	class SessionRegistry
	{
	public:
		void LockExclusive() { AcquireSRWLockExclusive(&m_lock); }
		void UnlockExclusive() { ReleaseSRWLockExclusive(&m_lock); }
		void LockShared() { AcquireSRWLockShared(&m_lock); }
		void UnlockShared() { ReleaseSRWLockShared(&m_lock); }

		void SetActive(HybridSession* session) { m_active.store(session, std::memory_order_release); }

		void ClearActiveIfMatches(HybridSession* session)
		{
			if (m_active.load(std::memory_order_acquire) == session)
				m_active.store(nullptr, std::memory_order_release);
		}

		HybridSession* Active() const { return m_active.load(std::memory_order_acquire); }

		HybridSession* ActiveMatching(uintptr_t sessionPtr) const
		{
			HybridSession* const active = Active();
			return reinterpret_cast<uintptr_t>(active) == sessionPtr ? active : nullptr;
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

		HybridSpectatorSession* ActiveSpectator() const
		{
			return m_activeSpectator.load(std::memory_order_acquire);
		}

		HybridSpectatorSession* ActiveSpectatorMatching(uintptr_t sessionPtr) const
		{
			HybridSpectatorSession* const active = ActiveSpectator();
			return reinterpret_cast<uintptr_t>(active) == sessionPtr ? active : nullptr;
		}

	private:
		SRWLOCK m_lock = SRWLOCK_INIT;
		std::atomic<HybridSession*> m_active{ nullptr };
		std::atomic<HybridSpectatorSession*> m_activeSpectator{ nullptr };
	};

	class SharedLock
	{
	public:
		explicit SharedLock(SessionRegistry& registry) : m_registry(registry) { m_registry.LockShared(); }
		~SharedLock() { m_registry.UnlockShared(); }

		SharedLock(const SharedLock&) = delete;
		SharedLock& operator=(const SharedLock&) = delete;

	private:
		SessionRegistry& m_registry;
	};

	struct SessionDependencies
	{
		Core::AddonHost* host = nullptr;
		Infra::ITransport* transport = nullptr;
		SessionRegistry* registry = nullptr;
		Infra::GameBinding game;

		Infra::StartSessionFn origStartSession = nullptr;
		Infra::Peer2PeerCtorFn origPeer2PeerCtor = nullptr;
		Infra::OperatorDeleteSizedFn fnOperatorDelete = nullptr;
		Infra::SerializeBattleStateFn fnSerializeState = nullptr;
	};
}
