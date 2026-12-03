#include "Ui/GekkoRmlUi.h"

#include "Ui/RmlD3D9Renderer.h"
#include "Ui/RmlSystemInterface.h"

#include <RmlUi/Core.h>
#include <Windows.h>
#include <windowsx.h>
#include <d3d9.h>

#include <cstdio>
#include <cstring>
#include <memory>

namespace GekkoAddon::Ui
{
	namespace
	{
		constexpr uintptr_t kRvaFnLobbySlotDraw = 0x33db40;
		constexpr uintptr_t kRvaLobbySlotTable = 0x37d2400;
		constexpr uintptr_t kLobbySlotStride = 0x78;
		constexpr uintptr_t kLobbySlotStateOffset = 0x04;
		constexpr uintptr_t kLobbySlotSteamIdOffset = 0x10;
		constexpr uintptr_t kLobbySlotSlideXOffset = 0x274a0;
		constexpr int kLobbySlotCount = 9;

		constexpr uintptr_t kRvaOnlineMatchFlag = 0x1603224;
		constexpr int kSceneNetwork = 5;
		constexpr int kSceneRoomBattleStart = 15;
		constexpr int kSceneRoom = 49;

		constexpr float kVirtualWidth = 1280.0f;
		constexpr float kVirtualHeight = 720.0f;
		constexpr float kLobbyIconOffsetX = 76.0f;
		constexpr float kLobbyIconDotOffsetX = 40.0f;
		constexpr float kLobbyIconDotOffsetY = 6.0f;
		constexpr float kLobbyRowBaseY = 120.0f;
		constexpr float kLobbyRowStepY = 60.0f;

		struct DrawnLobbySlot
		{
			float iconX = 0.0f;
			float iconY = 0.0f;
			uint64_t steamId = 0;
			uint32_t frame = 0;
		};

		// Verified in uni2.exe (0x33db40): __thiscall with 2 stack args (epilogue: ret 8).
		using LobbySlotDraw_t = void(__thiscall*)(void*, const void*, uint32_t);

		const Uni2AddonHost* g_host = nullptr;
		GekkoRmlUi::ConfigChangedFn g_onConfigChanged = nullptr;
		Config g_config = {};
		bool g_devUiTest = false;

		LobbySlotDraw_t g_origLobbySlotDraw = nullptr;
		void* g_lobbySlotDrawTarget = nullptr;
		SRWLOCK g_slotLock = SRWLOCK_INIT;
		DrawnLobbySlot g_lobbySlots[kLobbySlotCount] = {};
		volatile LONG g_renderFrame = 0;
		volatile LONG g_deviceLost = 0;
		volatile LONG g_shuttingDown = 0;

		const char* const kSettingsButtons[] = {
			"btn-close", "btn-enabled", "btn-toast",
			"prev-0", "prev-1", "prev-2", "prev-3"
		};

		std::unique_ptr<RmlSystemInterface> g_sysInterface;
		std::unique_ptr<RmlD3D9Renderer> g_renderer;
		Rml::Context* g_context = nullptr;
		Rml::ElementDocument* g_hudDoc = nullptr;
		Rml::ElementDocument* g_settingsDoc = nullptr;
		bool g_rmlInitialized = false;
		bool g_settingsOpen = false;
		int g_uiPreviewMode = 0; // 0=off, 1=on+3spec, 2=sync, 3=fallback
		int g_ctxWidth = 0;
		int g_ctxHeight = 0;

		bool ReadOnlineFlag()
		{
			if (g_host == nullptr || g_host->rvaToAddress == nullptr || g_host->readMemory == nullptr)
				return false;

			uint8_t flag = 0;
			const uintptr_t addr = g_host->rvaToAddress(kRvaOnlineMatchFlag);
			return addr != 0 && g_host->readMemory(&flag, addr, sizeof(flag)) && flag != 0;
		}

		bool ReadLobbySlotSteamId(int entryIndex, uint64_t& outSteamId)
		{
			outSteamId = 0;
			if (g_host == nullptr || entryIndex < 0 || entryIndex >= kLobbySlotCount)
				return false;

			const uintptr_t table = g_host->rvaToAddress(kRvaLobbySlotTable);
			if (table == 0)
				return false;

			const uintptr_t base = table + static_cast<uintptr_t>(entryIndex) * kLobbySlotStride;
			uint32_t state = 0;
			uint64_t steamId = 0;

			if (!g_host->readMemory(&state, base + kLobbySlotStateOffset, sizeof(state)) || state != 1)
				return false;

			if (!g_host->readMemory(&steamId, base + kLobbySlotSteamIdOffset, sizeof(steamId)) || steamId == 0)
				return false;

			outSteamId = steamId;
			return true;
		}

