#include "Core/ConfigStore.h"

#include <cstdio>

namespace GekkoAddon::Core
{
	void ConfigStore::Initialize(const AddonHost& host)
	{
		Reset();
		m_lastPollMs = GetTickCount();

		const char* const root = host.ModRootDir();
		if (root == nullptr || root[0] == '\0')
			return;

		snprintf(m_iniPath, sizeof(m_iniPath), "%s\\Config\\Mod.ini", root);
		HasIniChanged();
	}

	void ConfigStore::Reset()
	{
		m_iniPath[0] = '\0';
		m_lastWrite = {};
		m_lastPollMs = 0;
	}

	Config ConfigStore::Read(const AddonHost& host) const
	{
		Config cfg = {};
		cfg.enabled = host.GetConfigInt(kConfigSection, kKeyEnabled, 1) != 0;
		cfg.showToast = host.GetConfigInt(kConfigSection, kKeyShowToast, 1) != 0;
		return cfg;
	}

	bool ConfigStore::ReadDevUiTest(const AddonHost& host) const
	{
		return host.GetConfigInt(kConfigSection, kKeyDevUiTest, 0) != 0;
	}

	void ConfigStore::Save(const AddonHost& host, const Config& config)
	{
		host.SetConfigInt(kConfigSection, kKeyEnabled, config.enabled ? 1 : 0);
		host.SetConfigInt(kConfigSection, kKeyShowToast, config.showToast ? 1 : 0);
		HasIniChanged();
	}

	bool ConfigStore::PollForExternalChange(const AddonHost& host, uint32_t nowMs, Config& outConfig)
	{
		if (nowMs - m_lastPollMs < kRefreshIntervalMs)
			return false;

		m_lastPollMs = nowMs;

		if (!HasIniChanged())
			return false;

		outConfig = Read(host);
		return true;
	}

	bool ConfigStore::HasIniChanged()
	{
		if (m_iniPath[0] == '\0')
			return true;

		WIN32_FILE_ATTRIBUTE_DATA data = {};
		if (!GetFileAttributesExA(m_iniPath, GetFileExInfoStandard, &data))
			return false;

		if (data.ftLastWriteTime.dwLowDateTime == m_lastWrite.dwLowDateTime &&
			data.ftLastWriteTime.dwHighDateTime == m_lastWrite.dwHighDateTime)
		{
			return false;
		}

		m_lastWrite = data.ftLastWriteTime;
		return true;
	}
}
