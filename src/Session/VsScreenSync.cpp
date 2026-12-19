#include "Session/VsScreenSync.h"

#include "Domain/VsSyncPolicy.h"
#include "Infra/GameMemory.h"
#include "Infra/GameOffsets.h"
#include "Infra/GgpoAbi.h"
#include "Session/SessionBackend.h"

#include <cstring>

namespace
{
	namespace Uni2 = GekkoAddon::Infra::GameOffsets;
	namespace Mbtl = GekkoAddon::Infra::MbtlOffsets;

	// Both UNI2 (0x2b0a00) and MBTL (0x24e910) use __thiscall with two unused stack dwords (ret 8).
	using BuildBattleSessionFn = void (__fastcall*)(void* holder, void* edx, uint32_t unused0, uint32_t unused1);
	using CheckRankedReadyPhaseFn = bool (__stdcall*)(int phase);

	struct GameLayout
	{
		bool isUni2;
		uintptr_t fnBuildBattleSession;
		uintptr_t fnCheckRankedReadyPhase;
		uintptr_t sceneId;
		int32_t sceneBattleStart;
		uintptr_t ggpoPollGuard;
		uintptr_t onlineMatchFlag;
		uintptr_t replayFlag;
		uintptr_t battleStartInitFlag;
		uintptr_t battleStartVsDone;
		uintptr_t battleStartState;
		uintptr_t matchKind;
		uintptr_t matchLocalSide;
		uintptr_t roomTaskState;
		int32_t roomTaskStarting;
		int32_t roomTaskBarrier;
		int32_t roomTaskBattle;
		uintptr_t battleStartSessionStep;
		uintptr_t battleStartSessionHolder;
		uintptr_t rankedSessionStep;
		uintptr_t rankedSessionHolder;
		uintptr_t externalInputFlag;
		uintptr_t externalInputResetDword;
		uintptr_t battleStartClearByte;
		uintptr_t battleStartClearDword;
		uintptr_t battleStartSyncTimer;
	};

	constexpr GameLayout kUni2Layout = {
		true,
		Uni2::kFnBuildBattleSession,
		Uni2::kFnCheckRankedReadyPhase,
		Uni2::kSceneId,
		Uni2::kSceneBattleStart,
		Uni2::kGgpoPollGuard,
		Uni2::kOnlineMatchFlag,
		Uni2::kReplayFlag,
		Uni2::kBattleStartInitFlag,
		Uni2::kBattleStartVsDone,
		Uni2::kBattleStartState,
		Uni2::kMatchKind,
		Uni2::kMatchLocalSide,
		Uni2::kRoomTaskState,
		Uni2::kRoomTaskBattleStarting,
		Uni2::kRoomTaskBarrier,
		Uni2::kRoomTaskBattle,
		Uni2::kBattleStartSessionStep,
		Uni2::kBattleStartSessionHolder,
		Uni2::kRankedSessionStep,
		Uni2::kRankedSessionHolder,
		Uni2::kExternalInputFlag,
		Uni2::kExternalInputResetDword,
		Uni2::kBattleStartClearByte,
		Uni2::kBattleStartClearDword,
		Uni2::kBattleStartSyncTimer
	};

	constexpr GameLayout kMbtlLayout = {
		false,
		Mbtl::kFnBuildBattleSession,
		Mbtl::kFnCheckRankedReadyPhase,
		Mbtl::kSceneId,
		Mbtl::kSceneBattleStart,
		Mbtl::kGgpoPollGuard,
		Mbtl::kOnlineMatchFlag,
		Mbtl::kReplayFlag,
		Mbtl::kBattleStartInitFlag,
		Mbtl::kBattleStartVsDone,
		Mbtl::kBattleStartState,
		Mbtl::kMatchKind,
		Mbtl::kMatchLocalSide,
		Mbtl::kRoomTaskState,
		Mbtl::kRoomTaskBattleStarting,
		Mbtl::kRoomTaskBarrier,
		Mbtl::kRoomTaskBattle,
		Mbtl::kBattleStartSessionStep,
		Mbtl::kBattleStartSessionHolder,
		Mbtl::kRankedSessionStep,
		Mbtl::kRankedSessionHolder,
		Mbtl::kExternalInputFlag,
		Mbtl::kExternalInputResetDword,
		0,
		0,
		0
	};

	BuildBattleSessionFn g_fnBuildSession = nullptr;
	CheckRankedReadyPhaseFn g_fnCheckRankedReady = nullptr;
	const GameLayout* g_layout = nullptr;

	bool MatchesPrologue(const GekkoAddon::Core::AddonHost& host, uintptr_t addr, const uint8_t* expected, size_t size)
	{
		uint8_t actual[16] = {};
		if (addr == 0 || size > sizeof(actual))
			return false;

		return host.ReadMemory(actual, addr, size) && std::memcmp(actual, expected, size) == 0;
	}

