#pragma once

#include "Core/AddonHost.h"
#include "Infra/GameBinding.h"

namespace GekkoAddon::Session::VsScreenSync
{
	void Initialize(const Core::AddonHost& host, const Infra::GameBinding& game);
	void Shutdown();
	void OnFrame(const Core::AddonHost& host, const Infra::GameBinding& game, bool enabled);
}
