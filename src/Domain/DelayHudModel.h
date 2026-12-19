#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>

namespace GekkoAddon::Domain::DelayHudModel
{
	struct ChoiceEntry
	{
		const char* configValue;
		const char* displayLabel;
		bool isAuto;
	};

	inline constexpr ChoiceEntry kDelayChoices[] = {
		{ "Auto", "Auto", true },
		{ "Auto (max 2F)", "Auto 2F", true },
		{ "0", "0F", false },
		{ "1", "1F", false },
		{ "2", "2F", false },
		{ "3", "3F", false },
		{ "4", "4F", false }
	};
	inline constexpr int kDelayChoiceCount = static_cast<int>(sizeof(kDelayChoices) / sizeof(kDelayChoices[0]));

	inline constexpr ChoiceEntry kRunaheadChoices[] = {
		{ "Auto", "Auto", true },
		{ "0", "0F", false },
		{ "1", "1F", false },
		{ "2", "2F", false },
		{ "3", "3F", false },
		{ "4", "4F", false },
		{ "5", "5F", false },
		{ "6", "6F", false },
		{ "7", "7F", false },
		{ "8", "8F", false }
	};
	inline constexpr int kRunaheadChoiceCount =
		static_cast<int>(sizeof(kRunaheadChoices) / sizeof(kRunaheadChoices[0]));

	inline int DelayIndexFromSetting(const char* setting)
	{
		if (setting == nullptr || setting[0] == '\0')
			return 0;

		for (int i = 0; i < kDelayChoiceCount; ++i)
		{
			if (_stricmp(setting, kDelayChoices[i].configValue) == 0)
				return i;
		}
		return 0;
	}

	inline int RunaheadIndexFromSetting(const char* setting)
	{
		if (setting == nullptr || setting[0] == '\0')
			return 0;

		for (int i = 0; i < kRunaheadChoiceCount; ++i)
		{
			if (_stricmp(setting, kRunaheadChoices[i].configValue) == 0)
				return i;
		}
		return 0;
	}

	inline int StepDelayIndex(int current, int delta)
	{
		return std::clamp(current + delta, 0, kDelayChoiceCount - 1);
	}

	inline int StepRunaheadIndex(int current, int delta)
	{
		return std::clamp(current + delta, 0, kRunaheadChoiceCount - 1);
	}

	inline const char* DelaySettingAt(int index)
	{
		return kDelayChoices[std::clamp(index, 0, kDelayChoiceCount - 1)].configValue;
	}

	inline const char* RunaheadSettingAt(int index)
	{
		return kRunaheadChoices[std::clamp(index, 0, kRunaheadChoiceCount - 1)].configValue;
	}

	inline size_t LeadingFrameUnitLength(const char* suffix)
	{
		if (suffix == nullptr || suffix[0] == '\0')
			return 0;

		// Shift-JIS "フレーム" (frame unit in Japanese UI).
		static constexpr unsigned char kJpFrame[] = { 0x83, 0x74, 0x83, 0x8C, 0x81, 0x5B, 0x83, 0x80 };
		if (std::strlen(suffix) >= sizeof(kJpFrame) && std::memcmp(suffix, kJpFrame, sizeof(kJpFrame)) == 0)
			return sizeof(kJpFrame);

		size_t leadSpaces = 0;
		while (suffix[leadSpaces] == ' ')
			++leadSpaces;

		const char* const word = suffix + leadSpaces;
		if ((word[0] == 'F' || word[0] == 'f') && (word[1] == '\0' || word[1] == ' ' || word[1] == ')'))
			return leadSpaces + 1;

		static constexpr const char* kEnglishUnits[] = { "frames", "frame(s)", "frame", "frm" };
		for (const char* unit : kEnglishUnits)
		{
			const size_t len = std::strlen(unit);
			if (_strnicmp(word, unit, len) == 0 && (word[len] == '\0' || word[len] == ' ' || word[len] == ')'))
				return leadSpaces + len;
		}

		return 0;
	}

	inline bool FormatDelayBarWithPattern(const char* prefix, const char* suffix, int delayIndex, int runaheadIndex,
		const char* pattern, char* outBuf, size_t outSize)
	{
		if (outBuf == nullptr || outSize == 0 || pattern == nullptr)
			return false;

		const char* const safePrefix = prefix != nullptr ? prefix : "";
		const char* const safeSuffix = suffix != nullptr ? suffix : "";
		const ChoiceEntry& delay = kDelayChoices[std::clamp(delayIndex, 0, kDelayChoiceCount - 1)];
		const ChoiceEntry& runahead = kRunaheadChoices[std::clamp(runaheadIndex, 0, kRunaheadChoiceCount - 1)];

		const char* const l2Tag = std::strstr(safePrefix, "%L2%");
		const size_t headLen = l2Tag != nullptr ? static_cast<size_t>(l2Tag - safePrefix) : 0;

		size_t skipSuffix = LeadingFrameUnitLength(safeSuffix);
		if (safeSuffix[skipSuffix] == ')')
			++skipSuffix;
		// Shift-JIS full-width closing parenthesis "）".
		else if (static_cast<unsigned char>(safeSuffix[skipSuffix]) == 0x81 &&
			static_cast<unsigned char>(safeSuffix[skipSuffix + 1]) == 0x6A)
		{
			skipSuffix += 2;
		}
		const char* const trailing = safeSuffix + skipSuffix;

		const int written = std::snprintf(outBuf, outSize, pattern,
			static_cast<int>(headLen), safePrefix, delay.displayLabel, runahead.displayLabel, trailing);
		return written >= 0 && static_cast<size_t>(written) < outSize;
	}

	inline bool FormatDelayBar(const char* prefix, const char* suffix, int delayIndex, int runaheadIndex,
		char* outBuf, size_t outSize)
	{
		return FormatDelayBarWithPattern(prefix, suffix, delayIndex, runaheadIndex,
			"%.*s%%L2%%+%%DPAD_H%% Delay(%s) | %%L2%%+%%DPAD_V%% RH(%s)%s", outBuf, outSize);
	}

	inline bool FormatRematchDelayBar(const char* prefix, const char* suffix, int delayIndex, int runaheadIndex,
		char* outBuf, size_t outSize)
	{
		return FormatDelayBarWithPattern(prefix, suffix, delayIndex, runaheadIndex,
			"%.*s%%L2%%+%%DPAD_H%% D:%s %%DPAD_V%% RH:%s%s", outBuf, outSize);
	}
}
