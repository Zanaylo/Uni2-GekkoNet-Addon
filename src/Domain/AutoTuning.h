#pragma once

#include "Domain/LinkProbe.h"

namespace GekkoAddon::Domain
{
	struct Tuning
	{
		int inputDelay = 2;
		int predictionWindow = 8;
	};

	class AutoTuning
	{
	public:
		static constexpr double kFrameMs = 1000.0 / 60.0;
		static constexpr int kRollbackBudgetFrames = 3;
		static constexpr int kMinDelay = 1;
		static constexpr int kMaxAutoDelay = 3;
		static constexpr int kMaxDelay = 4;
		static constexpr int kMaxRunahead = 8;
		static constexpr int kMaxTotalDelay = 12;
		static constexpr int kAutoMax2Delay = 2;
		static constexpr int kAutoMax2HighDelay = 3;
		static constexpr int kAutoMax2HighRttMs = 300;
		static constexpr int kAutoMax2MaxRunahead = 4;
		static constexpr int kWindowMarginFrames = 6;
		static constexpr int kMinWindow = 6;
		static constexpr int kMaxWindow = 15;

		static Tuning ForLink(const LinkQuality& link);
		static bool IsAutoDelay(int configuredDelay) { return configuredDelay < 0; }
		static int ResolveDelay(int configuredDelay, const Tuning& tuning, const LinkQuality& link = {});
		static int ResolvePredictionWindow(const LinkQuality& link, int effectiveDelay);
		static int ResolveRunahead(int configuredRunahead, const LinkQuality& link, int effectiveDelay);
		static int ResolveAutoMax2Runahead(const LinkQuality& link, int effectiveDelay);
		static int ParseDelaySetting(const char* text);
		static int ParseRunaheadSetting(const char* text);
	};
}
