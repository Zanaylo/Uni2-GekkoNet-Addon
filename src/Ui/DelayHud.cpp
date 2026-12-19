#include "Ui/DelayHud.h"

#include "Core/Config.h"
#include "Domain/DelayHudModel.h"
#include "Infra/GameOffsets.h"
#include "Ui/PresenceBadge.h"

#include <Windows.h>

#include <cstdint>
#include <cstring>

namespace
{
	using GekkoAddon::Core::AddonHost;
	namespace Uni2 = GekkoAddon::Infra::GameOffsets;
	namespace Mbtl = GekkoAddon::Infra::MbtlOffsets;
	namespace Model = GekkoAddon::Domain::DelayHudModel;

	using DelayInputTickFn = void (__fastcall*)(void* padInput, void* edx);
	using DelayHudFormatFn = void (__fastcall*)(void* self, void* edx, char* outBuf);
	using MenuNavReadFn = void (__fastcall*)(void* nav, void* edx, int arg);
	using RematchBarDrawFn = void (__fastcall*)(void* barDesc, void* edx);
	using PlayMenuSeFn = void (__fastcall*)(void* soundMgr, void* edx, const char* bank, int seId, int flags);

	constexpr uint32_t kConfigRefreshMs = 500;
	constexpr size_t kHudBufferSize = 1024;
	constexpr size_t kRematchBufferSize = 512;
	constexpr uintptr_t kRematchRightTextOffset = 0x40;
	constexpr uintptr_t kPadDirOffset = 0x05;
	constexpr uintptr_t kPadL2Offset = 0x0f;
	constexpr uint8_t kDirDown = 2;
	constexpr uint8_t kDirLeft = 4;
	constexpr uint8_t kDirRight = 6;
	constexpr uint8_t kDirUp = 8;

	struct GameLayout
	{
		bool isUni2;
		uintptr_t fnDelayInputTick;
		uintptr_t fnDelayHudFormat;
		uintptr_t fnMenuNavRead;
		uintptr_t fnRematchBarDraw;
		uintptr_t fnPlayMenuSe;
		uintptr_t soundManager;
		uintptr_t padStateTable;
		size_t padStateStride;
		uintptr_t padStateL2Offset;
		uintptr_t netplayPadSlot;
		uintptr_t delayHudPrefixTable;
		uintptr_t delayHudSuffixTable;
		uintptr_t localizedStringTable;
		uintptr_t rematchDelayPrefixPtr;
		uintptr_t rematchDelaySuffixPtr;
		int menuTickSeId;
	};

	constexpr GameLayout kUni2Layout = {
		true,
		Uni2::kFnDelayInputTick,
		Uni2::kFnDelayHudFormat,
		Uni2::kFnMenuNavRead,
		Uni2::kFnRematchBarDraw,
		Uni2::kFnPlayMenuSe,
		Uni2::kSoundManager,
		Uni2::kPadStateTable,
		Uni2::kPadStateStride,
		Uni2::kPadStateL2Offset,
		Uni2::kNetplayPadSlot,
		Uni2::kDelayHudPrefixTable,
		Uni2::kDelayHudSuffixTable,
		Uni2::kLocalizedStringTable,
		Uni2::kRematchDelayPrefixPtr,
		Uni2::kRematchDelaySuffixPtr,
		Uni2::kMenuTickSeId
	};

	constexpr GameLayout kMbtlLayout = {
		false,
		Mbtl::kFnDelayInputTick,
		Mbtl::kFnDelayHudFormat,
		Mbtl::kFnMenuNavRead,
		Mbtl::kFnRematchBarDraw,
		Mbtl::kFnPlayMenuSe,
		Mbtl::kSoundManager,
		Mbtl::kPadStateTable,
		Mbtl::kPadStateStride,
		Mbtl::kPadStateL2Offset,
		Mbtl::kNetplayPadSlot,
		Mbtl::kDelayHudPrefixTable,
		Mbtl::kDelayHudSuffixTable,
		Mbtl::kLocalizedStringTable,
		Mbtl::kRematchDelayPrefixPtr,
		Mbtl::kRematchDelaySuffixPtr,
		Mbtl::kMenuTickSeId
	};

