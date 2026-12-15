#include "Session/LoopbackLauncher.h"

#include "Core/ConfigReader.h"
#include "Infra/Clock.h"
#include "Infra/GameMemory.h"
#include "Infra/LoopbackTransport.h"

#include <Windows.h>

#include <cstring>

namespace
{
	using RankMatchSetupFn = void (__cdecl*)();
	using ApplyMatchBlockFn = void (__fastcall*)(int32_t*);
	using MatchDispatchFn = void (__fastcall*)(int32_t*);
	using SessionTeardownFn = void (__cdecl*)();
	using StartSessionDirectFn = void (__fastcall*)(void*, void*);

	constexpr uint32_t kEnterTimeoutMs = 30000;
	constexpr int kBlockSlots = 12;
	constexpr int32_t kDefaultStage = 1;
	constexpr int32_t kDefaultBgm = 1;
	constexpr int32_t kDefaultSeed = 0x1234;
	constexpr uint8_t kDefaultWinRounds = 2;

	bool CallRankSetup(uintptr_t addr)
	{
		if (addr == 0)
			return false;

		__try
		{
			reinterpret_cast<RankMatchSetupFn>(addr)();
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
		return true;
	}

	bool CallApplyBlock(uintptr_t addr, int32_t* values)
	{
		if (addr == 0 || values == nullptr)
			return false;

		__try
		{
			reinterpret_cast<ApplyMatchBlockFn>(addr)(values);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
		return true;
	}

	bool CallTeardown(uintptr_t addr)
	{
		if (addr == 0)
			return false;

		__try
		{
			reinterpret_cast<SessionTeardownFn>(addr)();
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
		return true;
	}

	bool CallReturnToMenu(uintptr_t addr)
	{
		if (addr == 0)
			return false;

		int32_t command[2] = { GekkoAddon::Infra::GameOffsets::kMatchCaseMainMenu, 0 };
		__try
		{
			reinterpret_cast<MatchDispatchFn>(addr)(command);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
		return true;
	}

	bool CallStartSession(uintptr_t addr, void* holder)
	{
		if (addr == 0 || holder == nullptr)
			return false;

		__try
		{
			reinterpret_cast<StartSessionDirectFn>(addr)(holder, nullptr);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
		return true;
	}

	const char* LoopbackModeName(GekkoAddon::Core::LoopbackMode mode)
	{
		switch (mode)
		{
		case GekkoAddon::Core::LoopbackMode::Player:
			return "Player";
		case GekkoAddon::Core::LoopbackMode::SpectateHost:
			return "SpectateHost";
		case GekkoAddon::Core::LoopbackMode::SpectateViewer:
			return "SpectateViewer";
		default:
			return "Off";
		}
	}
}

namespace GekkoAddon::Session
{
	bool LoopbackLauncher::Initialize(Core::AddonHost& host, const Infra::GameBinding& game,
		StopTransportFn stopTransport)
	{
		m_host = &host;
		m_game = &game;
		m_stopTransport = stopTransport;

		m_fnRankSetup = host.SignatureAddress(Infra::GameOffsets::kFnRankMatchSetup);
		m_fnApplyBlock = host.SignatureAddress(Infra::GameOffsets::kFnApplyMatchBlock);
		m_fnDispatch = host.SignatureAddress(Infra::GameOffsets::kFnMatchDispatch);
		m_fnTeardown = host.SignatureAddress(Infra::GameOffsets::kFnSessionTeardown);
		m_fnStartSession = host.SignatureAddress(Infra::GameOffsets::kFnStartSessionFromDescription);

		if (m_fnRankSetup == 0 || m_fnApplyBlock == 0 || m_fnDispatch == 0 ||
			m_fnTeardown == 0 || m_fnStartSession == 0)
		{
			host.Log(UNI2_LOG_WARN, "GekkoNet: loopback launcher signatures unavailable");
			return false;
		}

		host.AddMainMenuButton(
			"gekkonet_loopback",
			"GekkoNet Loopback",
			"Launch or stop a 1-PC local UDP loopback match (set LoopbackTest in addon.ini)",
			&LoopbackLauncher::OnMenuToggle,
			&LoopbackLauncher::OnMenuIsOpen,
			this);
		return true;
	}

	void LoopbackLauncher::Shutdown()
	{
		if (m_host != nullptr && m_state != State::Idle)
			m_host->SetSessionBuilder(nullptr, nullptr);

		m_state = State::Idle;
		m_host = nullptr;
		m_stopTransport = nullptr;
	}

	void LoopbackLauncher::Toggle()
	{
		if (m_host == nullptr)
			return;

		if (m_state != State::Idle)
		{
			m_playlistEnabled = false;
			StopMatch("stopped by user");
			return;
		}

		const Core::Config config = Core::ConfigReader::Read(*m_host);
		if (config.loopbackMode == Core::LoopbackMode::Off)
		{
			m_host->ShowToast(true, UNI2_TOAST_INFO,
				"Set LoopbackTest = Player / SpectateHost / SpectateViewer in addon.ini");
			return;
		}

		if (Infra::GameMemory::ReadGgpoSession(*m_host, *m_game) != nullptr ||
			Infra::GameMemory::ReadLobbyId(*m_host, *m_game) != 0)
		{
			m_host->ShowToast(true, UNI2_TOAST_WARNING, "Leave your current match or room first");
			return;
		}

		const int autoDurSec = m_host->GetConfigInt(Core::kConfigSection, "LoopbackAutoDurationSec", 0);
		const uint32_t durMs = autoDurSec > 0 ? static_cast<uint32_t>(autoDurSec) * 1000u : 0u;
		if (!StartMatch(config, durMs))
			m_host->ShowToast(true, UNI2_TOAST_ERROR, "Loopback match setup failed");
	}

	bool LoopbackLauncher::StartMatch(const Core::Config& config, uint32_t durationMs)
	{
		uint8_t records[Infra::GameOffsets::kMatchRecordsSize] = {};
		std::memcpy(records + Infra::GameOffsets::kMatchRecordStage, &kDefaultStage, sizeof(kDefaultStage));
		std::memcpy(records + Infra::GameOffsets::kMatchRecordStride + Infra::GameOffsets::kMatchRecordStage,
			&kDefaultStage, sizeof(kDefaultStage));

		// Holding localSide = -1 during battle-start skips uni2.exe's Steam ch-0 0x97/0x98 handshake;
		// BuildDescription still sets desc->localIndex = 0 so GekkoNet runs as P1 with live pad input.
		const bool wroteGlobals =
			m_host->WriteMemory(m_host->RvaToAddress(Infra::GameOffsets::kMatchRecords), records, sizeof(records)) &&
			m_host->WriteValue(m_host->RvaToAddress(Infra::GameOffsets::kMatchSettingsWin), kDefaultWinRounds) &&
			m_host->WriteValue(m_host->RvaToAddress(Infra::GameOffsets::kMatchLocalSide),
				Infra::GameOffsets::kMatchSpectatorSide) &&
			m_host->WriteValue(m_host->RvaToAddress(Infra::GameOffsets::kMatchRemoteSide), int32_t{ 1 }) &&
			m_host->WriteValue(m_host->RvaToAddress(Infra::GameOffsets::kMatchKind), Infra::GameOffsets::kMatchKindRank) &&
			m_host->WriteValue(m_host->RvaToAddress(Infra::GameOffsets::kMatchSeedCounter), kDefaultSeed);
		if (!wroteGlobals)
			return false;

		m_activeConfig = config;
		m_state = State::Entering;
		m_enteredAtMs = Infra::Clock::NowMs();
		m_battleStartedAtMs = 0;
		m_autoDurationMs = durationMs;
		m_sessionSeen = false;
		m_battleEntered = false;
		m_leftRematchWait = false;
		m_restoredLocalSide = false;
		m_host->SetSessionBuilder(&LoopbackLauncher::OnSessionBuilder, this);

		if (!CallRankSetup(m_fnRankSetup))
		{
			m_host->SetSessionBuilder(nullptr, nullptr);
			m_state = State::Idle;
			return false;
		}

		int32_t ruleA = static_cast<int32_t>(m_host->ReadDwordRva(Infra::GameOffsets::kBattleRuleA));
		int32_t ruleB = static_cast<int32_t>(m_host->ReadDwordRva(Infra::GameOffsets::kBattleRuleB));
		int32_t ruleC = static_cast<int32_t>(m_host->ReadDwordRva(Infra::GameOffsets::kBattleRuleC));
		int32_t ruleD = static_cast<int32_t>(m_host->ReadDwordRva(Infra::GameOffsets::kBattleRuleD));
		if (ruleA <= 0)
		{
			ruleA = 2;
			ruleB = 99;
			ruleC = 0;
			ruleD = 0;
		}

		int32_t block[kBlockSlots] = {
			0, 0, 0,
			1, 0, 0,
			kDefaultStage, kDefaultBgm,
			ruleA, ruleB, ruleC, ruleD
		};
		if (!CallApplyBlock(m_fnApplyBlock, block))
		{
			m_host->SetSessionBuilder(nullptr, nullptr);
			m_state = State::Idle;
			return false;
		}

		m_host->WriteValue(m_host->RvaToAddress(Infra::GameOffsets::kStageLocalPick), kDefaultStage);
		m_host->WriteValue(m_host->RvaToAddress(Infra::GameOffsets::kMatchLocalSide),
			Infra::GameOffsets::kMatchSpectatorSide);

		m_host->Log(UNI2_LOG_INFO, "GekkoNet: launching 1-PC loopback (%s, rtt=%dms, jitter=%dms, loss=%d%%)",
			LoopbackModeName(config.loopbackMode), config.loopbackRttMs, config.loopbackJitterMs,
			config.loopbackLossPct);
		m_host->ShowToast(true, UNI2_TOAST_INFO, "Loopback %s (%dms, %d%% loss)",
			LoopbackModeName(config.loopbackMode), config.loopbackRttMs, config.loopbackLossPct);
		return true;
	}

	void LoopbackLauncher::StopMatch(const char* reason)
	{
		if (m_host == nullptr)
			return;

		m_host->Log(UNI2_LOG_INFO, "GekkoNet: ending 1-PC loopback (%s)", reason != nullptr ? reason : "done");
		m_host->SetSessionBuilder(nullptr, nullptr);

		if (Infra::GameMemory::ReadGgpoSession(*m_host, *m_game) != nullptr)
			CallTeardown(m_fnTeardown);

		const uint8_t zero = 0;
		m_host->WriteValue(m_host->RvaToAddress(Infra::GameOffsets::kOnlineMatchFlag), zero);
		m_host->WriteValue(m_host->RvaToAddress(Infra::GameOffsets::kExternalInputFlag), zero);
		m_host->WriteValue(m_host->RvaToAddress(Infra::GameOffsets::kMatchLocalSide),
			Infra::GameOffsets::kMatchSpectatorSide);

		if (m_stopTransport != nullptr)
			m_stopTransport();

		CallReturnToMenu(m_fnDispatch);
		m_state = State::Idle;
		m_lastIdleMenuMs = 0;
		m_sessionSeen = false;
		m_battleEntered = false;
		m_leftRematchWait = false;
		m_restoredLocalSide = false;
	}

	void LoopbackLauncher::TickAutoPlaylist(int scene)
	{
		if (scene != 5)
		{
			m_lastIdleMenuMs = 0;
			return;
		}

		if (!m_playlistChecked)
		{
			m_playlistChecked = true;
			m_playlistEnabled = m_host->GetConfigInt(Core::kConfigSection, "LoopbackAutoStart", 0) != 0;
			m_playlistIndex = 0;
		}

		if (!m_playlistEnabled)
			return;

		const uint32_t now = Infra::Clock::NowMs();
		if (m_lastIdleMenuMs == 0)
		{
			m_lastIdleMenuMs = now;
			return;
		}

		if (now - m_lastIdleMenuMs < 3000)
			return;

		struct Step
		{
			Core::LoopbackMode mode;
			int rttMs;
			int jitterMs;
			int lossPct;
			int driftPpm;
			int runahead;
			int saveStride;
			uint32_t durationMs;
			const char* label;
		};

		static constexpr Step kDefaultPlaylist[] = {
			{ Core::LoopbackMode::Player, 50, 5, 0, 0, 0, 3, 18000, "1/5 Player 50ms R0" },
			{ Core::LoopbackMode::Player, 150, 10, 1, 0, 0, 3, 20000, "2/5 Player 150ms R0" },
			{ Core::LoopbackMode::Player, 150, 10, 1, 0, 1, 3, 20000, "3/5 Player 150ms R1" },
			{ Core::LoopbackMode::SpectateHost, 150, 10, 1, 0, 0, 3, 22000, "4/5 SpectateHost 150ms" },
			{ Core::LoopbackMode::SpectateViewer, 150, 10, 1, 0, 0, 3, 18000, "5/5 SpectateViewer 150ms" }
		};

		static constexpr Step kExtendedPlaylist[] = {
			{ Core::LoopbackMode::Player, 50, 5, 0, 0, 0, 1, 16000, "1/12 Player 50ms R0 Dense(S1)" },
			{ Core::LoopbackMode::Player, 50, 5, 0, 0, 0, 3, 16000, "2/12 Player 50ms R0 Sparse(S3)" },
			{ Core::LoopbackMode::Player, 150, 10, 1, 0, 0, 1, 18000, "3/12 Player 150ms R0 Dense(S1)" },
			{ Core::LoopbackMode::Player, 150, 10, 1, 0, 0, 3, 18000, "4/12 Player 150ms R0 Sparse(S3)" },
			{ Core::LoopbackMode::Player, 150, 10, 1, 0, 0, 0, 18000, "5/12 Player 150ms R0 AutoStride" },
			{ Core::LoopbackMode::Player, 150, 10, 1, 0, 1, 3, 18000, "6/12 Player 150ms R1 Sparse(S3)" },
			{ Core::LoopbackMode::Player, 150, 10, 1, 0, 2, 1, 18000, "7/12 Player 150ms R2 Dense(S1)" },
			{ Core::LoopbackMode::Player, 150, 25, 5, 0, 0, 3, 20000, "8/12 Player 150ms WiFi(J25 L5%)" },
			{ Core::LoopbackMode::Player, 260, 15, 2, 0, 0, 3, 20000, "9/12 Player 260ms Transatlantic" },
			{ Core::LoopbackMode::Player, 150, 8, 0, 1000, 0, 3, 25000, "10/12 Player 150ms Drift+1000ppm" },
			{ Core::LoopbackMode::SpectateHost, 150, 10, 1, 0, 0, 3, 20000, "11/12 SpectateHost 150ms" },
			{ Core::LoopbackMode::SpectateViewer, 150, 10, 1, 0, 0, 3, 18000, "12/12 SpectateViewer 150ms" }
		};

		char playlistMode[24] = {};
		const bool extended = m_host->GetConfigString(
			Core::kConfigSection, "LoopbackPlaylist", "default", playlistMode, sizeof(playlistMode)) &&
			_stricmp(playlistMode, "extended") == 0;
		const Step* const playlist = extended ? kExtendedPlaylist : kDefaultPlaylist;
		const int playlistCount = extended
			? static_cast<int>(sizeof(kExtendedPlaylist) / sizeof(kExtendedPlaylist[0]))
			: static_cast<int>(sizeof(kDefaultPlaylist) / sizeof(kDefaultPlaylist[0]));

		if (m_playlistIndex >= playlistCount)
		{
			m_playlistEnabled = false;
			m_host->Log(UNI2_LOG_INFO, "GekkoNet: automated playlist complete (%d/%d)", playlistCount, playlistCount);
			m_host->ShowToast(true, UNI2_TOAST_SUCCESS, "Automated test suite complete (%d/%d)!",
				playlistCount, playlistCount);
			return;
		}

		const Step& step = playlist[m_playlistIndex++];
		Core::Config cfg = Core::ConfigReader::Read(*m_host);
		cfg.enabled = true;
		cfg.inputDelay = Core::kAutoInputDelay;
		cfg.loopbackMode = step.mode;
		cfg.loopbackRttMs = step.rttMs;
		cfg.loopbackJitterMs = step.jitterMs;
		cfg.loopbackLossPct = step.lossPct;
		cfg.loopbackDriftPpm = step.driftPpm;
		cfg.runahead = step.runahead;
		cfg.saveStride = step.saveStride;

		m_host->Log(UNI2_LOG_INFO, "GekkoNet: playlist starting %s", step.label);
		StartMatch(cfg, step.durationMs);
	}

	void LoopbackLauncher::HoldBattleStart() const
	{
		const uintptr_t base = m_host->RvaToAddress(Infra::GameOffsets::kReadyFlags);
		if (base == 0)
			return;

		const uint8_t raised = 1;
		for (int side = -1; side <= 1; ++side)
		{
			const intptr_t offset = static_cast<intptr_t>(side) * Infra::GameOffsets::kReadyPhasesPerSide +
				Infra::GameOffsets::kReadyBattleStart;
			const uintptr_t addr = static_cast<uintptr_t>(static_cast<intptr_t>(base) + offset);
			m_host->WriteValue(addr, raised);
		}
	}

	void LoopbackLauncher::BuildDescription(bool isViewer)
	{
		std::memset(m_desc, 0, sizeof(m_desc));

		auto put32 = [this](uintptr_t offset, uint32_t value)
		{
			std::memcpy(m_desc + offset, &value, sizeof(value));
		};

		const uint32_t delayOpt = m_host->ReadDwordRva(Infra::GameOffsets::kInputDelayOption) & 0xffu;
		const uint32_t padSlot = m_host->ReadDwordRva(Infra::GameOffsets::kNetplayPadSlot);
		const uint64_t remoteId = Infra::LoopbackTransport::kRemoteFakeId;

		put32(Infra::GameOffsets::kDescGgpo, 1u);
		put32(Infra::GameOffsets::kDescLocalIndex, isViewer ? 2u : 0u);
		put32(Infra::GameOffsets::kDescLocalPort, Infra::GameOffsets::kGgpoLocalPort);
		put32(Infra::GameOffsets::kDescFrameDelay, delayOpt);
		put32(Infra::GameOffsets::kDescPadSlot, padSlot);
		put32(Infra::GameOffsets::kDescRemotePort, Infra::GameOffsets::kGgpoLocalPort);
		put32(Infra::GameOffsets::kDescRemoteSteamLow, static_cast<uint32_t>(remoteId & 0xffffffffu));
		put32(Infra::GameOffsets::kDescRemoteSteamHigh, static_cast<uint32_t>(remoteId >> 32));
		strncpy_s(reinterpret_cast<char*>(m_desc + Infra::GameOffsets::kDescRemoteIp),
			Infra::GameOffsets::kDescRemoteIpBytes, "127.0.0.1", _TRUNCATE);
	}

	bool LoopbackLauncher::HandleSessionBuilder(void* holder)
	{
		if (m_state != State::Entering || holder == nullptr || m_host == nullptr)
			return false;

		const bool isViewer = m_activeConfig.loopbackMode == Core::LoopbackMode::SpectateViewer;
		BuildDescription(isViewer);

		const uintptr_t descPtr = reinterpret_cast<uintptr_t>(m_desc);
		if (!m_host->WriteValue(reinterpret_cast<uintptr_t>(holder), descPtr))
			return false;

		if (!CallStartSession(m_fnStartSession, holder))
		{
			StopMatch("StartSessionFromDescription faulted");
			return true;
		}

		m_state = State::Running;
		return true;
	}

	void LoopbackLauncher::OnFrame()
	{
		if (m_host == nullptr)
			return;

		const int scene = (m_host->Raw() != nullptr && m_host->Raw()->getScene != nullptr)
			? m_host->Raw()->getScene()
			: -1;

		if (m_state == State::Idle)
		{
			TickAutoPlaylist(scene);
			return;
		}

		HoldBattleStart();

		const uint32_t now = Infra::Clock::NowMs();
		if (m_state == State::Entering)
		{
			if (now - m_enteredAtMs >= kEnterTimeoutMs)
				StopMatch("match did not start in time");
			return;
		}

		const bool hasSession = Infra::GameMemory::ReadGgpoSession(*m_host, *m_game) != nullptr;
		if (hasSession)
			m_sessionSeen = true;

		if (!m_sessionSeen)
			return;

		if (scene == 1)
		{
			if (!m_battleEntered)
			{
				m_battleEntered = true;
				m_battleStartedAtMs = now;
			}

			if (!m_restoredLocalSide && m_activeConfig.loopbackMode != Core::LoopbackMode::SpectateViewer)
			{
				m_host->WriteValue(m_host->RvaToAddress(Infra::GameOffsets::kMatchLocalSide), int32_t{ 0 });
				m_restoredLocalSide = true;
			}

			if (m_autoDurationMs > 0 && now - m_battleStartedAtMs >= m_autoDurationMs)
			{
				StopMatch("auto test duration elapsed");
				return;
			}
		}
		else if (m_battleEntered)
		{
			// Leave before scene 12 runs ranked post-match result upload against synthetic match records.
			StopMatch("match finished");
			return;
		}

		const bool awaitingRematch =
			m_host->ReadDwordRva(Infra::GameOffsets::kAfterMatchState) == Infra::GameOffsets::kAfterMatchAwaitRematch;
		if (!awaitingRematch)
			m_leftRematchWait = true;

		if ((awaitingRematch && m_leftRematchWait) || !hasSession)
			StopMatch("match finished");
	}

	void __stdcall LoopbackLauncher::OnMenuToggle(void* user)
	{
		if (user != nullptr)
			static_cast<LoopbackLauncher*>(user)->Toggle();
	}

	bool __stdcall LoopbackLauncher::OnMenuIsOpen(void* user)
	{
		return user != nullptr && static_cast<LoopbackLauncher*>(user)->IsActive();
	}

	bool __stdcall LoopbackLauncher::OnSessionBuilder(void* holder, void* user)
	{
		return user != nullptr && static_cast<LoopbackLauncher*>(user)->HandleSessionBuilder(holder);
	}
}
