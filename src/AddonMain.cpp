#include "GekkoAddonConfig.h"
#include "GekkoSessionBackend.h"
#include "Ui/GekkoRmlUi.h"

#include <Addons/AddonApi.h>

#include <Windows.h>
#include <cstdio>

namespace
{
	constexpr uint32_t kConfigRefreshMs = 1000;

	Uni2AddonHost g_hostCopy = {};
	const Uni2AddonHost* g_host = nullptr;
	uint32_t g_lastConfigReadMs = 0;
	char g_modIniPath[MAX_PATH] = {};
	FILETIME g_lastIniWrite = {};

	bool HasIniChanged()
	{
		if (g_modIniPath[0] == '\0')
			return true;

		WIN32_FILE_ATTRIBUTE_DATA data = {};

		if (!GetFileAttributesExA(g_modIniPath, GetFileExInfoStandard, &data))
			return false;

		if (data.ftLastWriteTime.dwLowDateTime == g_lastIniWrite.dwLowDateTime &&
			data.ftLastWriteTime.dwHighDateTime == g_lastIniWrite.dwHighDateTime)
		{
			return false;
		}

		g_lastIniWrite = data.ftLastWriteTime;
		return true;
	}

	GekkoAddon::Config ReadConfig(const Uni2AddonHost* host)
	{
		// Rollback parameters are always automatic; input delay follows UNI2's native setting.
		// Raw battle-state hashing is disabled because UNI2's 512 KB state buffer contains
		// local-only non-deterministic fields/pointers that always differ at frame 0.
		GekkoAddon::Config cfg = {};
		cfg.enabled = true;
		cfg.maxPrediction = 15;
		cfg.inputDelayOverride = -1;
		cfg.runahead = 0;
		cfg.desyncCheck = false;
		cfg.smoothPacing = true;
		cfg.handshakeTimeoutMs = 1500;
		cfg.showToast = true;

		if (host == nullptr || host->configGetInt == nullptr)
			return cfg;

		cfg.enabled = host->configGetInt(GekkoAddon::kConfigSection, "Enabled", 1) != 0;
		cfg.showToast = host->configGetInt(GekkoAddon::kConfigSection, "ShowToast", 1) != 0;
		return cfg;
	}

	bool ReadDevUiTest(const Uni2AddonHost* host)
	{
		if (host == nullptr || host->configGetInt == nullptr)
			return false;

		return host->configGetInt(GekkoAddon::kConfigSection, "DevUiTest", 0) != 0;
	}

	void OnUiConfigChanged(const GekkoAddon::Config& newConfig)
	{
		GekkoAddon::SessionBackend::UpdateConfig(newConfig);
		HasIniChanged();
	}

	void __stdcall OnFrameCallback(void*)
	{
		const uint32_t now = GetTickCount();

		if (now - g_lastConfigReadMs >= kConfigRefreshMs)
		{
			g_lastConfigReadMs = now;

			if (HasIniChanged())
			{
				const GekkoAddon::Config cfg = ReadConfig(g_host);
				GekkoAddon::SessionBackend::UpdateConfig(cfg);
				GekkoAddon::Ui::GekkoRmlUi::SyncConfig(cfg);
			}
		}

		GekkoAddon::SessionBackend::OnFrame();
	}

	void __stdcall OnRenderCallback(void*)
	{
		GekkoAddon::Ui::GekkoRmlUi::OnD3D9Render();
	}

	bool __stdcall OnWndProcCallback(void* hwnd, uint32_t msg, uintptr_t wParam, intptr_t lParam, void*)
	{
		return GekkoAddon::Ui::GekkoRmlUi::OnWndProc(hwnd, msg, wParam, lParam);
	}

	void __stdcall OnDeviceLostCallback(void*)
	{
		GekkoAddon::Ui::GekkoRmlUi::OnDeviceLost();
	}

	void __stdcall OnDeviceResetCallback(void*)
	{
		GekkoAddon::Ui::GekkoRmlUi::OnDeviceReset();
	}

	void __stdcall OnToggleSettings(void*)
	{
		GekkoAddon::Ui::GekkoRmlUi::ToggleSettingsPanel();
	}

	bool __stdcall IsSettingsOpen(void*)
	{
		return GekkoAddon::Ui::GekkoRmlUi::IsSettingsPanelOpen();
	}
}

extern "C" __declspec(dllexport) bool __stdcall UNI2_AddonInit(const Uni2AddonHost* host, const char*)
{
	if (host == nullptr || host->apiVersion < 3u)
		return false;

	g_hostCopy = *host;
	g_host = &g_hostCopy;
	g_lastConfigReadMs = GetTickCount();
	g_modIniPath[0] = '\0';
	g_lastIniWrite = {};

	if (g_host->modRootDir != nullptr && g_host->modRootDir[0] != '\0')
	{
		snprintf(g_modIniPath, sizeof(g_modIniPath), "%s\\Config\\Mod.ini", g_host->modRootDir);
		HasIniChanged();
	}

	const GekkoAddon::Config cfg = ReadConfig(g_host);
	const bool devUiTest = ReadDevUiTest(g_host);

	if (!GekkoAddon::SessionBackend::Install(g_host, cfg))
		return false;

	GekkoAddon::Ui::GekkoRmlUi::Install(g_host, cfg, devUiTest, &OnUiConfigChanged);

	if (g_host->registerFrameCallback != nullptr)
		g_host->registerFrameCallback(&OnFrameCallback, nullptr);

	if (g_host->registerRenderCallback != nullptr)
		g_host->registerRenderCallback(&OnRenderCallback, nullptr);

	if (g_host->registerWndProcCallback != nullptr)
		g_host->registerWndProcCallback(&OnWndProcCallback, nullptr);

	if (g_host->registerDeviceCallbacks != nullptr)
		g_host->registerDeviceCallbacks(&OnDeviceLostCallback, &OnDeviceResetCallback, nullptr);

	if (g_host->addMainMenuButton != nullptr)
	{
		g_host->addMainMenuButton(
			"gekkonet_rmlui",
			"GekkoNet",
			"GekkoNet rollback status and options",
			&OnToggleSettings,
			&IsSettingsOpen,
			nullptr);
	}

	return true;
}

extern "C" __declspec(dllexport) void __stdcall UNI2_AddonShutdown()
{
	GekkoAddon::Ui::GekkoRmlUi::Shutdown();
	GekkoAddon::SessionBackend::Shutdown();
	g_host = nullptr;
}