	void PollAndAdvanceStep(const GekkoAddon::Core::AddonHost& host, const GekkoAddon::Infra::GameBinding& game,
		uintptr_t stepRva, int32_t currentStep)
	{
		void* const session = GekkoAddon::Infra::GameMemory::ReadGgpoSession(host, game);
		const GekkoAddon::Infra::GgpoSessionVTable* const vt = GekkoAddon::Infra::ReadSessionVTable(session);

		if (session != nullptr && vt != nullptr && vt->doPoll != nullptr)
		{
			const uintptr_t guardAddr = g_layout != nullptr ? host.RvaToAddress(g_layout->ggpoPollGuard) : 0;
			const uint8_t zero = 0;
			const uint8_t one = 1;
			if (guardAddr != 0)
				host.WriteValue(guardAddr, zero);
			vt->doPoll(session, nullptr, 0, 0);
			if (guardAddr != 0)
				host.WriteValue(guardAddr, one);
		}

		if (currentStep != 2)
			return;

		void* const afterSession = GekkoAddon::Infra::GameMemory::ReadGgpoSession(host, game);
		const GekkoAddon::Infra::GgpoSessionVTable* const afterVt = GekkoAddon::Infra::ReadSessionVTable(afterSession);
		const bool synced = afterSession == nullptr || afterVt == nullptr || afterVt->isSynchronizing == nullptr ||
			!afterVt->isSynchronizing(afterSession, nullptr);
		if (synced)
			host.WriteDwordRva(stepRva, 3);
	}

	void ClearOptionalPostBuildFields(const GekkoAddon::Core::AddonHost& host, bool clearSyncTimer)
	{
		if (g_layout == nullptr)
			return;

		if (g_layout->battleStartClearByte != 0)
		{
			const uint8_t zero = 0;
			host.WriteValue(host.RvaToAddress(g_layout->battleStartClearByte), zero);
		}
		if (g_layout->battleStartClearDword != 0)
			host.WriteDwordRva(g_layout->battleStartClearDword, 0);
		if (clearSyncTimer && g_layout->battleStartSyncTimer != 0)
			host.WriteDwordRva(g_layout->battleStartSyncTimer, 0);
	}
}

namespace GekkoAddon::Session::VsScreenSync
{
	void Initialize(const Core::AddonHost& host, const Infra::GameBinding& game)
	{
		Shutdown();
		const GameLayout* layout = nullptr;
		if (game.profile == &Infra::kUni2Profile)
			layout = &kUni2Layout;
		else if (game.profile == &Infra::kMbtlProfile)
			layout = &kMbtlLayout;
		else
			return;

		static constexpr uint8_t kUni2BuildPrologue[] = { 0x53, 0x8B, 0xDC, 0x83, 0xEC, 0x08, 0x83, 0xE4, 0xF8 };
		static constexpr uint8_t kMbtlBuildPrologue[] = {
			0x56, 0x8B, 0xF1, 0x68, 0xC0, 0x06, 0x00, 0x00, 0x6A, 0x00, 0x8D, 0x46, 0x04, 0xC7, 0x06
		};
		static constexpr uint8_t kReadyPrologue[] = { 0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x10, 0x01, 0x00, 0x00, 0xA1 };

		const uint8_t* const buildPrologue = layout->isUni2 ? kUni2BuildPrologue : kMbtlBuildPrologue;
		const size_t buildPrologueSize = layout->isUni2 ? sizeof(kUni2BuildPrologue) : sizeof(kMbtlBuildPrologue);

		const uintptr_t buildAddr = host.RvaToAddress(layout->fnBuildBattleSession);
		const uintptr_t readyAddr = host.RvaToAddress(layout->fnCheckRankedReadyPhase);
		if (!MatchesPrologue(host, buildAddr, buildPrologue, buildPrologueSize) ||
			!MatchesPrologue(host, readyAddr, kReadyPrologue, sizeof(kReadyPrologue)))
		{
			return;
		}

		g_fnBuildSession = reinterpret_cast<BuildBattleSessionFn>(buildAddr);
		g_fnCheckRankedReady = reinterpret_cast<CheckRankedReadyPhaseFn>(readyAddr);
		g_layout = layout;
	}

	void Shutdown()
	{
		g_fnBuildSession = nullptr;
		g_fnCheckRankedReady = nullptr;
		g_layout = nullptr;
	}

