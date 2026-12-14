#include "Core/AddonHost.h"
#include "Infra/DualPathTransport.h"
#include "Session/SessionBackend.h"
#include "Ui/BattleReadout.h"

#include <Addons/AddonApi.h>

namespace
{
	void __stdcall OnFrameCallback(void*)
	{
		GekkoAddon::Session::SessionBackend::OnFrame();
	}

	void __stdcall OnHudCallback(void*)
	{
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

	RegisterHostCallbacks(*addonHost.Raw());
	return true;
}

extern "C" __declspec(dllexport) void __stdcall UNI2_AddonShutdown()
{
	GekkoAddon::Session::SessionBackend::Shutdown();
	GekkoAddon::Core::AddonHost::Instance().Reset();
}