		void __fastcall DetourLobbySlotDraw(void* self, void*, const void* slotData, uint32_t arg2)
		{
			if (g_origLobbySlotDraw != nullptr)
				g_origLobbySlotDraw(self, slotData, arg2);

			if (InterlockedCompareExchange(&g_shuttingDown, 0, 0) != 0 || g_host == nullptr || self == nullptr || slotData == nullptr)
				return;

			int row = -1;
			int entryIndex = -1;
			const uintptr_t dataAddr = reinterpret_cast<uintptr_t>(slotData);
			if (!g_host->readMemory(&row, dataAddr, sizeof(row)) ||
				!g_host->readMemory(&entryIndex, dataAddr + sizeof(int), sizeof(entryIndex)))
			{
				return;
			}

			if (row < 0 || row >= kLobbySlotCount)
				return;

			float slideX = 0.0f;
			const uintptr_t slideAddr = reinterpret_cast<uintptr_t>(self) + kLobbySlotSlideXOffset;
			if (!g_host->readMemory(&slideX, slideAddr, sizeof(slideX)))
				return;

			uint64_t steamId = 0;
			if (!ReadLobbySlotSteamId(entryIndex, steamId) && !ReadLobbySlotSteamId(row, steamId))
				return;

			const uint32_t frameNow = static_cast<uint32_t>(InterlockedCompareExchange(&g_renderFrame, 0, 0));
			AcquireSRWLockExclusive(&g_slotLock);
			DrawnLobbySlot& slot = g_lobbySlots[row];
			slot.iconX = slideX + kLobbyIconOffsetX;
			slot.iconY = kLobbyRowBaseY + static_cast<float>(row) * kLobbyRowStepY;
			slot.steamId = steamId;
			slot.frame = frameNow;
			ReleaseSRWLockExclusive(&g_slotLock);
		}

		bool PeerHasGekko(uint64_t steamId)
		{
			if (g_host == nullptr || g_host->getLobbyMemberData == nullptr || steamId == 0)
				return false;

			char val[16] = {};
			return g_host->getLobbyMemberData(steamId, "uni2_gekkonet", val, sizeof(val)) && val[0] == '1';
		}

		int ReadRoomGekkoCount()
		{
			if (g_host == nullptr || g_host->getLobbyMemberData == nullptr)
				return 0;

			char val[16] = {};
			if (!g_host->getLobbyMemberData(0, "__room_gekko_count", val, sizeof(val)))
				return 0;

			int count = 0;
			sscanf_s(val, "%d", &count);
			return count < 0 ? 0 : count;
		}

		void SaveAndApplyConfig()
		{
			if (g_host != nullptr && g_host->configSetInt != nullptr)
			{
				g_host->configSetInt(kConfigSection, "Enabled", g_config.enabled ? 1 : 0);
				g_host->configSetInt(kConfigSection, "ShowToast", g_config.showToast ? 1 : 0);
			}

			if (g_onConfigChanged != nullptr)
				g_onConfigChanged(g_config);
		}

		void RefreshSettingsDom()
		{
			if (g_settingsDoc == nullptr)
				return;

			auto setSwitch = [](const char* id, bool on)
			{
				if (Rml::Element* el = g_settingsDoc->GetElementById(id))
				{
					el->SetClass("on", on);
					el->SetClass("off", !on);
				}
			};

			setSwitch("btn-enabled", g_config.enabled);
			setSwitch("btn-toast", g_config.showToast);

			if (Rml::Element* accent = g_settingsDoc->GetElementById("accent-bar"))
				accent->SetClass("off", !g_config.enabled);

			if (Rml::Element* orb = g_settingsDoc->GetElementById("hdr-orb"))
				orb->SetClass("off", !g_config.enabled);

			if (Rml::Element* pill = g_settingsDoc->GetElementById("hdr-status"))
			{
				pill->SetInnerRML(g_config.enabled ? "ACTIVE" : "OFF");
				pill->SetClass("on", g_config.enabled);
				pill->SetClass("off", !g_config.enabled);
			}

			if (Rml::Element* devSec = g_settingsDoc->GetElementById("dev-section"))
				devSec->SetClass("hidden", !g_devUiTest);

			if (g_devUiTest)
			{
				const char* previewIds[] = { "prev-0", "prev-1", "prev-2", "prev-3" };
				for (int i = 0; i < 4; ++i)
				{
					if (Rml::Element* btn = g_settingsDoc->GetElementById(previewIds[i]))
						btn->SetClass("active", g_uiPreviewMode == i);
				}
			}
		}

		class SettingsClickListener final : public Rml::EventListener
		{
		public:
			void ProcessEvent(Rml::Event& event) override
			{
				Rml::Element* target = event.GetCurrentElement();
				if (target == nullptr)
					return;

				const Rml::String& id = target->GetId();
				if (id == "btn-close")
				{
					GekkoRmlUi::ToggleSettingsPanel();
					return;
				}
				if (g_devUiTest)
				{
					if (id == "prev-0") { g_uiPreviewMode = 0; RefreshSettingsDom(); return; }
					if (id == "prev-1") { g_uiPreviewMode = 1; RefreshSettingsDom(); return; }
					if (id == "prev-2") { g_uiPreviewMode = 2; RefreshSettingsDom(); return; }
					if (id == "prev-3") { g_uiPreviewMode = 3; RefreshSettingsDom(); return; }
				}

				if (id == "btn-enabled")
					g_config.enabled = !g_config.enabled;
				else if (id == "btn-toast")
					g_config.showToast = !g_config.showToast;
				else
					return;

				RefreshSettingsDom();
				SaveAndApplyConfig();
			}
		};

		SettingsClickListener g_clickListener;

