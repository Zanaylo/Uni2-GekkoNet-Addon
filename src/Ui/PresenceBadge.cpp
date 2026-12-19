#include "Ui/PresenceBadge.h"

#include "Core/Config.h"
#include "Infra/DualPathTransport.h"
#include "Infra/GameOffsets.h"
#include "Infra/GameProfile.h"
#include "Infra/SteamTransport.h"
#include "Session/SessionBackend.h"

#include <Windows.h>

#include <cstdio>
#include <cstring>

namespace
{
	using GekkoAddon::Core::AddonHost;
	namespace Uni2 = GekkoAddon::Infra::GameOffsets;
	namespace Mbtl = GekkoAddon::Infra::MbtlOffsets;

	using LobbySlotDrawFn = void (__fastcall*)(void*, void*, const int*, uintptr_t);
	using Uni2RoomSearchRowDrawFn = void (__fastcall*)(void*, void*, int, int, const void*);
	using MbtlRoomSearchCardDrawFn = void (__fastcall*)(void*, void*, int, const void*);
	using MatchmakingTickFn = void (__cdecl*)();

	constexpr uint8_t kPresencePing = 1;
	constexpr uint8_t kPresencePong = 2;
	constexpr uint32_t kPresenceReplyCooldownMs = 200;
	constexpr uint32_t kRankedProbeIntervalMs = 200;
	constexpr int kMaxRankedProbes = 10;
	constexpr int kMinProbesBeforeGgpoLabel = 3;
	constexpr uint32_t kLobbyScanIntervalMs = 500;
	constexpr uint32_t kLobbyPingIntervalMs = 2500;
	constexpr uint32_t kPeerPingStaleMs = 8000;
	constexpr uint32_t kMaxPlausibleRttMs = 2000;
	constexpr uint32_t kSearchCacheTtlMs = 1500;
	constexpr int kMaxPresencePacketsPerFrame = 16;
	constexpr int kReplyCacheSlots = 8;
	constexpr int kPeerPingSlots = 16;
	constexpr int kSearchCacheSlots = 32;
	constexpr int kMaxVisibleSearchRows = 6;
	constexpr size_t kMinPresencePacketBytes = 8;

	constexpr int kUni2LobbyAvatarCenterX = 100;
	constexpr int kUni2LobbyRowRightX = 368;
	constexpr int kUni2LobbyRowBaseIndex = 2;
	constexpr int kUni2LobbyRowHeight = 60;
	constexpr int kUni2LobbyFighterX[2] = { 835, 1082 };
	constexpr int kUni2LobbyFighterLabelY = 344;
	constexpr int kUni2LobbyFighterSoloY = 362;
	constexpr int kUni2LobbyFighterPingY = 366;
	constexpr int kUni2LobbyPanelHiddenSlideX = -350;

	constexpr int kMbtlLobbyAvatarCenterX = 932;
	constexpr int kMbtlLobbyRowRightX = 1252;
	constexpr int kMbtlLobbyRowBaseY = 96;
	constexpr int kMbtlLobbyRowHeight = 60;

	constexpr int kLobbyBadgeLayer = 0x235;
	constexpr int kLobbyFighterLayer = 0x235;

	constexpr uintptr_t kUni2RoomSearchSlideX = 0x210;
	constexpr int kUni2RoomSearchAvatarCenterX = 0x17e + 24;
	constexpr int kUni2RoomSearchRightX = 762;
	constexpr int kUni2RoomSearchRowHeight = 100;
	constexpr int kUni2RoomSearchBadgeLayer = 0x6A;

	constexpr uintptr_t kMbtlRoomSearchScrollTopOffset = 0x18;
	constexpr uintptr_t kMbtlRoomSearchSlideXOffset = 0xE0;
	constexpr uintptr_t kMbtlRoomSearchScrollYOffset = 0x11C;
	constexpr uintptr_t kMbtlRoomDataOwnerOffset = 0x28;
	constexpr int kMbtlRoomCardPlateXOffset = 0x8A;
	constexpr int kMbtlRoomCardPlateYBase = 0x34;
	constexpr int kMbtlRoomCardRowHeight = 0xAA;
	constexpr int kMbtlRoomCardBadgeRightOffset = 455;
	constexpr int kMbtlRoomCardBadgeYOffset = 14;
	constexpr int kMbtlRoomCardMinVisibleY = 24;
	constexpr int kMbtlRoomCardMaxVisibleY = 640;
	constexpr int kMbtlRoomSearchBadgeLayer = 0x6B;

	constexpr int kRankedBadgeX = 640;
	constexpr int kRankedBadgeY = 205;
	constexpr int kRankedBadgeLayer = 605;
	constexpr int kRankedBadgeScale = 95;

	constexpr uint32_t kGekkoColour = 0xFF4CF5A1;
	constexpr uint32_t kGgpoColour = 0xFFB8C0CC;
	constexpr uint32_t kPingGoodColour = 0xFF4CF5A1;
	constexpr uint32_t kPingMidColour = 0xFFFFE066;
	constexpr uint32_t kPingHighColour = 0xFFFF9E64;
	constexpr uint32_t kShadowColour = 0xF0000000;

