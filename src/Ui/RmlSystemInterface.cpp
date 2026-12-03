#include "Ui/RmlSystemInterface.h"

#include <Windows.h>
#include <cstdio>

namespace GekkoAddon::Ui
{
	RmlSystemInterface::RmlSystemInterface(const Uni2AddonHost* host)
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
		if (m_host == nullptr || m_host->log == nullptr)
			return true;

		int level = UNI2_LOG_INFO;
		switch (type)
		{
		case Rml::Log::LT_ERROR:
		case Rml::Log::LT_ASSERT:
			level = UNI2_LOG_ERROR;
			break;
		case Rml::Log::LT_WARNING:
			level = UNI2_LOG_WARN;
			break;
		case Rml::Log::LT_DEBUG:
			level = UNI2_LOG_DEBUG;
			break;
		default:
			level = UNI2_LOG_INFO;
			break;
		}

		char buf[512] = {};
		snprintf(buf, sizeof(buf), "GekkoNet[RmlUi]: %s", message.c_str());
		m_host->log(level, buf);
		return true;
	}
}
