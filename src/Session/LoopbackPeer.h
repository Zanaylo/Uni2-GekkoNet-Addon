#pragma once

#include "Core/Config.h"
#include "Core/InputHistory.h"
#include "Domain/NegotiationProtocol.h"
#include "Domain/PacingPolicy.h"
#include "Domain/SpectatorStream.h"
#include "Infra/LoopbackTransport.h"

#include <gekkonet.h>

#include <atomic>
#include <cstdint>
#include <thread>

namespace GekkoAddon::Session
{
	class LoopbackPeer
	{
	public:
		static constexpr uint16_t kLocalPort = 47210;
		static constexpr uint16_t kPeerPort = 47211;

		LoopbackPeer() = default;
		~LoopbackPeer();

		bool Start(const Core::Config& config, Infra::LoopbackTransport& localSide);
		void Stop();
		bool IsRunning() const { return m_running.load(std::memory_order_acquire); }

	private:
		void ThreadMain();
		void RunPlayerPeer();
		void RunSpectateViewerHost();

		Core::Config m_config;
		Infra::LoopbackTransport m_peerTransport;
		std::atomic<bool> m_stop{ false };
		std::atomic<bool> m_running{ false };
		std::thread m_thread;
	};
}
