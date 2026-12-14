#pragma once

#include "Core/AddonHost.h"
#include "Core/Config.h"

namespace GekkoAddon::Core::ConfigReader
{
	Config Read(const AddonHost& host);
}
