#include "Domain/AutoTuning.h"

#include "Core/Config.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace
{
	constexpr double kRoundingSlack = 1e-6;

	int CeilFrames(double frames)
	{
		return static_cast<int>(std::ceil(frames - kRoundingSlack));
	}
	int OneWayFrames(const GekkoAddon::Domain::LinkQuality& link)
	{
		const double oneWayMs = (link.rttMs + link.jitterMs) / 2.0;
		return (std::max)(0, CeilFrames(oneWayMs / GekkoAddon::Domain::AutoTuning::kFrameMs));
	}
}

namespace GekkoAddon::Domain
{
	Tuning AutoTuning::ForLink(const LinkQuality& link)
	{
		if (link.samples <= 0)
			return {};

		const int oneWayFrames = OneWayFrames(link);

		Tuning tuning;
		tuning.inputDelay = std::clamp(oneWayFrames - kRollbackBudgetFrames, kMinDelay, kMaxAutoDelay);
		tuning.predictionWindow = ResolvePredictionWindow(link, tuning.inputDelay);
		return tuning;
	}

	int AutoTuning::ResolveDelay(int configuredDelay, const Tuning& tuning, const LinkQuality& link)
	{
		if (configuredDelay == Core::kAutoMax2InputDelay)
		{
			if (link.samples > 0 && link.rttMs > kAutoMax2HighRttMs)
				return kAutoMax2HighDelay;

			return (std::min)(tuning.inputDelay, kAutoMax2Delay);
		}

		if (configuredDelay < 0)
			return tuning.inputDelay;

		return (std::min)(configuredDelay, kMaxDelay);
	}

	int AutoTuning::ResolvePredictionWindow(const LinkQuality& link, int effectiveDelay)
	{
		if (link.samples <= 0)
			return Tuning{}.predictionWindow;

		return std::clamp(OneWayFrames(link) - effectiveDelay + kWindowMarginFrames, kMinWindow, kMaxWindow);
	}

	int AutoTuning::ResolveRunahead(int configuredRunahead, const LinkQuality& link, int effectiveDelay)
	{
		if (configuredRunahead <= 0 || link.samples <= 0)
			return 0;

		const int extraNeeded = (std::max)(0, OneWayFrames(link) - effectiveDelay);
		const int delayHeadroom = (std::max)(0, kMaxTotalDelay - effectiveDelay);
		return (std::min)({ configuredRunahead, kMaxRunahead, extraNeeded, delayHeadroom });
	}

	int AutoTuning::ResolveAutoMax2Runahead(const LinkQuality& link, int effectiveDelay)
	{
		if (link.samples <= 0)
			return 0;

		const int extraNeeded = (std::max)(0, OneWayFrames(link) - effectiveDelay);
		const int delayHeadroom = (std::max)(0, kMaxTotalDelay - effectiveDelay);
		return (std::min)({ extraNeeded, kAutoMax2MaxRunahead, delayHeadroom });
	}

	int AutoTuning::ParseDelaySetting(const char* text)
	{
		if (text == nullptr)
			return Core::kAutoInputDelay;

		if (_stricmp(text, "Auto (max 2F)") == 0)
			return Core::kAutoMax2InputDelay;

		if (text[0] < '0' || text[0] > '9' || text[1] != '\0')
			return Core::kAutoInputDelay;

		const int value = text[0] - '0';
		return value <= kMaxDelay ? value : Core::kAutoInputDelay;
	}

	int AutoTuning::ParseRunaheadSetting(const char* text)
	{
		if (text == nullptr || text[0] < '0' || text[0] > '9' || text[1] != '\0')
			return Core::kDefaultRunahead;

		const int value = text[0] - '0';
		return value <= kMaxRunahead ? value : Core::kDefaultRunahead;
	}
}
