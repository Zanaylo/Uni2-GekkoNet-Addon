#pragma once

#include <Addons/AddonApi.h>
#include <RmlUi/Core/SystemInterface.h>

#include <cstdint>

namespace GekkoAddon::Ui
{
	class RmlSystemInterface final : public Rml::SystemInterface
	{
	public:
		explicit RmlSystemInterface(const Uni2AddonHost* host);

		double GetElapsedTime() override;
		bool LogMessage(Rml::Log::Type type, const Rml::String& message) override;

	private:
		const Uni2AddonHost* m_host = nullptr;
		int64_t m_frequency = 1;
		int64_t m_startCounter = 0;
	};
}