	struct GameLayout
	{
		bool isUni2;
		const char* lobbyGekkoKey;
		uintptr_t fnLobbySlotDraw;
		uintptr_t fnRoomSearchDraw;
		uintptr_t fnRankedAcceptTick;
		uintptr_t patchPingLocationBias;
		uintptr_t sceneId;
		int32_t sceneBattle;
		int32_t sceneWinDemo;
		uintptr_t lobbySlotTable;
		size_t lobbySlotStride;
		uintptr_t lobbySlotStateOffset;
		uintptr_t lobbySlotSteamIdOffset;
		int lobbySlotCount;
		int32_t lobbySlotOccupied;
		uintptr_t lobbySlotSlideX;
		uintptr_t sessionManagerLobbyId;
		uintptr_t sessionManagerLobbyCount;
		uintptr_t matchKind;
		int32_t matchKindRank;
		uintptr_t matchmakingState;
		uintptr_t matchmakingSubState;
		uintptr_t matchmakingPeerSteamId;
		int32_t matchmakingStateMatched;
		int32_t matchmakingSubProfileStart;
		int32_t matchmakingSubAccept;
		int32_t matchmakingSubProfileEnd;
	};

	constexpr GameLayout kUni2Layout = {
		true,
		"uni2_gekkonet",
		Uni2::kFnLobbySlotDraw,
		Uni2::kFnRoomSearchRowDraw,
		Uni2::kFnRankedAcceptTick,
		Uni2::kPatchPingLocationBias,
		Uni2::kSceneId,
		Uni2::kSceneBattle,
		Uni2::kSceneWinDemo,
		Uni2::kLobbySlotTable,
		Uni2::kLobbySlotStride,
		Uni2::kLobbySlotStateOffset,
		Uni2::kLobbySlotSteamIdOffset,
		Uni2::kLobbySlotCount,
		Uni2::kLobbySlotOccupied,
		Uni2::kLobbySlotSlideX,
		Uni2::kSessionManagerLobbyId,
		Uni2::kSessionManagerLobbyCount,
		Uni2::kMatchKind,
		Uni2::kMatchKindRank,
		Uni2::kMatchmakingState,
		Uni2::kMatchmakingSubState,
		Uni2::kMatchmakingPeerSteamId,
		Uni2::kMatchmakingStateMatched,
		Uni2::kMatchmakingSubProfileStart,
		Uni2::kMatchmakingSubAccept,
		Uni2::kMatchmakingSubProfileEnd
	};

	constexpr GameLayout kMbtlLayout = {
		false,
		"mbtl_gekkonet",
		Mbtl::kFnLobbySlotDraw,
		Mbtl::kFnRoomSearchCardDraw,
		Mbtl::kFnRankedAcceptTick,
		0,
		Mbtl::kSceneId,
		Mbtl::kSceneBattle,
		Mbtl::kSceneWinDemo,
		Mbtl::kLobbySlotTable,
		Mbtl::kLobbySlotStride,
		Mbtl::kLobbySlotStateOffset,
		Mbtl::kLobbySlotSteamIdOffset,
		Mbtl::kLobbySlotCount,
		Mbtl::kLobbySlotOccupied,
		0,
		0,
		Mbtl::kSessionManagerLobbyCount,
		Mbtl::kMatchKind,
		Mbtl::kMatchKindRank,
		Mbtl::kMatchmakingState,
		Mbtl::kMatchmakingSubState,
		Mbtl::kMatchmakingPeerSteamId,
		Mbtl::kMatchmakingStateMatched,
		Mbtl::kMatchmakingSubProfileStart,
		Mbtl::kMatchmakingSubAccept,
		Mbtl::kMatchmakingSubProfileEnd
	};

#pragma pack(push, 1)
	struct PresencePacket
	{
		uint32_t magic;
		uint8_t kind;
		uint8_t version;
		uint16_t reserved;
		uint32_t stamp;
	};
#pragma pack(pop)

	struct ReplyStamp
	{
		uint64_t steamId = 0;
		uint32_t sentMs = 0;
	};

	struct PeerPing
	{
		uint64_t steamId = 0;
		int rttMs = -1;
		uint32_t measuredMs = 0;
		uint32_t lastSentMs = 0;
	};

	struct SearchEntry
	{
		uint64_t ownerSteamId = 0;
		bool hasGekko = false;
		uint32_t refreshedMs = 0;
	};

	const AddonHost* g_host = nullptr;
	const GameLayout* g_layout = nullptr;
	bool g_showUi = true;
	uintptr_t g_pingBiasPatchAddr = 0;
	bool g_pingBiasPatched = false;

	void* g_slotDrawTarget = nullptr;
	LobbySlotDrawFn g_origSlotDraw = nullptr;
	void* g_roomRowDrawTarget = nullptr;
	Uni2RoomSearchRowDrawFn g_origUni2RoomRowDraw = nullptr;
	MbtlRoomSearchCardDrawFn g_origMbtlRoomCardDraw = nullptr;
	void* g_matchmakingTickTarget = nullptr;
	MatchmakingTickFn g_origMatchmakingTick = nullptr;

	ReplyStamp g_replyCache[kReplyCacheSlots] = {};
	int g_replyCursor = 0;

	PeerPing g_peerPings[kPeerPingSlots] = {};
	int g_peerPingCursor = 0;
	uint32_t g_lastLobbyScanMs = 0;

	SearchEntry g_searchCache[kSearchCacheSlots] = {};
	int g_searchCursor = 0;

	uint64_t g_rankedPeer = 0;
	bool g_rankedHasGekko = false;
	bool g_showRankedAccept = false;
	int g_rankedProbesSent = 0;
	uint32_t g_rankedLastProbeMs = 0;

