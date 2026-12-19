#include "Core/AddonHost.h"
#include "Core/Config.h"
#include "Infra/DualPathTransport.h"
#include "Session/SessionBackend.h"
#include "Ui/BattleReadout.h"
#include "Ui/DelayHud.h"
#include "Ui/PresenceBadge.h"

#include <Addons/AddonApi.h>
#include <Windows.h>

namespace
{
	bool g_cachedEnabled = true;
	bool g_cachedStreamerMode = false;
	uint32_t g_cachedConfigMs = 0;

	void __stdcall OnFrameCallback(void*)
	{
		GekkoAddon::Session::SessionBackend::OnFrame();
		const GekkoAddon::Core::AddonHost& host = GekkoAddon::Core::AddonHost::Instance();
		const uint32_t now = GetTickCount();
		if (g_cachedConfigMs == 0 || now - g_cachedConfigMs >= 1000)
		{
			g_cachedConfigMs = now;
			g_cachedEnabled = host.GetConfigInt(GekkoAddon::Core::kConfigSection, GekkoAddon::Core::kKeyEnabled, 1) != 0;
			g_cachedStreamerMode = host.IsStreamerMode();
		}
		GekkoAddon::Ui::PresenceBadge::OnFrame(host, g_cachedEnabled, g_cachedStreamerMode);
		GekkoAddon::Ui::DelayHud::OnFrame(host, g_cachedEnabled, g_cachedStreamerMode);
	}

	void __stdcall OnHudCallback(void*)
	{
		if (g_cachedStreamerMode)
			return;

		GekkoAddon::Ui::BattleReadout::Draw(GekkoAddon::Core::AddonHost::Instance());
	}

	void RegisterHostCallbacks(const Uni2AddonHost& host)
	{
		if (host.registerFrameCallback != nullptr)
			host.registerFrameCallback(&OnFrameCallback, nullptr);

		if (host.registerHudCallback != nullptr)
			host.registerHudCallback(&OnHudCallback, nullptr);
	}
}

extern "C" __declspec(dllexport) bool __stdcall UNI2_AddonInit(const Uni2AddonHost* host, const char*)
{
	GekkoAddon::Core::AddonHost& addonHost = GekkoAddon::Core::AddonHost::Instance();
	if (!addonHost.Bind(host))
		return false;

	if (!GekkoAddon::Session::SessionBackend::Install(addonHost, GekkoAddon::Infra::DualPathTransport::Instance()))
	{
		addonHost.Reset();
		return false;
	}

	GekkoAddon::Ui::PresenceBadge::Install(addonHost);
	GekkoAddon::Ui::DelayHud::Install(addonHost);
	RegisterHostCallbacks(*addonHost.Raw());
	return true;
}

extern "C" __declspec(dllexport) void __stdcall UNI2_AddonShutdown()
{
	GekkoAddon::Ui::DelayHud::Shutdown();
	GekkoAddon::Ui::PresenceBadge::Shutdown();
	GekkoAddon::Session::SessionBackend::Shutdown();
	GekkoAddon::Core::AddonHost::Instance().Reset();
}