	void OnFrame(const Core::AddonHost& host, const Infra::GameBinding& game, bool enabled)
	{
		if (g_layout == nullptr || g_fnBuildSession == nullptr)
			return;

		Domain::VsSyncSnapshot snap = {};
		snap.enabled = enabled;
		snap.sceneId = static_cast<int32_t>(host.ReadDwordRva(g_layout->sceneId));
		if (snap.sceneId != g_layout->sceneBattleStart)
			return;

		uint8_t onlineFlag = 0;
		uint8_t replayFlag = 0;
		host.ReadValue(host.RvaToAddress(g_layout->onlineMatchFlag), onlineFlag);
		host.ReadValue(host.RvaToAddress(g_layout->replayFlag), replayFlag);

		snap.onlineMatch = onlineFlag != 0;
		snap.replay = replayFlag != 0;
		snap.initFlag = static_cast<int32_t>(host.ReadDwordRva(g_layout->battleStartInitFlag));
		snap.battleStartState = static_cast<int32_t>(host.ReadDwordRva(g_layout->battleStartState));
		snap.matchKind = static_cast<int32_t>(host.ReadDwordRva(g_layout->matchKind));
		snap.localSide = static_cast<int32_t>(host.ReadDwordRva(g_layout->matchLocalSide));
		snap.roomTask = static_cast<int32_t>(host.ReadDwordRva(g_layout->roomTaskState));
		snap.roomTaskStarting = g_layout->roomTaskStarting;
		snap.roomTaskBattle = g_layout->roomTaskBattle;
		snap.roomSessionStep = static_cast<int32_t>(host.ReadDwordRva(g_layout->battleStartSessionStep));
		snap.rankedSessionStep = static_cast<int32_t>(host.ReadDwordRva(g_layout->rankedSessionStep));

		switch (Domain::VsSyncPolicy::Evaluate(snap))
		{
		case Domain::VsSyncAction::EnterRoomBarrier:
			host.WriteDwordRva(g_layout->roomTaskState, static_cast<uint32_t>(g_layout->roomTaskBarrier));
			host.Log(UNI2_LOG_INFO, "GekkoNet: started room barrier 5 during VS screen (state %d)",
				snap.battleStartState);
			return;

		case Domain::VsSyncAction::BuildRoomSession:
		{
			void* const holder = reinterpret_cast<void*>(host.RvaToAddress(g_layout->battleStartSessionHolder));
			if (holder == nullptr)
				return;

			g_fnBuildSession(holder, nullptr, 0, 0);
			ClearOptionalPostBuildFields(host, true);
			host.WriteDwordRva(g_layout->battleStartSessionStep, 2);
			host.Log(UNI2_LOG_INFO, "GekkoNet: built room session during VS screen (state %d)",
				snap.battleStartState);
			PollAndAdvanceStep(host, game, g_layout->battleStartSessionStep, 2);
			return;
		}

		case Domain::VsSyncAction::PollRoomSession:
			PollAndAdvanceStep(host, game, g_layout->battleStartSessionStep, snap.roomSessionStep);
			// Spectators cannot skip the VS screen (UNI2 0x445d00, MBTL 0x3bf0f0); finish it once host frames arrive.
			if (g_layout->battleStartVsDone != 0 && snap.localSide < 0 &&
				snap.battleStartState == Uni2::kBattleStartVsScreen &&
				SessionBackend::HasSpectatorFrames() && host.ReadDwordRva(g_layout->battleStartVsDone) == 0)
			{
				host.WriteDwordRva(g_layout->battleStartVsDone, 1);
				host.Log(UNI2_LOG_INFO, "GekkoNet: host battle frames arrived, finishing spectator VS screen");
			}
			return;

		case Domain::VsSyncAction::BuildRankedSession:
		{
			if (g_fnCheckRankedReady == nullptr || !g_fnCheckRankedReady(1))
				return;

			void* const holder = reinterpret_cast<void*>(host.RvaToAddress(g_layout->rankedSessionHolder));
			if (holder == nullptr)
				return;

			const uint8_t one = 1;
			host.WriteValue(host.RvaToAddress(g_layout->externalInputFlag), one);
			host.WriteDwordRva(g_layout->externalInputResetDword, 0);
			g_fnBuildSession(holder, nullptr, 0, 0);
			ClearOptionalPostBuildFields(host, false);
			host.WriteDwordRva(g_layout->rankedSessionStep, 2);
			host.Log(UNI2_LOG_INFO, "GekkoNet: built ranked session during VS fade (state %d)",
				snap.battleStartState);
			PollAndAdvanceStep(host, game, g_layout->rankedSessionStep, 2);
			return;
		}

		case Domain::VsSyncAction::PollRankedSession:
			PollAndAdvanceStep(host, game, g_layout->rankedSessionStep, snap.rankedSessionStep);
			return;

		case Domain::VsSyncAction::None:
		default:
			return;
		}
	}
}