	void DrawOutlined(const AddonHost& host, int align, int x, int y, const char* text, uint32_t colour, int layer,
		int scale)
	{
		static constexpr int kOffsets[][2] = {
			{ -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 }, { 1, 1 }
		};

		// HostDrawGameText returns false when Streamer Mode is active, suppressing all badge draws automatically.
		if (!host.DrawGameText(align, x + kOffsets[0][0], y + kOffsets[0][1], text, kShadowColour, layer - 1, scale))
			return;

		for (size_t i = 1; i < sizeof(kOffsets) / sizeof(kOffsets[0]); ++i)
		{
			host.DrawGameText(align, x + kOffsets[i][0], y + kOffsets[i][1], text, kShadowColour, layer - 1, scale);
		}

		host.DrawGameText(align, x, y, text, colour, layer, scale);
	}

	uint32_t PingColour(int rttMs, bool hasGekko)
	{
		if (!hasGekko)
			return kGgpoColour;
		if (rttMs < 90)
			return kPingGoodColour;
		if (rttMs <= 160)
			return kPingMidColour;
		return kPingHighColour;
	}

	uint64_t ReadLobbyId(const AddonHost& host)
	{
		uint64_t lobbyId = host.GetLobbyId();
		if (lobbyId == 0 && g_layout != nullptr && g_layout->sessionManagerLobbyId != 0)
			host.ReadValue(host.RvaToAddress(g_layout->sessionManagerLobbyId), lobbyId);
		return lobbyId;
	}

	PeerPing* FindOrAllocPeerPing(uint64_t steamId)
	{
		for (PeerPing& entry : g_peerPings)
		{
			if (entry.steamId == steamId)
				return &entry;
		}

		PeerPing& slot = g_peerPings[g_peerPingCursor];
		g_peerPingCursor = (g_peerPingCursor + 1) % kPeerPingSlots;
		slot = {};
		slot.steamId = steamId;
		return &slot;
	}

	int ReadCachedPeerPingMs(uint64_t steamId, uint32_t nowMs)
	{
		for (const PeerPing& entry : g_peerPings)
		{
			if (entry.steamId != steamId)
				continue;

			if (entry.rttMs > 0 && nowMs - entry.measuredMs <= kPeerPingStaleMs)
				return entry.rttMs;
			return -1;
		}
		return -1;
	}

	bool MemberHasGekko(const AddonHost& host, uint64_t steamId)
	{
		const Uni2AddonHost* const raw = host.Raw();
		if (raw == nullptr || raw->getLobbyMemberData == nullptr || g_layout == nullptr)
			return false;

		char buf[8] = {};
		return raw->getLobbyMemberData(steamId, g_layout->lobbyGekkoKey, buf, sizeof(buf)) &&
			buf[0] == '1' && buf[1] == '\0';
	}

	uint64_t ResolveSlotSteamId(const AddonHost& host, int slot)
	{
		if (g_layout == nullptr)
			return 0;

		const uintptr_t table = host.RvaToAddress(g_layout->lobbySlotTable);
		if (table == 0)
			return 0;

		for (int i = 0; i < g_layout->lobbySlotCount; ++i)
		{
			const uintptr_t entry = table + static_cast<uintptr_t>(i) * g_layout->lobbySlotStride;
			int32_t entrySlot = -1;
			int32_t state = 0;
			if (!host.ReadValue(entry, entrySlot) || !host.ReadValue(entry + g_layout->lobbySlotStateOffset, state))
				continue;

			if (entrySlot == slot && state == g_layout->lobbySlotOccupied)
			{
				uint64_t steamId = 0;
				return host.ReadValue(entry + g_layout->lobbySlotSteamIdOffset, steamId) ? steamId : 0;
			}
		}

		return 0;
	}

	uint64_t ResolveUni2SearchRowOwner(const AddonHost& host, const void* row)
	{
		if (row == nullptr)
			return 0;

		uint32_t searchIdx = 0;
		if (!host.ReadValue(reinterpret_cast<uintptr_t>(row), searchIdx))
			return 0;

		uint32_t mgr = 0;
		if (!host.ReadValue(host.RvaToAddress(Uni2::kRoomSearchManagerPtr), mgr) || mgr == 0)
			return 0;

		uint32_t count = 0;
		uint32_t indices = 0;
		uint32_t cap = 0;
		uint32_t arr = 0;
		if (!host.ReadValue(mgr + 0x34, count) || searchIdx >= count ||
			!host.ReadValue(mgr + 0x38, indices) || indices == 0 ||
			!host.ReadValue(mgr + 0x2c, cap) ||
			!host.ReadValue(mgr + 0x30, arr) || arr == 0)
		{
			return 0;
		}

		uint32_t mapped = 0;
		if (!host.ReadValue(indices + searchIdx * 4, mapped) || mapped >= cap)
			return 0;

		uint32_t ownerObj = 0;
		if (!host.ReadValue(arr + mapped * 0x5c + 0x2c, ownerObj) || ownerObj == 0)
			return 0;

		uint64_t ownerId = 0;
		return host.ReadValue(ownerObj + 0x08, ownerId) ? ownerId : 0;
	}

