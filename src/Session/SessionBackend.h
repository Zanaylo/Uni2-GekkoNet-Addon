#pragma once

#include "Core/AddonHost.h"
#include "Core/Config.h"
#include "Infra/ITransport.h"

#include <Addons/AddonApi.h>

#include <cstdint>

namespace GekkoAddon::Session
{
	class SessionBackend
	{
	public:
		static bool Install(Core::AddonHost& host, Infra::ITransport& transport, const Core::Config& config);
		static void UpdateConfig(const Core::Config& config);
		static void OnFrame();
		static void Shutdown();

		static bool __stdcall QueryNetSession(uintptr_t sessionPtr, Uni2NetSessionStatus* outStatus, void* user);
		static int __stdcall QueryConfirmedFrame(uintptr_t sessionPtr, void* user);
		static bool __stdcall ReadConfirmedInput(uintptr_t sessionPtr, int frame, uint8_t* out32, void* user);
	};
}
