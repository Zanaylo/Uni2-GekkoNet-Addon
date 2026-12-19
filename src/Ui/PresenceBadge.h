#pragma once

#include "Core/AddonHost.h"

namespace GekkoAddon::Ui::PresenceBadge
{
	void Install(const Core::AddonHost& host);
	void Shutdown();
	void OnFrame(const Core::AddonHost& host, bool enabled, bool streamerMode);
	bool IsGekkoAvailableInContext(const Core::AddonHost& host);
}
