#pragma once

#include "Core/AddonHost.h"
#include "Infra/ITransport.h"
#include "Session/HybridSession.h"

#include <Addons/AddonApi.h>

#include <cstdint>

namespace GekkoAddon::Session
{
	class SessionBackend
	{
	public:
		static bool Install(Core::AddonHost& host, Infra::ITransport& transport);
		static void OnFrame();
		static void Shutdown();

		static bool ReadReadout(ReadoutState& out);
		static bool HasActiveGekkoSession();
		static bool HasSpectatorFrames();

		static bool __stdcall QueryNetSession(uintptr_t sessionPtr, Uni2NetSessionStatus* outStatus, void* user);
		static int __stdcall QueryConfirmedFrame(uintptr_t sessionPtr, void* user);
		static bool __stdcall ReadConfirmedInput(uintptr_t sessionPtr, int frame, uint8_t* out32, void* user);
	};
}
