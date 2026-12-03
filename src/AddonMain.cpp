#include "Core/AddonHost.h"
#include "Core/Config.h"
#include "Core/ConfigStore.h"
#include "Infra/SteamTransport.h"
#include "Session/SessionBackend.h"
#include "Ui/GekkoRmlUi.h"

#include <Addons/AddonApi.h>
#include <Windows.h>

namespace
{
	GekkoAddon::Core::ConfigStore g_configStore;

	void OnUiConfigChanged(const GekkoAddon::Core::Config& newConfig)
	{
		g_configStore.Save(GekkoAddon::Core::AddonHost::Instance(), newConfig);
		GekkoAddon::Session::SessionBackend::UpdateConfig(newConfig);
	}

	void __stdcall OnFrameCallback(void*)
	{
		GekkoAddon::Core::Config updated = {};
		if (g_configStore.PollForExternalChange(GekkoAddon::Core::AddonHost::Instance(), GetTickCount(), updated))
		{
			GekkoAddon::Session::SessionBackend::UpdateConfig(updated);
			GekkoAddon::Ui::GekkoRmlUi::SyncConfig(updated);
		}

		GekkoAddon::Session::SessionBackend::OnFrame();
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

	void RegisterHostCallbacks(const Uni2AddonHost& host)
	{
		if (host.registerFrameCallback != nullptr)
			host.registerFrameCallback(&OnFrameCallback, nullptr);

		if (host.registerRenderCallback != nullptr)
			host.registerRenderCallback(&OnRenderCallback, nullptr);

		if (host.registerWndProcCallback != nullptr)
			host.registerWndProcCallback(&OnWndProcCallback, nullptr);

		if (host.registerDeviceCallbacks != nullptr)
			host.registerDeviceCallbacks(&OnDeviceLostCallback, &OnDeviceResetCallback, nullptr);

		if (host.addMainMenuButton == nullptr)
			return;

		host.addMainMenuButton(
			"gekkonet_rmlui",
			"GekkoNet",
			"GekkoNet rollback status and options",
			&OnToggleSettings,
			&IsSettingsOpen,
			nullptr);
	}
}

extern "C" __declspec(dllexport) bool __stdcall UNI2_AddonInit(const Uni2AddonHost* host, const char*)
{
	GekkoAddon::Core::AddonHost& addonHost = GekkoAddon::Core::AddonHost::Instance();
	if (!addonHost.Bind(host))
		return false;

	g_configStore.Initialize(addonHost);
	const GekkoAddon::Core::Config cfg = g_configStore.Read(addonHost);
	const bool devUiTest = g_configStore.ReadDevUiTest(addonHost);

	if (!GekkoAddon::Session::SessionBackend::Install(addonHost, GekkoAddon::Infra::SteamTransport::Instance(), cfg))
	{
		addonHost.Reset();
		return false;
	}

	GekkoAddon::Ui::GekkoRmlUi::Install(addonHost, cfg, devUiTest, &OnUiConfigChanged);
	RegisterHostCallbacks(*addonHost.Raw());
	return true;
}

extern "C" __declspec(dllexport) void __stdcall UNI2_AddonShutdown()
{
	GekkoAddon::Ui::GekkoRmlUi::Shutdown();
	GekkoAddon::Session::SessionBackend::Shutdown();
	g_configStore.Reset();
	GekkoAddon::Core::AddonHost::Instance().Reset();
}