		const char* kHudRml = R"RML(
<rml>
<head>
<style>
body, div {
	display: block;
}
body {
	margin: 0;
	padding: 0;
	width: 100%;
	height: 100%;
	font-family: "Segoe UI";
	pointer-events: none;
}
.hidden {
	display: none;
}
#lobby-layer {
	position: absolute;
	left: 0;
	top: 0;
	width: 100%;
	height: 100%;
}
.lobby-dot {
	position: absolute;
	width: 12dp;
	height: 12dp;
	border-radius: 7dp;
	background-color: #26e66b;
	border: 2dp rgba(7, 12, 9, 240);
}
.lobby-dot-core {
	position: absolute;
	left: 2dp;
	top: 2dp;
	width: 4dp;
	height: 4dp;
	border-radius: 2dp;
	background-color: rgba(210, 255, 224, 210);
}

#vs-badge {
	position: absolute;
	top: 16dp;
	left: 50%;
	width: 176dp;
	margin-left: -88dp;
	height: 28dp;
	display: flex;
	align-items: center;
	justify-content: center;
	background-color: rgba(11, 15, 22, 232);
	border-radius: 7dp;
	border: 1.2dp rgba(255, 255, 255, 30);
	border-left-width: 3.5dp;
	border-left-color: #e8c840;
	color: #eef3f8;
	font-size: 12dp;
	font-weight: bold;
}
#vs-badge.state-on {
	border-color: rgba(46, 232, 108, 130);
	border-left-color: #2ee86c;
	color: #d6ffe4;
}
#vs-badge.state-sync {
	border-color: rgba(232, 200, 64, 135);
	border-left-color: #e8c840;
	color: #fff3bf;
}
#vs-badge.state-off {
	border-color: rgba(224, 82, 82, 135);
	border-left-color: #e05252;
	color: #ffc8c8;
}

.orb {
	display: inline-block;
	width: 8dp;
	height: 8dp;
	border-radius: 4dp;
	margin-right: 7dp;
	background-color: #828c9a;
}
.orb-on {
	background-color: #2ee86c;
	border: 1dp rgba(180, 255, 206, 180);
}
.orb-sync {
	background-color: #e8c840;
	border: 1dp rgba(255, 244, 184, 175);
}
.orb-off {
	background-color: #e05252;
	border: 1dp rgba(255, 190, 190, 165);
}
.orb-gray {
	background-color: #7d8898;
	border: 1dp rgba(175, 186, 200, 120);
}

#battle-hud {
	position: absolute;
	right: 300dp;
	bottom: 8dp;
	height: 22dp;
	padding-left: 8dp;
	padding-right: 10dp;
	display: flex;
	align-items: center;
	background-color: rgba(11, 15, 22, 224);
	border-radius: 11dp;
	border: 1.2dp rgba(128, 140, 158, 115);
	color: #c8d1dc;
	font-size: 11.5dp;
	font-weight: bold;
}
#battle-hud.gekko-on {
	border-color: rgba(46, 232, 108, 180);
}
.hud-sep {
	display: inline-block;
	width: 1dp;
	height: 11dp;
	margin-right: 7dp;
	background-color: rgba(255, 255, 255, 38);
}
.eye-outer {
	display: inline-block;
	width: 12dp;
	height: 8dp;
	border-radius: 6dp;
	border: 1.4dp #9aa8b8;
	margin-right: 5dp;
	position: relative;
}
.eye-pupil {
	position: absolute;
	left: 4dp;
	top: 2dp;
	width: 4dp;
	height: 4dp;
	border-radius: 2dp;
	background-color: #c8d1dc;
}
#battle-hud.has-specs .eye-outer {
	border-color: #d6e4f2;
}
#battle-hud.has-specs .eye-pupil {
	background-color: #ffffff;
}
#room-badge {
	position: absolute;
	top: 16dp;
	right: 26dp;
	height: 26dp;
	padding-left: 10dp;
	padding-right: 12dp;
	display: flex;
	align-items: center;
	background-color: rgba(11, 15, 22, 232);
	border-radius: 7dp;
	border: 1.2dp rgba(255, 255, 255, 30);
	border-left-width: 3.5dp;
	border-left-color: #2ee86c;
	color: #eef3f8;
	font-size: 11.5dp;
	font-weight: bold;
}
#room-badge.state-on {
	border-color: rgba(46, 232, 108, 130);
	border-left-color: #2ee86c;
	color: #d6ffe4;
}
#room-badge.state-sync {
	border-color: rgba(232, 200, 64, 135);
	border-left-color: #e8c840;
	color: #fff3bf;
}
#room-badge.state-off {
	border-color: rgba(224, 82, 82, 135);
	border-left-color: #e05252;
	color: #ffc8c8;
}
#battle-spec-count {
	color: #aeb8c6;
	font-size: 12dp;
}
#battle-spec-count.has-specs {
	color: #ffffff;
}
.hidden,
#lobby-layer.hidden,
#room-badge.hidden,
#vs-badge.hidden,
#battle-hud.hidden {
	display: none;
}
</style>
</head>
<body>
	<div id="lobby-layer" class="hidden">
		<div id="ld-0" class="lobby-dot hidden"><div class="lobby-dot-core"></div></div>
		<div id="ld-1" class="lobby-dot hidden"><div class="lobby-dot-core"></div></div>
		<div id="ld-2" class="lobby-dot hidden"><div class="lobby-dot-core"></div></div>
		<div id="ld-3" class="lobby-dot hidden"><div class="lobby-dot-core"></div></div>
		<div id="ld-4" class="lobby-dot hidden"><div class="lobby-dot-core"></div></div>
		<div id="ld-5" class="lobby-dot hidden"><div class="lobby-dot-core"></div></div>
		<div id="ld-6" class="lobby-dot hidden"><div class="lobby-dot-core"></div></div>
		<div id="ld-7" class="lobby-dot hidden"><div class="lobby-dot-core"></div></div>
		<div id="ld-8" class="lobby-dot hidden"><div class="lobby-dot-core"></div></div>
	</div>

	<div id="room-badge" class="hidden state-on">
		<span id="room-dot" class="orb orb-on"></span>
		<span id="room-label">GEKKONET READY</span>
	</div>

	<div id="vs-badge" class="hidden state-sync">
		<span id="vs-dot" class="orb orb-sync"></span>
		<span id="vs-label">GEKKONET SYNC</span>
	</div>

	<div id="battle-hud" class="hidden">
		<span id="battle-dot" class="orb orb-gray"></span>
		<span class="hud-sep"></span>
		<span class="eye-outer"><span class="eye-pupil"></span></span>
		<span id="battle-spec-count">0</span>
	</div>