	const AddonHost* g_host = nullptr;
	const GameLayout* g_layout = nullptr;
	bool g_active = false;
	int g_delayIndex = 0;
	int g_runaheadIndex = 0;
	uint32_t g_lastConfigReadMs = 0;

	void* g_delayInputTarget = nullptr;
	DelayInputTickFn g_origDelayInput = nullptr;
	void* g_delayHudTarget = nullptr;
	DelayHudFormatFn g_origDelayHud = nullptr;
	void* g_menuNavTarget = nullptr;
	MenuNavReadFn g_origMenuNav = nullptr;
	void* g_rematchBarTarget = nullptr;
	RematchBarDrawFn g_origRematchBar = nullptr;
	PlayMenuSeFn g_fnPlayMenuSe = nullptr;
	void* g_soundManager = nullptr;

	bool MatchesPrologue(const AddonHost& host, uintptr_t addr, const uint8_t* expected, size_t size)
	{
		uint8_t actual[16] = {};
		if (addr == 0 || size > sizeof(actual))
			return false;

		return host.ReadMemory(actual, addr, size) && std::memcmp(actual, expected, size) == 0;
	}

	bool MatchesMenuNavPrologue(const AddonHost& host, uintptr_t addr, bool isUni2)
	{
		static constexpr uint8_t kHead[7] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x44, 0xA1 };
		static constexpr uint8_t kUni2Tail[9] = { 0x33, 0xC5, 0x89, 0x45, 0xFC, 0x53, 0x56, 0x8B, 0xF1 };
		static constexpr uint8_t kMbtlTail[10] = { 0x33, 0xC5, 0x89, 0x45, 0xFC, 0x53, 0x56, 0x57, 0x8B, 0xF9 };
		uint8_t bytes[21] = {};
		if (addr == 0 || !host.ReadMemory(bytes, addr, sizeof(bytes)))
			return false;

		if (std::memcmp(bytes, kHead, sizeof(kHead)) != 0)
			return false;