	bool CachedSearchOwnerHasGekko(const AddonHost& host, uint64_t ownerSteamId, uint32_t nowMs)
	{
		if (ownerSteamId == 0 || g_layout == nullptr)
			return false;

		for (SearchEntry& entry : g_searchCache)
		{
			if (entry.ownerSteamId != ownerSteamId)
				continue;

			if (nowMs - entry.refreshedMs < kSearchCacheTtlMs)
				return entry.hasGekko;

			const int lobbyCount = static_cast<int>(host.ReadDwordRva(g_layout->sessionManagerLobbyCount));
			entry.hasGekko = GekkoAddon::Infra::SteamTransport::Instance().SearchLobbyOwnerHasGekko(
				ownerSteamId, lobbyCount);
			entry.refreshedMs = nowMs;
			return entry.hasGekko;
		}

		const int lobbyCount = static_cast<int>(host.ReadDwordRva(g_layout->sessionManagerLobbyCount));
		const bool hasGekko = GekkoAddon::Infra::SteamTransport::Instance().SearchLobbyOwnerHasGekko(
			ownerSteamId, lobbyCount);
		g_searchCache[g_searchCursor] = { ownerSteamId, hasGekko, nowMs };
		g_searchCursor = (g_searchCursor + 1) % kSearchCacheSlots;
		return hasGekko;
	}

	void DrawLobbySlotBadge(const AddonHost& host, int slot, int slideX)
	{
		if (!g_showUi || g_layout == nullptr || host.IsInMatch() || ReadLobbyId(host) == 0)
			return;

		const uint64_t steamId = ResolveSlotSteamId(host, slot);
		if (steamId == 0)
			return;

		const bool isLocal = steamId == host.GetLocalSteamId();
		const bool hasGekko = isLocal || MemberHasGekko(host, steamId);
		const int realPing = isLocal ? -1 : ReadCachedPeerPingMs(steamId, GetTickCount());
		if (!hasGekko && realPing <= 0)
			return;

		char pingText[16] = {};
		if (realPing > 0)
			sprintf_s(pingText, "%dms", realPing);

		if (g_layout->isUni2)
		{
			const int avatarX = slideX + kUni2LobbyAvatarCenterX;
			const int rightX = slideX + kUni2LobbyRowRightX;
			const int rowY = (slot + kUni2LobbyRowBaseIndex) * kUni2LobbyRowHeight;

			if (slideX > kUni2LobbyPanelHiddenSlideX)
			{
				if (hasGekko)
				{
					DrawOutlined(host, UNI2_TEXT_CENTRE, avatarX, rowY - 8, "GK", kGekkoColour, kLobbyBadgeLayer, 75);
					DrawOutlined(host, UNI2_TEXT_RIGHT, rightX, realPing > 0 ? rowY + 6 : rowY + 14, "GEKKO",
						kGekkoColour, kLobbyBadgeLayer, 70);
				}

				if (realPing > 0)
				{
					DrawOutlined(host, UNI2_TEXT_RIGHT, rightX, hasGekko ? rowY + 28 : rowY + 16, pingText,
						PingColour(realPing, hasGekko), kLobbyBadgeLayer, 65);
				}
			}

			if (slot == 0 || slot == 1)
			{
				if (hasGekko)
				{
					DrawOutlined(host, UNI2_TEXT_CENTRE, kUni2LobbyFighterX[slot],
						realPing > 0 ? kUni2LobbyFighterLabelY : kUni2LobbyFighterSoloY, "GEKKONET", kGekkoColour,
						kLobbyFighterLayer, 78);
				}

				if (realPing > 0)
				{
					DrawOutlined(host, UNI2_TEXT_CENTRE, kUni2LobbyFighterX[slot], kUni2LobbyFighterPingY, pingText,
						PingColour(realPing, hasGekko), kLobbyFighterLayer, 72);
				}
			}
			return;
		}

		const int rowY = kMbtlLobbyRowBaseY + slot * kMbtlLobbyRowHeight;
		if (hasGekko)
		{
			DrawOutlined(host, UNI2_TEXT_CENTRE, kMbtlLobbyAvatarCenterX, rowY - 4, "GK", kGekkoColour,
				kLobbyBadgeLayer, 70);
			DrawOutlined(host, UNI2_TEXT_RIGHT, kMbtlLobbyRowRightX, realPing > 0 ? rowY + 6 : rowY + 16, "GEKKO",
				kGekkoColour, kLobbyBadgeLayer, 70);
		}

		if (realPing > 0)
		{
			DrawOutlined(host, UNI2_TEXT_RIGHT, kMbtlLobbyRowRightX, hasGekko ? rowY + 28 : rowY + 16, pingText,
				PingColour(realPing, hasGekko), kLobbyBadgeLayer, 65);
		}
	}

	void DrawRankedAcceptBadge(const AddonHost& host)
	{
		if (!g_showUi || !g_showRankedAccept)
			return;

		if (g_rankedHasGekko)
		{
			DrawOutlined(host, UNI2_TEXT_CENTRE, kRankedBadgeX, kRankedBadgeY, "GEKKONET", kGekkoColour,
				kRankedBadgeLayer, kRankedBadgeScale);
		}
		else if (g_rankedProbesSent >= kMinProbesBeforeGgpoLabel)
		{
			DrawOutlined(host, UNI2_TEXT_CENTRE, kRankedBadgeX, kRankedBadgeY, "GGPO", kGgpoColour,
				kRankedBadgeLayer, kRankedBadgeScale);
		}
	}

