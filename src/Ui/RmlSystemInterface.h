#pragma once

#include "Core/AddonHost.h"

#include <RmlUi/Core/SystemInterface.h>

#include <cstdint>

namespace GekkoAddon::Ui
{
	class RmlSystemInterface final : public Rml::SystemInterface
	{
	public:
		explicit RmlSystemInterface(const Core::AddonHost* host);

		double GetElapsedTime() override;
		bool LogMessage(Rml::Log::Type type, const Rml::String& message) override;

	private:
		const Core::AddonHost* m_host = nullptr;
		int64_t m_frequency = 1;
		int64_t m_startCounter = 0;
	};
}