		return isUni2
			? std::memcmp(bytes + 11, kUni2Tail, sizeof(kUni2Tail)) == 0
			: std::memcmp(bytes + 11, kMbtlTail, sizeof(kMbtlTail)) == 0;
	}

	bool IsL2HeldNow(const AddonHost& host)
	{
		if (g_layout == nullptr)
			return false;

		const uintptr_t tableBase = host.RvaToAddress(g_layout->padStateTable);
		if (tableBase == 0)
			return false;

		const uint32_t padSlot = host.ReadDwordRva(g_layout->netplayPadSlot);
		const uint32_t checkSlots[2] = { 0, padSlot < 4 ? padSlot : 0 };
		for (uint32_t slot : checkSlots)
		{
			uint8_t state = 0;
			const uintptr_t addr = tableBase + static_cast<uintptr_t>(slot) * g_layout->padStateStride +
				g_layout->padStateL2Offset;
			if (host.ReadValue(addr, state) && (state & 1u) != 0)
				return true;
		}
		return false;
	}

	void RefreshConfig(const AddonHost& host)
	{
		char buf[32] = {};
		if (host.GetConfigString(GekkoAddon::Core::kConfigSection, GekkoAddon::Core::kKeyInputDelay, "Auto", buf,
			sizeof(buf)))
		{
			g_delayIndex = Model::DelayIndexFromSetting(buf);
		}
		if (host.GetConfigString(GekkoAddon::Core::kConfigSection, GekkoAddon::Core::kKeyRunahead, "Auto", buf,
			sizeof(buf)))
		{
			g_runaheadIndex = Model::RunaheadIndexFromSetting(buf);
		}
	}

	void PlayMenuTickSe()
	{
		if (g_fnPlayMenuSe != nullptr && g_soundManager != nullptr && g_layout != nullptr)
			g_fnPlayMenuSe(g_soundManager, nullptr, "normal_se", g_layout->menuTickSeId, 0);
	}

	const char* ReadLocalizedEntry(const AddonHost& host, uintptr_t indexTableRva, int32_t kind)
	{
		if (g_layout == nullptr || kind < 0 || kind > 0x60)
			return "";

		int32_t stringIndex = -1;
		const uintptr_t indexAddr = host.RvaToAddress(indexTableRva) + static_cast<uintptr_t>(kind) * sizeof(int32_t);
		if (!host.ReadValue(indexAddr, stringIndex) || stringIndex < 0)
			return "";

		uintptr_t textPtr = 0;
		const uintptr_t tableAddr = host.RvaToAddress(g_layout->localizedStringTable) +
			static_cast<uintptr_t>(stringIndex) * sizeof(uintptr_t);
		if (!host.ReadValue(tableAddr, textPtr) || textPtr == 0)
			return "";

		return reinterpret_cast<const char*>(textPtr);
	}

	void __fastcall HookedDelayInputTick(void* padInput, void* edx)
	{
		if (!g_active || g_host == nullptr || padInput == nullptr)
		{
			if (g_origDelayInput != nullptr)
				g_origDelayInput(padInput, edx);
			return;
		}

		const auto* const pad = static_cast<const uint8_t*>(padInput);
		if ((pad[kPadL2Offset] & 1u) == 0)
			return;

		const uint8_t dir = pad[kPadDirOffset];
		if (dir == kDirLeft || dir == kDirRight)
		{
			const int delta = dir == kDirLeft ? -1 : 1;
			const int next = Model::StepDelayIndex(g_delayIndex, delta);
			if (next != g_delayIndex)
			{
				g_delayIndex = next;
				g_host->SetConfigString(GekkoAddon::Core::kConfigSection, GekkoAddon::Core::kKeyInputDelay,
					Model::DelaySettingAt(next));
				PlayMenuTickSe();
			}
			return;
		}

		if (dir == kDirUp || dir == kDirDown)
		{
			const int delta = dir == kDirUp ? 1 : -1;
			const int next = Model::StepRunaheadIndex(g_runaheadIndex, delta);
			if (next != g_runaheadIndex)
			{
				g_runaheadIndex = next;
				g_host->SetConfigString(GekkoAddon::Core::kConfigSection, GekkoAddon::Core::kKeyRunahead,
					Model::RunaheadSettingAt(next));
				PlayMenuTickSe();
			}
		}
	}

	// Suppress menu cursor Up/Down on the rematch dialog while holding L2 to change Runahead.
	void __fastcall HookedMenuNavRead(void* nav, void* edx, int arg)
	{
		if (g_origMenuNav != nullptr)
			g_origMenuNav(nav, edx, arg);

		if (!g_active || g_host == nullptr || nav == nullptr || !IsL2HeldNow(*g_host))
			return;

		auto* const fields = static_cast<int32_t*>(nav);
		const int32_t dir = fields[3];
		if (dir == kDirUp || dir == kDirDown || dir == kDirLeft || dir == kDirRight)
			fields[3] = 0;
	}

	void __fastcall HookedDelayHudFormat(void* self, void* edx, char* outBuf)
	{
		if (g_origDelayHud != nullptr)
			g_origDelayHud(self, edx, outBuf);

		if (!g_active || g_host == nullptr || g_layout == nullptr || self == nullptr || outBuf == nullptr ||
			outBuf[0] == '\0')
		{
			return;
		}

		int32_t kind = -1;
		if (!g_host->ReadValue(reinterpret_cast<uintptr_t>(self) + 8, kind))
			return;

		const char* const prefix = ReadLocalizedEntry(*g_host, g_layout->delayHudPrefixTable, kind);
		const char* const suffix = ReadLocalizedEntry(*g_host, g_layout->delayHudSuffixTable, kind);
		if (prefix[0] == '\0' && suffix[0] == '\0')
			return;

		Model::FormatDelayBar(prefix, suffix, g_delayIndex, g_runaheadIndex, outBuf, kHudBufferSize);
	}

	void __fastcall HookedRematchBarDraw(void* barDesc, void* edx)
	{
		if (!g_active || g_host == nullptr || g_layout == nullptr || barDesc == nullptr)
		{
			if (g_origRematchBar != nullptr)
				g_origRematchBar(barDesc, edx);
			return;
		}

		auto* const rightSlot = reinterpret_cast<const char**>(
			reinterpret_cast<uintptr_t>(barDesc) + kRematchRightTextOffset);
		const char* const origRight = *rightSlot;
		if (origRight == nullptr || origRight[0] == '\0')
		{
			g_origRematchBar(barDesc, edx);
			return;
		}

		uintptr_t prefixPtr = 0;
		uintptr_t suffixPtr = 0;
		g_host->ReadValue(g_host->RvaToAddress(g_layout->rematchDelayPrefixPtr), prefixPtr);
		g_host->ReadValue(g_host->RvaToAddress(g_layout->rematchDelaySuffixPtr), suffixPtr);
		const char* const prefix = prefixPtr != 0 ? reinterpret_cast<const char*>(prefixPtr) : "";
		const char* const suffix = suffixPtr != 0 ? reinterpret_cast<const char*>(suffixPtr) : "";

		const size_t prefixLen = std::strlen(prefix);
		if (prefixLen == 0 || std::strncmp(origRight, prefix, prefixLen) != 0)
		{
			g_origRematchBar(barDesc, edx);
			return;
		}

		char formatted[kRematchBufferSize] = {};
		if (!Model::FormatRematchDelayBar(prefix, suffix, g_delayIndex, g_runaheadIndex, formatted, sizeof(formatted)))
		{
			g_origRematchBar(barDesc, edx);
			return;
		}

		*rightSlot = formatted;
		g_origRematchBar(barDesc, edx);
		*rightSlot = origRight;
	}

	const GameLayout* LayoutForGame(const char* gameId)
	{
		if (gameId == nullptr)
			return nullptr;
		if (std::strcmp(gameId, UNI2_GAME_ID_UNI2) == 0)
			return &kUni2Layout;
		if (std::strcmp(gameId, UNI2_GAME_ID_MBTL) == 0)
			return &kMbtlLayout;
		return nullptr;
	}
}