	void __fastcall HookedLobbySlotDraw(void* self, void* edx, const int* slotInfo, uintptr_t arg2)
	{
		if (g_origSlotDraw != nullptr)
			g_origSlotDraw(self, edx, slotInfo, arg2);

		if (g_host == nullptr || g_layout == nullptr || self == nullptr || slotInfo == nullptr)
			return;

		int32_t slot = -1;
		if (!g_host->ReadValue(reinterpret_cast<uintptr_t>(slotInfo), slot) ||
			slot < 0 || slot >= g_layout->lobbySlotCount)
		{
			return;
		}

		float slideX = 0.0f;
		if (g_layout->lobbySlotSlideX != 0)
			g_host->ReadValue(reinterpret_cast<uintptr_t>(self) + g_layout->lobbySlotSlideX, slideX);
		DrawLobbySlotBadge(*g_host, slot, static_cast<int>(slideX));
	}

	void __fastcall HookedUni2RoomSearchRowDraw(void* self, void* edx, int visualIdx, int dataIdx, const void* row)
	{
		if (g_origUni2RoomRowDraw != nullptr)
			g_origUni2RoomRowDraw(self, edx, visualIdx, dataIdx, row);

		if (g_host == nullptr || !g_showUi || self == nullptr || row == nullptr ||
			visualIdx < 0 || visualIdx >= kMaxVisibleSearchRows)
		{
			return;
		}

		const uint64_t ownerId = ResolveUni2SearchRowOwner(*g_host, row);
		if (ownerId == 0 || !CachedSearchOwnerHasGekko(*g_host, ownerId, GetTickCount()))
			return;

		float slideX = 0.0f;
		g_host->ReadValue(reinterpret_cast<uintptr_t>(self) + kUni2RoomSearchSlideX, slideX);
		const int baseY = visualIdx * kUni2RoomSearchRowHeight;
		DrawOutlined(*g_host, UNI2_TEXT_CENTRE, static_cast<int>(slideX) + kUni2RoomSearchAvatarCenterX, baseY + 94,
			"GK", kGekkoColour, kUni2RoomSearchBadgeLayer, 78);
		DrawOutlined(*g_host, UNI2_TEXT_RIGHT, static_cast<int>(slideX) + kUni2RoomSearchRightX, baseY + 114,
			"GEKKONET", kGekkoColour, kUni2RoomSearchBadgeLayer, 78);
	}

	void __fastcall HookedMbtlRoomSearchCardDraw(void* self, void* edx, int roomIndex, const void* roomData)
	{
		if (g_origMbtlRoomCardDraw != nullptr)
			g_origMbtlRoomCardDraw(self, edx, roomIndex, roomData);

		if (g_host == nullptr || !g_showUi || self == nullptr || roomData == nullptr || roomIndex < 0)
			return;

		int32_t scrollTop = 0;
		if (g_host->ReadValue(reinterpret_cast<uintptr_t>(self) + kMbtlRoomSearchScrollTopOffset, scrollTop) &&
			(roomIndex < scrollTop - 1 || roomIndex >= scrollTop + 5))
		{
			return;
		}

		uint64_t ownerId = 0;
		if (!g_host->ReadValue(reinterpret_cast<uintptr_t>(roomData) + kMbtlRoomDataOwnerOffset, ownerId) ||
			ownerId == 0 || !CachedSearchOwnerHasGekko(*g_host, ownerId, GetTickCount()))
		{
			return;
		}

		float slideX = 0.0f;
		float scrollY = 0.0f;
		g_host->ReadValue(reinterpret_cast<uintptr_t>(self) + kMbtlRoomSearchSlideXOffset, slideX);
		g_host->ReadValue(reinterpret_cast<uintptr_t>(self) + kMbtlRoomSearchScrollYOffset, scrollY);

		const int plateX = static_cast<int>(slideX) + kMbtlRoomCardPlateXOffset;
		const int plateY = roomIndex * kMbtlRoomCardRowHeight + kMbtlRoomCardPlateYBase + static_cast<int>(scrollY);
		if (plateY < kMbtlRoomCardMinVisibleY || plateY > kMbtlRoomCardMaxVisibleY)
			return;

		DrawOutlined(*g_host, UNI2_TEXT_RIGHT, plateX + kMbtlRoomCardBadgeRightOffset,
			plateY + kMbtlRoomCardBadgeYOffset, "GEKKONET", kGekkoColour, kMbtlRoomSearchBadgeLayer, 78);
	}

	void __cdecl HookedMatchmakingFrameTick()
	{
		if (g_origMatchmakingTick != nullptr)
			g_origMatchmakingTick();

		if (g_host != nullptr)
			DrawRankedAcceptBadge(*g_host);
	}

	bool CanReplyTo(uint64_t steamId, uint32_t nowMs)
	{
		for (ReplyStamp& entry : g_replyCache)
		{
			if (entry.steamId != steamId)
				continue;

			if (nowMs - entry.sentMs < kPresenceReplyCooldownMs)
				return false;

			entry.sentMs = nowMs;
			return true;
		}

		g_replyCache[g_replyCursor] = { steamId, nowMs };
		g_replyCursor = (g_replyCursor + 1) % kReplyCacheSlots;
		return true;
	}

	uint32_t FrameDwellMs(int64_t nowUs, int64_t recvUs)
	{
		if (nowUs <= 0 || recvUs <= 0 || nowUs <= recvUs)
			return 0;

		const int64_t deltaUs = nowUs - recvUs;
		const int64_t clampedUs = deltaUs > 50000 ? 50000 : deltaUs;
		return static_cast<uint32_t>(clampedUs / 1000);
	}

