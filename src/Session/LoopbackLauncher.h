#pragma once

#include "Core/AddonHost.h"
#include "Core/Config.h"
#include "Infra/GameBinding.h"
#include "Infra/GameOffsets.h"

#include <cstdint>

namespace GekkoAddon::Session
{
	class LoopbackLauncher
	{
	public:
		using StopTransportFn = void (*)();

		bool Initialize(Core::AddonHost& host, const Infra::GameBinding& game, StopTransportFn stopTransport);
		void OnFrame();
		void Shutdown();

		bool IsActive() const { return m_state != State::Idle; }
		const Core::Config* ActiveConfigOverride() const
		{
			return m_state != State::Idle ? &m_activeConfig : nullptr;
		}
		void Toggle();

	private:
		enum class State : uint8_t
		{
			Idle = 0,
			Entering,
			Running
		};

		bool StartMatch(const Core::Config& config, uint32_t durationMs);
		void StopMatch(const char* reason);
		void TickAutoPlaylist(int scene);
		void HoldBattleStart() const;
		void BuildDescription(bool isViewer);
		bool HandleSessionBuilder(void* holder);

		static void __stdcall OnMenuToggle(void* user);
		static bool __stdcall OnMenuIsOpen(void* user);
		static bool __stdcall OnSessionBuilder(void* holder, void* user);

		Core::AddonHost* m_host = nullptr;
		const Infra::GameBinding* m_game = nullptr;
		StopTransportFn m_stopTransport = nullptr;

		uintptr_t m_fnRankSetup = 0;
		uintptr_t m_fnApplyBlock = 0;
		uintptr_t m_fnDispatch = 0;
		uintptr_t m_fnTeardown = 0;
		uintptr_t m_fnStartSession = 0;

		State m_state = State::Idle;
		Core::Config m_activeConfig;
		uint32_t m_enteredAtMs = 0;
		uint32_t m_battleStartedAtMs = 0;
		uint32_t m_autoDurationMs = 0;
		uint32_t m_lastIdleMenuMs = 0;
		int m_playlistIndex = 0;
		bool m_playlistEnabled = false;
		bool m_playlistChecked = false;
		bool m_sessionSeen = false;
		bool m_battleEntered = false;
		bool m_leftRematchWait = false;
		bool m_restoredLocalSide = false;
		uint8_t m_desc[Infra::GameOffsets::kSessionDescriptionSize] = {};
	};
}
