#pragma once

#include "Core/AddonHost.h"

namespace GekkoAddon::Ui::DelayHud
{
	void Install(const Core::AddonHost& host);
	void Shutdown();
	void OnFrame(const Core::AddonHost& host, bool enabled, bool streamerMode);
}
