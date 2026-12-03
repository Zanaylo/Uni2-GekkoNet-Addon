#pragma once

#include "Core/AddonHost.h"
#include "Core/Config.h"

#include <cstdint>

namespace GekkoAddon::Ui
{
	class GekkoRmlUi
	{
	public:
		using ConfigChangedFn = void (*)(const Core::Config& newConfig);

		static bool Install(
			const Core::AddonHost& host,
			const Core::Config& initialConfig,
			bool devUiTest,
			ConfigChangedFn onConfigChanged);
		static void Shutdown();

		static void SyncConfig(const Core::Config& cfg);
		static void ToggleSettingsPanel();
		static bool IsSettingsPanelOpen();

		static void OnD3D9Render();
		static bool OnWndProc(void* hwnd, uint32_t msg, uintptr_t wParam, intptr_t lParam);
		static void OnDeviceLost();
		static void OnDeviceReset();
	};
}
