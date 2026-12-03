#include "Ui/RmlSystemInterface.h"

#include <Windows.h>

namespace
{
	int MapRmlLogLevel(Rml::Log::Type type)
	{
		switch (type)
		{
		case Rml::Log::LT_ERROR:
		case Rml::Log::LT_ASSERT:
			return UNI2_LOG_ERROR;
		case Rml::Log::LT_WARNING:
			return UNI2_LOG_WARN;
		case Rml::Log::LT_DEBUG:
			return UNI2_LOG_DEBUG;
		default:
			return UNI2_LOG_INFO;
		}
	}
}

namespace GekkoAddon::Ui
{
	RmlSystemInterface::RmlSystemInterface(const Core::AddonHost* host)
		: m_host(host)
	{
		LARGE_INTEGER freq = {};
		LARGE_INTEGER now = {};
		QueryPerformanceFrequency(&freq);
		QueryPerformanceCounter(&now);
		m_frequency = freq.QuadPart > 0 ? freq.QuadPart : 1;
		m_startCounter = now.QuadPart;
	}

	double RmlSystemInterface::GetElapsedTime()
	{
		LARGE_INTEGER now = {};
		QueryPerformanceCounter(&now);
		return static_cast<double>(now.QuadPart - m_startCounter) / static_cast<double>(m_frequency);
	}

	bool RmlSystemInterface::LogMessage(Rml::Log::Type type, const Rml::String& message)
	{
		if (m_host == nullptr)
			return true;

		m_host->Log(MapRmlLogLevel(type), "GekkoNet[RmlUi]: %s", message.c_str());
		return true;
	}
}