	void SendPresence(uint64_t targetSteamId, uint8_t kind, uint32_t stamp)
	{
		PresencePacket pkt = {};
		pkt.magic = GekkoAddon::Core::kWireMagic;
		pkt.kind = kind;
		pkt.version = static_cast<uint8_t>(GekkoAddon::Core::kProtocolVersion);
		pkt.stamp = stamp;
		GekkoAddon::Infra::DualPathTransport::Instance().SendPresence(
			targetSteamId, &pkt, static_cast<int>(sizeof(pkt)));
	}

	void ResetRankedProbe()
	{
		g_rankedPeer = 0;
		g_rankedHasGekko = false;
		g_showRankedAccept = false;
		g_rankedProbesSent = 0;
		g_rankedLastProbeMs = 0;
	}

	void PumpPresenceChannel(uint32_t nowMs)
	{
		GekkoAddon::Infra::DualPathTransport& transport = GekkoAddon::Infra::DualPathTransport::Instance();
		if (!transport.Initialize())
			return;

		const int64_t nowUs = transport.NowUs();
		uint8_t buf[32] = {};
		uint32_t size = 0;
		uint64_t sender = 0;
		int64_t recvUs = 0;

		for (int i = 0; i < kMaxPresencePacketsPerFrame; ++i)
		{
			if (!transport.ReceivePresence(buf, sizeof(buf), size, sender, recvUs))
				break;

			if (size < kMinPresencePacketBytes || sender == 0)
				continue;

			PresencePacket pkt = {};
			const size_t copyBytes = size < sizeof(pkt) ? size : sizeof(pkt);
			memcpy(&pkt, buf, copyBytes);
			if (pkt.magic != GekkoAddon::Core::kWireMagic ||
				pkt.version != static_cast<uint8_t>(GekkoAddon::Core::kProtocolVersion))
			{
				continue;
			}

			if (pkt.kind == kPresencePing && CanReplyTo(sender, nowMs))
			{
				const uint32_t echoStamp = size >= sizeof(pkt) && pkt.stamp != 0
					? pkt.stamp + FrameDwellMs(nowUs, recvUs)
					: 0;
				SendPresence(sender, kPresencePong, echoStamp);
			}
			else if (pkt.kind == kPresencePong)
			{
				if (sender == g_rankedPeer)
					g_rankedHasGekko = true;

				const int sdrPing = transport.QueryPeerPingMs(sender);
				if (sdrPing > 0 && static_cast<uint32_t>(sdrPing) <= kMaxPlausibleRttMs)
				{
					PeerPing* const entry = FindOrAllocPeerPing(sender);
					entry->rttMs = sdrPing;
					entry->measuredMs = nowMs;
				}
				else if (size >= sizeof(pkt) && pkt.stamp != 0 && nowMs >= pkt.stamp)
				{
					const uint32_t rawRtt = nowMs - pkt.stamp;
					if (rawRtt <= kMaxPlausibleRttMs)
					{
						const uint32_t dwell = FrameDwellMs(nowUs, recvUs);
						const uint32_t rtt = rawRtt > dwell ? (rawRtt - dwell) : 1;
						PeerPing* const entry = FindOrAllocPeerPing(sender);
						entry->rttMs = static_cast<int>(rtt);
						entry->measuredMs = nowMs;
					}
				}
			}
		}
	}

	void RefreshLobbyPings(const AddonHost& host, uint32_t nowMs)
	{
		if (g_layout == nullptr || host.IsInMatch() || ReadLobbyId(host) == 0)
			return;

		if (g_lastLobbyScanMs != 0 && nowMs - g_lastLobbyScanMs < kLobbyScanIntervalMs)
			return;

		g_lastLobbyScanMs = nowMs;
		const uint64_t localId = host.GetLocalSteamId();
		bool sentOneProbe = false;

		for (int slot = 0; slot < g_layout->lobbySlotCount; ++slot)
		{
			const uint64_t steamId = ResolveSlotSteamId(host, slot);
			if (steamId == 0 || steamId == localId)
				continue;

			const int sdrPing = GekkoAddon::Infra::DualPathTransport::Instance().QueryPeerPingMs(steamId);
			if (sdrPing > 0 && static_cast<uint32_t>(sdrPing) <= kMaxPlausibleRttMs)
			{
				PeerPing* const entry = FindOrAllocPeerPing(steamId);
				entry->rttMs = sdrPing;
				entry->measuredMs = nowMs;
				continue;
			}

			if (sentOneProbe || !MemberHasGekko(host, steamId))
				continue;

			PeerPing* const entry = FindOrAllocPeerPing(steamId);
			if (entry->lastSentMs == 0 || nowMs - entry->lastSentMs >= kLobbyPingIntervalMs)
			{
				SendPresence(steamId, kPresencePing, nowMs);
				entry->lastSentMs = nowMs;
				sentOneProbe = true;
			}
		}
	}

