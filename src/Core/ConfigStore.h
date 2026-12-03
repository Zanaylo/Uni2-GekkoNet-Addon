#pragma once

#include "Core/AddonHost.h"
#include "Core/Config.h"

#include <Windows.h>

#include <cstdint>

namespace GekkoAddon::Core
{
	class ConfigStore
	{
	public:
		static constexpr uint32_t kRefreshIntervalMs = 1000;

		void Initialize(const AddonHost& host);
		void Reset();

		Config Read(const AddonHost& host) const;
		bool ReadDevUiTest(const AddonHost& host) const;
		void Save(const AddonHost& host, const Config& config);

		bool PollForExternalChange(const AddonHost& host, uint32_t nowMs, Config& outConfig);

	private:
		bool HasIniChanged();

		char m_iniPath[MAX_PATH] = {};
		FILETIME m_lastWrite = {};
		uint32_t m_lastPollMs = 0;
	};
}
