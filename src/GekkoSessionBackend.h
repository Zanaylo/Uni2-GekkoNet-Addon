#pragma once

#include "GekkoAddonConfig.h"

#include <Addons/AddonApi.h>

#include <cstdint>

namespace GekkoAddon
{
	namespace SessionBackend
	{
		bool Install(const Uni2AddonHost* host, const Config& config);
		void UpdateConfig(const Config& config);
		void OnFrame();
		void Shutdown();

		bool __stdcall QueryNetSession(uintptr_t sessionPtr, Uni2NetSessionStatus* outStatus, void* user);
		int __stdcall QueryConfirmedFrame(uintptr_t sessionPtr, void* user);
		bool __stdcall ReadConfirmedInput(uintptr_t sessionPtr, int frame, uint8_t* out32, void* user);
	}
}