</body>
</rml>
)RML";

		const char* kSettingsRml = R"RML(
<rml>
<head>
<style>
body, div {
	display: block;
}
body {
	margin: 0;
	padding: 0;
	width: 100%;
	height: 100%;
	font-family: "Segoe UI";
}
.hidden {
	display: none;
}
#panel {
	position: absolute;
	top: 86dp;
	left: 50%;
	width: 348dp;
	margin-left: -174dp;
	background-color: rgba(11, 15, 22, 245);
	border: 1dp rgba(255, 255, 255, 28);
	border-radius: 10dp;
	overflow: hidden;
	color: #e8eef5;
	font-size: 13dp;
}
#accent-bar {
	height: 3dp;
	width: 100%;
	background-color: #2ee86c;
}
#accent-bar.off {
	background-color: #6b7688;
}
.body-pad {
	padding: 14dp 16dp 15dp 16dp;
}
.header {
	display: flex;
	justify-content: space-between;
	align-items: center;
	margin-bottom: 14dp;
}
.hdr-left {
	display: flex;
	align-items: center;
}
#hdr-orb {
	width: 10dp;
	height: 10dp;
	border-radius: 5dp;
	margin-right: 9dp;
	background-color: #2ee86c;
	border: 1dp rgba(190, 255, 212, 190);
}
#hdr-orb.off {
	background-color: #748092;
	border-color: rgba(180, 190, 205, 110);
}
.title {
	font-size: 15.5dp;
	font-weight: bold;
	color: #ffffff;
}
.subtitle {
	font-size: 10.5dp;
	color: #8290a2;
	margin-top: 1dp;
}
.hdr-right {
	display: flex;
	align-items: center;
}
#hdr-status {
	display: inline-block;
	height: 20dp;
	line-height: 20dp;
	padding-left: 8dp;
	padding-right: 8dp;
	border-radius: 10dp;
	font-size: 10dp;
	font-weight: bold;
	margin-right: 8dp;
}
#hdr-status.on {
	background-color: rgba(46, 232, 108, 36);
	border: 1dp rgba(46, 232, 108, 150);
	color: #8effb4;
}
#hdr-status.off {
	background-color: rgba(130, 142, 160, 32);
	border: 1dp rgba(130, 142, 160, 110);
	color: #aeb8c6;
}
#btn-close {
	display: inline-block;
	width: 24dp;
	height: 24dp;
	line-height: 22dp;
	text-align: center;
	border-radius: 6dp;
	background-color: rgba(255, 255, 255, 14);
	border: 1dp rgba(255, 255, 255, 20);
	color: #c2ccd8;
	font-size: 12dp;
	font-weight: bold;
	cursor: pointer;
}
#btn-close:hover {
	background-color: rgba(224, 82, 82, 190);
	border-color: rgba(255, 140, 140, 180);
	color: #ffffff;
}

.card {
	background-color: rgba(20, 26, 36, 230);
	border: 1dp rgba(255, 255, 255, 16);
	border-radius: 8dp;
	padding: 4dp 12dp;
	margin-bottom: 10dp;
}
.row {
	display: flex;
	justify-content: space-between;
	align-items: center;
	padding-top: 9dp;
	padding-bottom: 9dp;
}
.row-border {
	border-top: 1dp rgba(255, 255, 255, 14);
}
.row-title {
	font-size: 13dp;
	font-weight: bold;
	color: #edf2f7;
}
.row-desc {
	font-size: 10.5dp;
	color: #7e8c9e;
	margin-top: 1dp;
}

.switch {
	display: block;
	width: 42dp;
	height: 22dp;
	border-radius: 11dp;
	position: relative;
	cursor: pointer;
	border: 1dp rgba(255, 255, 255, 24);
}
.switch.on {
	background-color: #28d965;
	border-color: rgba(160, 255, 194, 150);
}
.switch.off {
	background-color: rgba(68, 78, 94, 210);
	border-color: rgba(255, 255, 255, 24);
}
.switch-thumb {
	position: absolute;
	top: 2dp;
	width: 16dp;
	height: 16dp;
	border-radius: 8dp;
	background-color: #ffffff;
}
.switch.on .switch-thumb {
	left: 22dp;
}
.switch.off .switch-thumb {
	left: 2dp;
	background-color: #cfd8e3;
}

.info-strip {
	display: flex;
	justify-content: space-between;
	margin-bottom: 2dp;
}
.chip {
	width: 152dp;
	background-color: rgba(17, 23, 33, 215);
	border: 1dp rgba(255, 255, 255, 14);
	border-radius: 6dp;
	padding: 6dp 9dp;
}
.chip-k {
	font-size: 9.5dp;
	color: #778598;
}
.chip-v {
	font-size: 11.5dp;
	font-weight: bold;
	color: #d7e2ee;
	margin-top: 1dp;
}

