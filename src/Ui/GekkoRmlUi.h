#pragma once

#include "GekkoAddonConfig.h"

#include <Addons/AddonApi.h>

#include <cstdint>

namespace GekkoAddon::Ui
{
	class GekkoRmlUi
	{
	public:
		using ConfigChangedFn = void(*)(const Config& newConfig);

		static bool Install(
			const Uni2AddonHost* host,
			const Config& initialConfig,
			bool devUiTest,
			ConfigChangedFn onConfigChanged);
		static void Shutdown();

		static void SyncConfig(const Config& cfg);
		static void ToggleSettingsPanel();
		static bool IsSettingsPanelOpen();

		static void OnD3D9Render();
		static bool OnWndProc(void* hwnd, uint32_t msg, uintptr_t wParam, intptr_t lParam);
		static void OnDeviceLost();
		static void OnDeviceReset();
	};
}
