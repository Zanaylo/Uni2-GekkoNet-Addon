#include "Ui/LobbySlotTracker.h"

#include "Infra/GameMemory.h"
#include "Infra/GgpoAbi.h"

#include <Windows.h>

#include <cstring>

namespace
{
	const GekkoAddon::Core::AddonHost* g_host = nullptr;
	GekkoAddon::Infra::LobbySlotDrawFn g_origLobbySlotDraw = nullptr;
	void* g_hookTarget = nullptr;
	SRWLOCK g_slotLock = SRWLOCK_INIT;
	GekkoAddon::Ui::DrawnLobbySlot g_slots[GekkoAddon::Infra::GameOffsets::kLobbySlotCount] = {};
	volatile LONG g_renderFrame = 0;
	volatile LONG g_shuttingDown = 0;

	void __fastcall DetourLobbySlotDraw(void* self, void*, const void* slotData, uint32_t arg2)
	{
		if (g_origLobbySlotDraw != nullptr)
			g_origLobbySlotDraw(self, slotData, arg2);

		if (InterlockedCompareExchange(&g_shuttingDown, 0, 0) != 0)
			return;

		if (g_host == nullptr || self == nullptr || slotData == nullptr)
			return;

		int row = -1;
		int entryIndex = -1;
		const uintptr_t dataAddr = reinterpret_cast<uintptr_t>(slotData);
		if (!g_host->ReadValue(dataAddr, row) || !g_host->ReadValue(dataAddr + sizeof(int), entryIndex))
			return;

		if (row < 0 || row >= GekkoAddon::Infra::GameOffsets::kLobbySlotCount)
			return;

		float slideX = 0.0f;
		const uintptr_t slideAddr = reinterpret_cast<uintptr_t>(self) + GekkoAddon::Infra::GameOffsets::kLobbySlotSlideXOffset;
		if (!g_host->ReadValue(slideAddr, slideX))
			return;

		uint64_t steamId = 0;
		if (!GekkoAddon::Infra::GameMemory::ReadLobbySlotSteamId(*g_host, entryIndex, steamId) &&
			!GekkoAddon::Infra::GameMemory::ReadLobbySlotSteamId(*g_host, row, steamId))
		{
			return;
		}

		const uint32_t frameNow = static_cast<uint32_t>(InterlockedCompareExchange(&g_renderFrame, 0, 0));
		AcquireSRWLockExclusive(&g_slotLock);
		GekkoAddon::Ui::DrawnLobbySlot& slot = g_slots[row];
		slot.iconX = slideX + GekkoAddon::Ui::LobbySlotTracker::kIconOffsetX;
		slot.iconY = GekkoAddon::Ui::LobbySlotTracker::kRowBaseY +
			static_cast<float>(row) * GekkoAddon::Ui::LobbySlotTracker::kRowStepY;
		slot.steamId = steamId;
		slot.frame = frameNow;
		ReleaseSRWLockExclusive(&g_slotLock);
	}
}

namespace GekkoAddon::Ui
{
	bool LobbySlotTracker::Install(const Core::AddonHost& host)
	{
		InterlockedExchange(&g_shuttingDown, 0);
		g_host = &host;

		const uintptr_t addr = host.RvaToAddress(Infra::GameOffsets::kFnLobbySlotDraw);
		if (addr == 0)
			return false;

		g_hookTarget = reinterpret_cast<void*>(addr);
		if (!host.CreateHook(g_hookTarget, reinterpret_cast<void*>(&DetourLobbySlotDraw),
			reinterpret_cast<void**>(&g_origLobbySlotDraw), "GekkoNet::LobbySlotDraw"))
		{
			g_hookTarget = nullptr;
			return false;
		}

		host.Log(UNI2_LOG_INFO, "GekkoNet[RmlUi]: lobby slot hook installed");
		return true;
	}

	void LobbySlotTracker::Shutdown()
	{
		InterlockedExchange(&g_shuttingDown, 1);

		if (g_host != nullptr && g_hookTarget != nullptr)
			g_host->SetHookEnabled(g_hookTarget, false);

		g_hookTarget = nullptr;
		g_origLobbySlotDraw = nullptr;
		g_host = nullptr;
	}

	uint32_t LobbySlotTracker::AdvanceRenderFrame()
	{
		return static_cast<uint32_t>(InterlockedIncrement(&g_renderFrame));
	}

	void LobbySlotTracker::Snapshot(DrawnLobbySlot (&outSlots)[Infra::GameOffsets::kLobbySlotCount]) const
	{
		AcquireSRWLockShared(&g_slotLock);
		memcpy(outSlots, g_slots, sizeof(g_slots));
		ReleaseSRWLockShared(&g_slotLock);
	}
}