#dev-section {
	margin-top: 12dp;
	padding-top: 10dp;
	border-top: 1dp rgba(255, 255, 255, 22);
}
.dev-title {
	font-size: 10dp;
	font-weight: bold;
	color: #7d8da2;
	margin-bottom: 7dp;
}
.dev-bar {
	display: flex;
	justify-content: space-between;
}
.dev-btn {
	display: inline-block;
	width: 74dp;
	height: 23dp;
	line-height: 23dp;
	text-align: center;
	border-radius: 5dp;
	background-color: rgba(255, 255, 255, 14);
	border: 1dp rgba(255, 255, 255, 22);
	color: #c2ccd8;
	font-size: 10.5dp;
	font-weight: bold;
	cursor: pointer;
}
.dev-btn:hover {
	background-color: rgba(255, 255, 255, 28);
	color: #ffffff;
}
.dev-btn.active {
	background-color: rgba(46, 232, 108, 48);
	border-color: rgba(46, 232, 108, 195);
	color: #b8ffd0;
}
</style>
</head>
<body>
	<div id="panel">
		<div id="accent-bar"></div>
		<div class="body-pad">
			<div class="header">
				<div class="hdr-left">
					<div id="hdr-orb"></div>
					<div>
						<div class="title">GekkoNet</div>
						<div class="subtitle">Rollback Netcode - by Zanaylo</div>
					</div>
				</div>
				<div class="hdr-right">
					<span id="hdr-status" class="on">ACTIVE</span>
					<span id="btn-close">X</span>
				</div>
			</div>

			<div class="card">
				<div class="row">
					<div>
						<div class="row-title">Enable GekkoNet</div>
						<div class="row-desc">Auto fallback to vanilla GGPO</div>
					</div>
					<div id="btn-enabled" class="switch on"><div class="switch-thumb"></div></div>
				</div>
				<div class="row row-border">
					<div>
						<div class="row-title">Status Notifications</div>
						<div class="row-desc">Toast when match starts</div>
					</div>
					<div id="btn-toast" class="switch on"><div class="switch-thumb"></div></div>
				</div>
			</div>

			<div class="info-strip">
				<div class="chip">
					<div class="chip-k">ROLLBACK ENGINE</div>
					<div class="chip-v">Automatic</div>
				</div>
				<div class="chip">
					<div class="chip-k">INPUT DELAY</div>
					<div class="chip-v">Game Native</div>
				</div>
			</div>

			<div id="dev-section" class="hidden">
				<div class="dev-title">DEV - HUD PREVIEW</div>
				<div class="dev-bar">
					<span id="prev-0" class="dev-btn active">OFF</span>
					<span id="prev-1" class="dev-btn">ON</span>
					<span id="prev-2" class="dev-btn">SYNC</span>
					<span id="prev-3" class="dev-btn">FALLBACK</span>
				</div>
			</div>
		</div>
	</div>