namespace GekkoAddon::Ui::DelayHud
{
	void Install(const Core::AddonHost& host)
	{
		Shutdown();
		g_host = &host;
		g_layout = LayoutForGame(host.GameId());
		if (g_layout == nullptr)
			return;

		RefreshConfig(host);

		static constexpr uint8_t kInputPrologue[] = {
			0xF6, 0x41, 0x0F, 0x01, 0x74, 0x56, 0x0F, 0xB6, 0x41, 0x05, 0x83, 0xE8, 0x04, 0x74, 0x0C
		};
		static constexpr uint8_t kUni2HudPrologue[] = {
			0x55, 0x8B, 0xEC, 0x56, 0x8B, 0x71, 0x08, 0x8D, 0x46, 0xF1, 0x83, 0xF8, 0x31, 0x77, 0x5A
		};
		static constexpr uint8_t kMbtlHudPrologue[] = {
			0x55, 0x8B, 0xEC, 0x56, 0x8B, 0x71, 0x08, 0x8D, 0x46, 0xF2, 0x83, 0xF8, 0x28, 0x77, 0x5A
		};
		static constexpr uint8_t kUni2RematchPrologue[] = {
			0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x2C, 0x53, 0x56, 0x57, 0x8B, 0xF9, 0x66, 0x0F, 0x6E, 0x47, 0x0C
		};
		static constexpr uint8_t kMbtlRematchPrologue[] = {
			0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x34, 0x53, 0x56, 0x8B, 0xF1, 0x57, 0x66, 0x0F, 0x6E, 0x46, 0x0C
		};
		static constexpr uint8_t kSePrologue[] = {
			0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x50, 0x53, 0x56, 0x57, 0xFF, 0x75, 0x08, 0x8B, 0xF9
		};

		const uintptr_t seAddr = host.RvaToAddress(g_layout->fnPlayMenuSe);
		const uintptr_t soundMgrAddr = host.RvaToAddress(g_layout->soundManager);
		if (MatchesPrologue(host, seAddr, kSePrologue, sizeof(kSePrologue)) && soundMgrAddr != 0)
		{
			g_fnPlayMenuSe = reinterpret_cast<PlayMenuSeFn>(seAddr);
			g_soundManager = reinterpret_cast<void*>(soundMgrAddr);
		}

		if (const uintptr_t addr = host.RvaToAddress(g_layout->fnDelayInputTick);
			MatchesPrologue(host, addr, kInputPrologue, sizeof(kInputPrologue)))
		{
			void* const target = reinterpret_cast<void*>(addr);
			if (host.CreateHook(target, reinterpret_cast<void*>(&HookedDelayInputTick),
				reinterpret_cast<void**>(&g_origDelayInput), "GekkoNet::DelayInputTick"))
			{
				g_delayInputTarget = target;
			}
		}

		const uint8_t* const hudPrologue = g_layout->isUni2 ? kUni2HudPrologue : kMbtlHudPrologue;
		const size_t hudPrologueSize = g_layout->isUni2 ? sizeof(kUni2HudPrologue) : sizeof(kMbtlHudPrologue);
		if (const uintptr_t addr = host.RvaToAddress(g_layout->fnDelayHudFormat);
			MatchesPrologue(host, addr, hudPrologue, hudPrologueSize))
		{
			void* const target = reinterpret_cast<void*>(addr);
			if (host.CreateHook(target, reinterpret_cast<void*>(&HookedDelayHudFormat),
				reinterpret_cast<void**>(&g_origDelayHud), "GekkoNet::DelayHudFormat"))
			{
				g_delayHudTarget = target;
			}
		}

		if (const uintptr_t addr = host.RvaToAddress(g_layout->fnMenuNavRead);
			MatchesMenuNavPrologue(host, addr, g_layout->isUni2))
		{
			void* const target = reinterpret_cast<void*>(addr);
			if (host.CreateHook(target, reinterpret_cast<void*>(&HookedMenuNavRead),
				reinterpret_cast<void**>(&g_origMenuNav), "GekkoNet::MenuNavRead"))
			{
				g_menuNavTarget = target;
			}
		}

		const uint8_t* const rematchPrologue = g_layout->isUni2 ? kUni2RematchPrologue : kMbtlRematchPrologue;
		const size_t rematchPrologueSize = g_layout->isUni2
			? sizeof(kUni2RematchPrologue)
			: sizeof(kMbtlRematchPrologue);
		if (const uintptr_t addr = host.RvaToAddress(g_layout->fnRematchBarDraw);
			MatchesPrologue(host, addr, rematchPrologue, rematchPrologueSize))
		{
			void* const target = reinterpret_cast<void*>(addr);
			if (host.CreateHook(target, reinterpret_cast<void*>(&HookedRematchBarDraw),
				reinterpret_cast<void**>(&g_origRematchBar), "GekkoNet::RematchBarDraw"))
			{
				g_rematchBarTarget = target;
			}
		}
	}

