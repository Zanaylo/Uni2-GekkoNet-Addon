#pragma once

#include "Core/AddonHost.h"
#include "Infra/GameProfile.h"

#include <cstdint>

namespace GekkoAddon::Infra
{
	struct GameBinding
	{
		const GameProfile* profile = nullptr;

		uintptr_t startSession = 0;
		uintptr_t peer2PeerCtor = 0;
		uintptr_t operatorDelete = 0;
		uintptr_t serializeState = 0;

		uintptr_t ggpoSession = 0;
		uintptr_t savedFrames = 0;
		uintptr_t netplayFrame = 0;
		uintptr_t netplaySimFrame = 0;
		uintptr_t soundRollbackActive = 0;

		bool IsComplete() const;

		static GameBinding Resolve(const Core::AddonHost& host);
	};
}