</body>
</rml>
)RML";

		bool EnsureInitialized(IDirect3DDevice9* device, int width, int height)
		{
			if (g_rmlInitialized)
			{
				if (width != g_ctxWidth || height != g_ctxHeight)
				{
					g_ctxWidth = width;
					g_ctxHeight = height;
					g_context->SetDimensions(Rml::Vector2i(width, height));
					const float sx = static_cast<float>(width) / kVirtualWidth;
					const float sy = static_cast<float>(height) / kVirtualHeight;
					g_context->SetDensityIndependentPixelRatio(sx < sy ? sx : sy);
				}
				return true;
			}

			g_sysInterface = std::make_unique<RmlSystemInterface>(g_host);
			g_renderer = std::make_unique<RmlD3D9Renderer>();
			g_renderer->SetDevice(device);

			Rml::SetSystemInterface(g_sysInterface.get());
			Rml::SetRenderInterface(g_renderer.get());

			if (!Rml::Initialise())
				return false;

			Rml::LoadFontFace("C:\\Windows\\Fonts\\segoeui.ttf");
			Rml::LoadFontFace("C:\\Windows\\Fonts\\segoeuib.ttf");
			Rml::LoadFontFace("C:\\Windows\\Fonts\\arial.ttf", true);

			g_ctxWidth = width;
			g_ctxHeight = height;
			g_context = Rml::CreateContext("gekkonet", Rml::Vector2i(width, height));
			if (g_context == nullptr)
				return false;

			const float sx = static_cast<float>(width) / kVirtualWidth;
			const float sy = static_cast<float>(height) / kVirtualHeight;
			g_context->SetDensityIndependentPixelRatio(sx < sy ? sx : sy);

			g_hudDoc = g_context->LoadDocumentFromMemory(kHudRml, "gekkonet_hud.rml");
			if (g_hudDoc != nullptr)
				g_hudDoc->Show();

			g_settingsDoc = g_context->LoadDocumentFromMemory(kSettingsRml, "gekkonet_settings.rml");
			if (g_settingsDoc != nullptr)
			{
				for (const char* id : kSettingsButtons)
				{
					if (Rml::Element* el = g_settingsDoc->GetElementById(id))
						el->AddEventListener(Rml::EventId::Click, &g_clickListener);
				}
				RefreshSettingsDom();
				g_settingsDoc->Hide();
			}

			g_rmlInitialized = true;
			return true;
		}

		bool UpdateHudState(int width, int height, uint32_t nowFrame)
		{
			if (g_hudDoc == nullptr || g_host == nullptr)
				return g_settingsOpen;

			Rml::Element* lobbyLayer = g_hudDoc->GetElementById("lobby-layer");
			Rml::Element* roomBadge = g_hudDoc->GetElementById("room-badge");
			Rml::Element* vsBadge = g_hudDoc->GetElementById("vs-badge");
			Rml::Element* battleHud = g_hudDoc->GetElementById("battle-hud");

			const int rawScene = g_host->getRawScene != nullptr ? g_host->getRawScene() : g_host->getScene();
			const bool inMatch = g_host->isInMatch != nullptr && g_host->isInMatch();

			int backend = 0;
			bool synchronizing = false;
			int peerState = -1;
			int spectators = 0;
			bool inRoom = false;
			int roomSize = 0;

			if (g_host->getNetplaySummary != nullptr)
			{
				g_host->getNetplaySummary(&backend, &synchronizing, &peerState, &spectators, &inRoom, &roomSize);
			}

			int gekkoCount = ReadRoomGekkoCount();
			const bool preview = g_devUiTest && (g_uiPreviewMode != 0);
			if (preview)
			{
				if (g_uiPreviewMode == 1)
				{
					backend = 3;
					synchronizing = false;
					peerState = 1;
					spectators = 3;
					inRoom = true;
					roomSize = 3;
					gekkoCount = 3;
				}
				else if (g_uiPreviewMode == 2)
				{
					backend = 3;
					synchronizing = true;
					peerState = 0;
					spectators = 1;
					inRoom = true;
					roomSize = 3;
					gekkoCount = 2;
				}
				else
				{
					backend = 1;
					synchronizing = false;
					peerState = 1;
					spectators = 0;
					inRoom = true;
					roomSize = 2;
					gekkoCount = 0;
				}
			}

			bool anyVisible = g_settingsOpen || preview;

			// 1. Lobby character-icon green dots + top-right room badge (scene 49 = Player Match Room)
			const bool isLobbyScene = (rawScene == kSceneRoom || rawScene == kSceneNetwork);
			const bool showLobby = isLobbyScene || preview;
			if (lobbyLayer != nullptr)
				lobbyLayer->SetClass("hidden", !showLobby);

			if (showLobby)
			{
				const float sx = static_cast<float>(width) / kVirtualWidth;
				const float sy = static_cast<float>(height) / kVirtualHeight;

				DrawnLobbySlot snapshot[kLobbySlotCount] = {};
				AcquireSRWLockShared(&g_slotLock);
				memcpy(snapshot, g_lobbySlots, sizeof(snapshot));
				ReleaseSRWLockShared(&g_slotLock);

				for (int i = 0; i < kLobbySlotCount; ++i)
				{
					char idBuf[16] = {};
					snprintf(idBuf, sizeof(idBuf), "ld-%d", i);
					Rml::Element* dot = g_hudDoc->GetElementById(idBuf);
					if (dot == nullptr)
						continue;

					bool active = false;
					float iconX = 0.0f;
					float iconY = 0.0f;

					if (preview && !isLobbyScene)
					{
						active = (i < 3);
						iconX = kLobbyIconOffsetX;
						iconY = kLobbyRowBaseY + static_cast<float>(i) * kLobbyRowStepY;
					}
					else
					{
						const DrawnLobbySlot& slot = snapshot[i];
						active = slot.steamId != 0 &&
							(nowFrame - slot.frame) <= 3u &&
							slot.iconX >= -48.0f && slot.iconX <= kVirtualWidth &&
							PeerHasGekko(slot.steamId);
						iconX = slot.iconX;
						iconY = slot.iconY;
					}

					dot->SetClass("hidden", !active);
					if (active)
					{
						char posX[32] = {};
						char posY[32] = {};
						snprintf(posX, sizeof(posX), "%.1fpx", (iconX + kLobbyIconDotOffsetX - 6.0f) * sx);
						snprintf(posY, sizeof(posY), "%.1fpx", (iconY + kLobbyIconDotOffsetY - 6.0f) * sy);
						dot->SetProperty("left", posX);
						dot->SetProperty("top", posY);
						anyVisible = true;
					}
				}
			}

			// 1b. Top-right Player Match Room status badge (always visible in scene 49 even with Member List closed)
			const bool showRoomBadge = ((rawScene == kSceneRoom) && (inRoom || roomSize > 0)) || preview;
			if (roomBadge != nullptr)
			{
				roomBadge->SetClass("hidden", !showRoomBadge);
				if (showRoomBadge)
				{
					anyVisible = true;
					Rml::Element* roomDot = g_hudDoc->GetElementById("room-dot");
					Rml::Element* roomLabel = g_hudDoc->GetElementById("room-label");

					char textBuf[64] = {};
					const char* badgeClass = "state-on";
					const char* dotClass = "orb-on";

					if (!g_config.enabled && !preview)
					{
						snprintf(textBuf, sizeof(textBuf), "GEKKONET OFF");
						badgeClass = "state-off";
						dotClass = "orb-off";
					}
					else if (roomSize > 0 && gekkoCount >= roomSize)
					{
						snprintf(textBuf, sizeof(textBuf), "GEKKONET ON  %d/%d", gekkoCount, roomSize);
						badgeClass = "state-on";
						dotClass = "orb-on";
					}
					else if (roomSize > 0 && gekkoCount > 0)
					{
						snprintf(textBuf, sizeof(textBuf), "GEKKONET  %d/%d (GGPO)", gekkoCount, roomSize);
						badgeClass = "state-sync";
						dotClass = "orb-sync";
					}
					else if (roomSize > 0)
					{
						snprintf(textBuf, sizeof(textBuf), "GEKKONET OFF  0/%d", roomSize);
						badgeClass = "state-off";
						dotClass = "orb-off";
					}
					else
					{
						snprintf(textBuf, sizeof(textBuf), "GEKKONET SYNC");
						badgeClass = "state-sync";
						dotClass = "orb-sync";
					}

					roomBadge->SetClass("state-on", strcmp(badgeClass, "state-on") == 0);
					roomBadge->SetClass("state-sync", strcmp(badgeClass, "state-sync") == 0);
					roomBadge->SetClass("state-off", strcmp(badgeClass, "state-off") == 0);
					if (roomDot != nullptr)
					{
						roomDot->SetClass("orb-on", strcmp(dotClass, "orb-on") == 0);
						roomDot->SetClass("orb-sync", strcmp(dotClass, "orb-sync") == 0);
						roomDot->SetClass("orb-off", strcmp(dotClass, "orb-off") == 0);
					}
					if (roomLabel != nullptr)
						roomLabel->SetInnerRML(textBuf);
				}
			}

			// 2. VS Screen Badge (scene 15 = kSceneRoomBattleStart; show immediately without waiting for kOnlineMatchFlag)
			const bool online = (g_host->isOnline != nullptr && g_host->isOnline()) ||
				backend == 1 || backend == 2 || backend == 3 || ReadOnlineFlag() || inRoom;
			const bool showVs = ((rawScene == kSceneRoomBattleStart) && online) || preview;
			if (vsBadge != nullptr)
			{
				vsBadge->SetClass("hidden", !showVs);
				if (showVs)
				{
					anyVisible = true;
					Rml::Element* vsDot = g_hudDoc->GetElementById("vs-dot");
					Rml::Element* vsLabel = g_hudDoc->GetElementById("vs-label");

					const char* label = "GEKKONET SYNC";
					const char* badgeClass = "state-sync";
					const char* dotClass = "orb-sync";

					if (backend == 3)
					{
						if (synchronizing && peerState == 0)
						{
							label = "GEKKONET SYNC";
							badgeClass = "state-sync";
							dotClass = "orb-sync";
						}
						else
						{
							label = "GEKKONET ON";
							badgeClass = "state-on";
							dotClass = "orb-on";
						}
					}
					else if (backend == 1 || backend == 2)
					{
						label = "GEKKONET OFF";
						badgeClass = "state-off";
						dotClass = "orb-off";
					}
					else if (!g_config.enabled)
					{
						label = "GEKKONET OFF";
						badgeClass = "state-off";
						dotClass = "orb-off";
					}
					else if (inRoom && roomSize >= 2 && gekkoCount < roomSize)
					{
						label = "GEKKONET OFF";
						badgeClass = "state-off";
						dotClass = "orb-off";
					}
					else if (inRoom && roomSize >= 2 && gekkoCount >= roomSize)
					{
						label = "GEKKONET SYNC";
						badgeClass = "state-sync";
						dotClass = "orb-sync";
					}

					vsBadge->SetClass("state-on", strcmp(badgeClass, "state-on") == 0);
					vsBadge->SetClass("state-sync", strcmp(badgeClass, "state-sync") == 0);
					vsBadge->SetClass("state-off", strcmp(badgeClass, "state-off") == 0);
					if (vsDot != nullptr)
					{
						vsDot->SetClass("orb-on", strcmp(dotClass, "orb-on") == 0);
						vsDot->SetClass("orb-sync", strcmp(dotClass, "orb-sync") == 0);
						vsDot->SetClass("orb-off", strcmp(dotClass, "orb-off") == 0);
					}
					if (vsLabel != nullptr)
						vsLabel->SetInnerRML(label);
				}
			}

			// 3. In-match bottom-right pill (left of UNI2's rollback/ping readout)
			const bool showBattle = (inMatch && online && !showVs) || preview;

			if (battleHud != nullptr)
			{
				battleHud->SetClass("hidden", !showBattle);
				if (showBattle)
				{
					anyVisible = true;
					const bool gekkoOn = (backend == 3);
					battleHud->SetClass("gekko-on", gekkoOn);
					battleHud->SetClass("has-specs", spectators > 0);

					if (Rml::Element* dot = g_hudDoc->GetElementById("battle-dot"))
					{
						dot->SetClass("orb-on", gekkoOn);
						dot->SetClass("orb-gray", !gekkoOn);
					}
					if (Rml::Element* countEl = g_hudDoc->GetElementById("battle-spec-count"))
					{
						char countBuf[16] = {};
						snprintf(countBuf, sizeof(countBuf), "%d", spectators);
						countEl->SetInnerRML(countBuf);
						countEl->SetClass("has-specs", spectators > 0);
					}
				}
			}

			return anyVisible;
		}
	}

	bool GekkoRmlUi::Install(
		const Uni2AddonHost* host,
		const Config& initialConfig,
		bool devUiTest,
		ConfigChangedFn onConfigChanged)
	{
		InterlockedExchange(&g_shuttingDown, 0);
		g_host = host;
		g_config = initialConfig;
		g_devUiTest = devUiTest;
		g_onConfigChanged = onConfigChanged;

		if (g_host != nullptr && g_host->rvaToAddress != nullptr && g_host->createHook != nullptr)
		{
			const uintptr_t addr = g_host->rvaToAddress(kRvaFnLobbySlotDraw);
			if (addr != 0)
			{
				g_lobbySlotDrawTarget = reinterpret_cast<void*>(addr);
				if (g_host->createHook(g_lobbySlotDrawTarget, reinterpret_cast<void*>(&DetourLobbySlotDraw),
					reinterpret_cast<void**>(&g_origLobbySlotDraw), "GekkoNet::LobbySlotDraw"))
				{
					if (g_host->log != nullptr)
						g_host->log(UNI2_LOG_INFO, "GekkoNet[RmlUi]: lobby slot hook installed");
				}
			}
		}

		return true;
	}

	void GekkoRmlUi::Shutdown()
	{
		InterlockedExchange(&g_shuttingDown, 1);

		if (g_host != nullptr)
		{
			if (g_lobbySlotDrawTarget != nullptr && g_host->setHookEnabled != nullptr)
				g_host->setHookEnabled(g_lobbySlotDrawTarget, false);

			if (g_host->setOverlayBlocksInput != nullptr)
				g_host->setOverlayBlocksInput(false);
		}
		g_lobbySlotDrawTarget = nullptr;

		if (g_rmlInitialized)
		{
			if (g_settingsDoc != nullptr)
			{
				for (const char* id : kSettingsButtons)
				{
					if (Rml::Element* el = g_settingsDoc->GetElementById(id))
						el->RemoveEventListener(Rml::EventId::Click, &g_clickListener);
				}
			}

			if (g_context != nullptr)
			{
				g_context->UnloadAllDocuments();
				g_context->Update();
				g_settingsDoc = nullptr;
				g_hudDoc = nullptr;
				Rml::RemoveContext(g_context->GetName());
				g_context = nullptr;
			}
			else
			{
				g_settingsDoc = nullptr;
				g_hudDoc = nullptr;
			}

			Rml::Shutdown();
			Rml::SetRenderInterface(nullptr);
			Rml::SetSystemInterface(nullptr);
			g_rmlInitialized = false;
		}

		g_renderer.reset();
		g_sysInterface.reset();
		g_settingsOpen = false;
		g_uiPreviewMode = 0;
		g_host = nullptr;
	}

	void GekkoRmlUi::SyncConfig(const Config& cfg)
	{
		g_config = cfg;
		RefreshSettingsDom();
	}

	void GekkoRmlUi::ToggleSettingsPanel()
	{
		g_settingsOpen = !g_settingsOpen;
		if (g_settingsDoc != nullptr)
		{
			if (g_settingsOpen)
			{
				RefreshSettingsDom();
				g_settingsDoc->Show();
			}
			else
			{
				g_settingsDoc->Hide();
			}
		}
		if (g_host != nullptr && g_host->setOverlayBlocksInput != nullptr)
			g_host->setOverlayBlocksInput(g_settingsOpen);
	}

	bool GekkoRmlUi::IsSettingsPanelOpen()
	{
		return g_settingsOpen;
	}

	void GekkoRmlUi::OnD3D9Render()
	{
		if (InterlockedCompareExchange(&g_shuttingDown, 0, 0) != 0)
			return;

		if (g_host == nullptr || g_host->getD3D9Device == nullptr)
			return;

		if (InterlockedCompareExchange(&g_deviceLost, 0, 0) != 0)
			return;

		auto* device = static_cast<IDirect3DDevice9*>(g_host->getD3D9Device());
		if (device == nullptr)
			return;

		const uint32_t nowFrame = static_cast<uint32_t>(InterlockedIncrement(&g_renderFrame));

		D3DVIEWPORT9 vp = {};
		if (FAILED(device->GetViewport(&vp)) || vp.Width == 0 || vp.Height == 0)
			return;

		try
		{
			if (!EnsureInitialized(device, static_cast<int>(vp.Width), static_cast<int>(vp.Height)))
				return;

			if (!UpdateHudState(static_cast<int>(vp.Width), static_cast<int>(vp.Height), nowFrame))
				return;

			g_context->Update();

			int w = 0;
			int h = 0;
			if (!g_renderer->BeginFrame(device, w, h))
				return;

			g_context->Render();
			g_renderer->EndFrame();
		}
		catch (...)
		{
			if (g_renderer != nullptr)
				g_renderer->EndFrame();
		}
	}

	bool GekkoRmlUi::OnWndProc(void* hwnd, uint32_t msg, uintptr_t wParam, intptr_t lParam)
	{
		if (InterlockedCompareExchange(&g_shuttingDown, 0, 0) != 0)
			return false;

		if (!g_settingsOpen || !g_rmlInitialized || g_context == nullptr)
			return false;

		switch (msg)
		{
		case WM_MOUSEMOVE:
		{
			int mx = GET_X_LPARAM(lParam);
			int my = GET_Y_LPARAM(lParam);
			RECT cr = {};
			if (hwnd != nullptr && GetClientRect(static_cast<HWND>(hwnd), &cr))
			{
				const int cw = cr.right - cr.left;
				const int ch = cr.bottom - cr.top;
				if (cw > 0 && ch > 0 && (cw != g_ctxWidth || ch != g_ctxHeight))
				{
					mx = static_cast<int>(static_cast<float>(mx) * static_cast<float>(g_ctxWidth) / static_cast<float>(cw));
					my = static_cast<int>(static_cast<float>(my) * static_cast<float>(g_ctxHeight) / static_cast<float>(ch));
				}
			}
			g_context->ProcessMouseMove(mx, my, 0);
			return true;
		}
		case WM_LBUTTONDOWN:
			g_context->ProcessMouseButtonDown(0, 0);
			return true;
		case WM_LBUTTONUP:
			g_context->ProcessMouseButtonUp(0, 0);
			return true;
		case WM_KEYDOWN:
			if (wParam == VK_ESCAPE)
			{
				ToggleSettingsPanel();
				return true;
			}
			return true;
		default:
			return false;
		}
	}

	void GekkoRmlUi::OnDeviceLost()
	{
		InterlockedExchange(&g_deviceLost, 1);
		if (g_renderer != nullptr)
			g_renderer->OnDeviceLost();
	}

	void GekkoRmlUi::OnDeviceReset()
	{
		if (g_renderer != nullptr)
			g_renderer->OnDeviceReset();
		InterlockedExchange(&g_deviceLost, 0);
	}
}