	void Shutdown()
	{
		if (g_host != nullptr)
		{
			g_host->SetHookEnabled(g_rematchBarTarget, false);
			g_host->SetHookEnabled(g_menuNavTarget, false);
			g_host->SetHookEnabled(g_delayHudTarget, false);
			g_host->SetHookEnabled(g_delayInputTarget, false);
		}

		g_rematchBarTarget = nullptr;
		g_origRematchBar = nullptr;
		g_menuNavTarget = nullptr;
		g_origMenuNav = nullptr;
		g_delayHudTarget = nullptr;
		g_origDelayHud = nullptr;
		g_delayInputTarget = nullptr;
		g_origDelayInput = nullptr;
		g_fnPlayMenuSe = nullptr;
		g_soundManager = nullptr;
		g_host = nullptr;
		g_layout = nullptr;
		g_active = false;
		g_lastConfigReadMs = 0;
	}

	void OnFrame(const Core::AddonHost& host, bool enabled, bool streamerMode)
	{
		if (g_layout == nullptr || !enabled || streamerMode)
		{
			g_active = false;
			return;
		}

		g_active = PresenceBadge::IsGekkoAvailableInContext(host);
		if (!g_active)
			return;

		const uint32_t nowMs = GetTickCount();
		if (g_lastConfigReadMs == 0 || nowMs - g_lastConfigReadMs >= kConfigRefreshMs)
		{
			g_lastConfigReadMs = nowMs;
			RefreshConfig(host);
		}
	}
}
