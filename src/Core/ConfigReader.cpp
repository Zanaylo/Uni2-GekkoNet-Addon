#include "Core/ConfigReader.h"

#include "Domain/AutoTuning.h"

#include <algorithm>
#include <cstring>

namespace
{
	constexpr const char* kAutoChoice = "Auto";
	constexpr const char* kDefaultRunaheadChoice = kAutoChoice;
	constexpr const char* kDefaultTransportChoice = "Dual";
#ifdef GEKKONET_ENABLE_LOOPBACK
	constexpr const char* kDefaultLoopbackChoice = "Off";
#endif
	constexpr size_t kChoiceBytes = 24;

	int ParseSaveStride(const char* text)
	{
		if (text == nullptr || _stricmp(text, kAutoChoice) == 0)
			return GekkoAddon::Core::kAutoSaveStride;

		if (text[0] >= '1' && text[0] <= '4' && text[1] == '\0')
			return text[0] - '0';

		return GekkoAddon::Core::kDefaultSaveStride;
	}

	GekkoAddon::Core::TransportMode ParseTransport(const char* text)
	{
		if (text == nullptr)
			return GekkoAddon::Core::TransportMode::Dual;

		if (_stricmp(text, "SDR") == 0)
			return GekkoAddon::Core::TransportMode::Sdr;

		if (_stricmp(text, "Legacy") == 0)
			return GekkoAddon::Core::TransportMode::Legacy;

		return GekkoAddon::Core::TransportMode::Dual;
	}

#ifdef GEKKONET_ENABLE_LOOPBACK
	GekkoAddon::Core::LoopbackMode ParseLoopback(const char* text)
	{
		if (text == nullptr)
			return GekkoAddon::Core::LoopbackMode::Off;

		if (_stricmp(text, "Player") == 0 || strcmp(text, "1") == 0)
			return GekkoAddon::Core::LoopbackMode::Player;

		if (_stricmp(text, "SpectateHost") == 0 || strcmp(text, "2") == 0)
			return GekkoAddon::Core::LoopbackMode::SpectateHost;

		if (_stricmp(text, "SpectateViewer") == 0 || strcmp(text, "3") == 0)
			return GekkoAddon::Core::LoopbackMode::SpectateViewer;

		return GekkoAddon::Core::LoopbackMode::Off;
	}
#endif
}

namespace GekkoAddon::Core::ConfigReader
{
	Config Read(const AddonHost& host)
	{
		Config config;
		config.enabled = host.GetConfigInt(kConfigSection, kKeyEnabled, 1) != 0;
		config.phaseAlign = host.GetConfigInt(kConfigSection, kKeyPhaseAlign, 1) != 0;
		config.roundDelayAdapt = host.GetConfigInt(kConfigSection, kKeyRoundDelayAdapt, 1) != 0;
		config.showReadout = host.GetConfigInt(kConfigSection, kKeyShowReadout, 1) != 0;
		config.showToast = host.GetConfigInt(kConfigSection, kKeyShowToast, 1) != 0;

		char text[kChoiceBytes] = {};
		if (host.GetConfigString(kConfigSection, kKeySaveStride, kAutoChoice, text, sizeof(text)))
			config.saveStride = ParseSaveStride(text);
		else
			config.saveStride = std::clamp(host.GetConfigInt(kConfigSection, kKeySaveStride, kDefaultSaveStride), 0, 4);
		if (host.GetConfigString(kConfigSection, kKeyInputDelay, kAutoChoice, text, sizeof(text)))
			config.inputDelay = Domain::AutoTuning::ParseDelaySetting(text);

		if (host.GetConfigString(kConfigSection, kKeyRunahead, kDefaultRunaheadChoice, text, sizeof(text)))
		{
			config.runaheadAuto = _stricmp(text, kAutoChoice) == 0;
			config.runahead = Domain::AutoTuning::ParseRunaheadSetting(text);
		}

		if (host.GetConfigString(kConfigSection, kKeyTransportMode, kDefaultTransportChoice, text, sizeof(text)))
			config.transportMode = ParseTransport(text);

#ifdef GEKKONET_ENABLE_LOOPBACK
		if (host.GetConfigString(kConfigSection, kKeyLoopbackTest, kDefaultLoopbackChoice, text, sizeof(text)))
			config.loopbackMode = ParseLoopback(text);

		config.loopbackRttMs = std::clamp(host.GetConfigInt(kConfigSection, kKeyLoopbackRttMs, 150), 10, 500);
		config.loopbackJitterMs = std::clamp(host.GetConfigInt(kConfigSection, kKeyLoopbackJitterMs, 10), 0, 100);
		config.loopbackLossPct = std::clamp(host.GetConfigInt(kConfigSection, kKeyLoopbackLossPct, 1), 0, 25);
		config.loopbackDriftPpm = std::clamp(host.GetConfigInt(kConfigSection, kKeyLoopbackDriftPpm, 0), -5000, 5000);
#endif
		return config;
	}
}