	void UpdateRankedProbe(const AddonHost& host, uint32_t nowMs)
	{
		if (g_layout == nullptr)
			return;

		const int32_t matchKind = static_cast<int32_t>(host.ReadDwordRva(g_layout->matchKind));
		const int32_t outerState = static_cast<int32_t>(host.ReadDwordRva(g_layout->matchmakingState));
		const int32_t subState = static_cast<int32_t>(host.ReadDwordRva(g_layout->matchmakingSubState));

		if (matchKind != g_layout->matchKindRank || outerState != g_layout->matchmakingStateMatched ||
			subState < g_layout->matchmakingSubProfileStart || subState > g_layout->matchmakingSubProfileEnd)
		{
			ResetRankedProbe();
			return;
		}

		uint64_t peer = 0;
		const uintptr_t peerAddr = host.RvaToAddress(g_layout->matchmakingPeerSteamId);
		if (peerAddr == 0 || !host.ReadValue(peerAddr, peer) || peer == 0 || peer == host.GetLocalSteamId())
		{
			ResetRankedProbe();
			return;
		}

		if (peer != g_rankedPeer)
		{
			g_rankedPeer = peer;
			g_rankedHasGekko = false;
			g_rankedProbesSent = 0;
			g_rankedLastProbeMs = 0;
		}

		g_showRankedAccept = (subState == g_layout->matchmakingSubAccept);

		if (!g_rankedHasGekko && g_rankedProbesSent < kMaxRankedProbes &&
			(g_rankedLastProbeMs == 0 || nowMs - g_rankedLastProbeMs >= kRankedProbeIntervalMs))
		{
			SendPresence(g_rankedPeer, kPresencePing, nowMs);
			++g_rankedProbesSent;
			g_rankedLastProbeMs = nowMs;
		}
	}

	bool MatchesPrologue(const AddonHost& host, uintptr_t addr, const uint8_t* expected, size_t size)
	{
		uint8_t actual[16] = {};
		if (addr == 0 || size > sizeof(actual))
			return false;

		return host.ReadMemory(actual, addr, size) && memcmp(actual, expected, size) == 0;
	}

	// UNI2 subtracts 28 ms (-0x1c) from Steam's EstimatePingTimeFromLocalHost in room search and lobby rows.
	bool MatchesPingBiasSite(const AddonHost& host, uintptr_t addr)
	{
		static constexpr uint8_t kPrefix[] = { 0x8D, 0x41 };
		static constexpr uint8_t kSuffix[] = { 0xB9, 0x01, 0x00, 0x00, 0x00, 0x3B, 0xC1, 0x0F, 0x4F, 0xC8 };
		uint8_t actual[13] = {};
		if (!host.ReadMemory(actual, addr, sizeof(actual)))
			return false;

		return memcmp(actual, kPrefix, sizeof(kPrefix)) == 0 &&
			(actual[2] == 0xE4 || actual[2] == 0x00) &&
			memcmp(actual + 3, kSuffix, sizeof(kSuffix)) == 0;
	}

	void SetPingBiasRemoved(bool remove)
	{
		if (g_pingBiasPatchAddr == 0 || g_pingBiasPatched == remove)
			return;

		DWORD oldProtect = 0;
		void* const target = reinterpret_cast<void*>(g_pingBiasPatchAddr);
		if (!VirtualProtect(target, 1, PAGE_EXECUTE_READWRITE, &oldProtect))
			return;

		*reinterpret_cast<uint8_t*>(target) = remove ? 0x00u : 0xE4u;
		DWORD ignored = 0;
		VirtualProtect(target, 1, oldProtect, &ignored);
		FlushInstructionCache(GetCurrentProcess(), target, 1);
		g_pingBiasPatched = remove;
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

namespace GekkoAddon::Ui::PresenceBadge
{
	void Install(const Core::AddonHost& host)
	{
		g_host = &host;
		g_layout = LayoutForGame(host.GameId());
		memset(g_peerPings, 0, sizeof(g_peerPings));
		memset(g_searchCache, 0, sizeof(g_searchCache));
		ResetRankedProbe();

		if (g_layout == nullptr)
			return;

		static constexpr uint8_t kMbtlLobbySlotPrologue[] = { 0x55, 0x8B, 0xEC, 0x6A, 0xFF, 0x68 };
		static constexpr uint8_t kRoomSearchPrologue[] = { 0x53, 0x8B, 0xDC, 0x83, 0xEC, 0x08, 0x83, 0xE4, 0xF8 };
		static constexpr uint8_t kRankedAcceptPrologue[] = {
			0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x54, 0x01, 0x00, 0x00, 0xA1
		};

		const uintptr_t slotAddr = g_layout->isUni2
			? host.SignatureAddress(g_layout->fnLobbySlotDraw)
			: host.RvaToAddress(g_layout->fnLobbySlotDraw);
		if (slotAddr != 0 &&
			(g_layout->isUni2 || MatchesPrologue(host, slotAddr, kMbtlLobbySlotPrologue, sizeof(kMbtlLobbySlotPrologue))))
		{
			g_slotDrawTarget = reinterpret_cast<void*>(slotAddr);
			if (!host.CreateHook(g_slotDrawTarget, reinterpret_cast<void*>(&HookedLobbySlotDraw),
				reinterpret_cast<void**>(&g_origSlotDraw), "GekkoNet::LobbySlotDraw"))
			{
				g_slotDrawTarget = nullptr;
				g_origSlotDraw = nullptr;
			}
		}

		if (const uintptr_t addr = host.RvaToAddress(g_layout->fnRoomSearchDraw);
			MatchesPrologue(host, addr, kRoomSearchPrologue, sizeof(kRoomSearchPrologue)))
		{
			g_roomRowDrawTarget = reinterpret_cast<void*>(addr);
			void* const detour = g_layout->isUni2
				? reinterpret_cast<void*>(&HookedUni2RoomSearchRowDraw)
				: reinterpret_cast<void*>(&HookedMbtlRoomSearchCardDraw);
			void** const origOut = g_layout->isUni2
				? reinterpret_cast<void**>(&g_origUni2RoomRowDraw)
				: reinterpret_cast<void**>(&g_origMbtlRoomCardDraw);
			if (!host.CreateHook(g_roomRowDrawTarget, detour, origOut, "GekkoNet::RoomSearchRowDraw"))
			{
				g_roomRowDrawTarget = nullptr;
				g_origUni2RoomRowDraw = nullptr;
				g_origMbtlRoomCardDraw = nullptr;
			}
		}

		if (const uintptr_t addr = host.RvaToAddress(g_layout->fnRankedAcceptTick);
			MatchesPrologue(host, addr, kRankedAcceptPrologue, sizeof(kRankedAcceptPrologue)))
		{
			g_matchmakingTickTarget = reinterpret_cast<void*>(addr);
			if (!host.CreateHook(g_matchmakingTickTarget, reinterpret_cast<void*>(&HookedMatchmakingFrameTick),
				reinterpret_cast<void**>(&g_origMatchmakingTick), "GekkoNet::RankedAcceptTick"))
			{
				g_matchmakingTickTarget = nullptr;
				g_origMatchmakingTick = nullptr;
			}
		}

		if (g_layout->patchPingLocationBias != 0)
		{
			if (const uintptr_t addr = host.RvaToAddress(g_layout->patchPingLocationBias);
				addr != 0 && MatchesPingBiasSite(host, addr))
			{
				g_pingBiasPatchAddr = addr + 2;
				uint8_t currentImm = 0xE4;
				host.ReadValue(g_pingBiasPatchAddr, currentImm);
				g_pingBiasPatched = (currentImm == 0x00);
				const bool enabled = host.GetConfigInt(Core::kConfigSection, Core::kKeyEnabled, 1) != 0;
				SetPingBiasRemoved(enabled && !host.IsStreamerMode());
			}
		}
	}

	void Shutdown()
	{
		SetPingBiasRemoved(false);
		g_pingBiasPatchAddr = 0;

		if (g_host != nullptr)
		{
			if (g_slotDrawTarget != nullptr)
				g_host->SetHookEnabled(g_slotDrawTarget, false);
			if (g_roomRowDrawTarget != nullptr)
				g_host->SetHookEnabled(g_roomRowDrawTarget, false);
			if (g_matchmakingTickTarget != nullptr)
				g_host->SetHookEnabled(g_matchmakingTickTarget, false);
		}

		g_slotDrawTarget = nullptr;
		g_origSlotDraw = nullptr;
		g_roomRowDrawTarget = nullptr;
		g_origUni2RoomRowDraw = nullptr;
		g_origMbtlRoomCardDraw = nullptr;
		g_matchmakingTickTarget = nullptr;
		g_origMatchmakingTick = nullptr;
		g_host = nullptr;
		g_layout = nullptr;
		ResetRankedProbe();
	}

	void OnFrame(const Core::AddonHost& host, bool enabled, bool streamerMode)
	{
		g_showUi = enabled && !streamerMode;
		SetPingBiasRemoved(g_layout != nullptr && g_layout->isUni2 && g_showUi);
		if (g_layout == nullptr || !enabled)
		{
			ResetRankedProbe();
			return;
		}

		const uint32_t nowMs = GetTickCount();
		PumpPresenceChannel(nowMs);
		RefreshLobbyPings(host, nowMs);
		if (!streamerMode)
			UpdateRankedProbe(host, nowMs);
		else
			ResetRankedProbe();
	}

	bool IsGekkoAvailableInContext(const Core::AddonHost& host)
	{
		if (g_layout == nullptr || !g_showUi)
			return false;

		const int32_t sceneId = static_cast<int32_t>(host.ReadDwordRva(g_layout->sceneId));
		if (sceneId == g_layout->sceneWinDemo || sceneId == g_layout->sceneBattle)
			return GekkoAddon::Session::SessionBackend::HasActiveGekkoSession();

		if (GekkoAddon::Session::SessionBackend::HasActiveGekkoSession())
			return true;

		const int32_t matchKind = static_cast<int32_t>(host.ReadDwordRva(g_layout->matchKind));
		const int32_t outerState = static_cast<int32_t>(host.ReadDwordRva(g_layout->matchmakingState));
		const int32_t subState = static_cast<int32_t>(host.ReadDwordRva(g_layout->matchmakingSubState));
		if (matchKind == g_layout->matchKindRank && outerState == g_layout->matchmakingStateMatched &&
			subState >= g_layout->matchmakingSubProfileStart && subState <= g_layout->matchmakingSubProfileEnd)
		{
			return g_rankedHasGekko;
		}

		if (ReadLobbyId(host) == 0)
			return false;

		const uint64_t localId = host.GetLocalSteamId();
		const uint64_t slot0 = ResolveSlotSteamId(host, 0);
		const uint64_t slot1 = ResolveSlotSteamId(host, 1);
		if (localId != 0)
		{
			if (slot0 == localId && slot1 != 0 && slot1 != localId)
				return MemberHasGekko(host, slot1);
			if (slot1 == localId && slot0 != 0 && slot0 != localId)
				return MemberHasGekko(host, slot0);
		}

		bool sawOther = false;
		for (int slot = 0; slot < g_layout->lobbySlotCount; ++slot)
		{
			const uint64_t id = ResolveSlotSteamId(host, slot);
			if (id == 0 || id == localId)
				continue;

			sawOther = true;
			if (MemberHasGekko(host, id))
				return true;
		}

		return !sawOther;
	}
}
