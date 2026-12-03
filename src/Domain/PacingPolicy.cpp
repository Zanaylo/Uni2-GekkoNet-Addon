#include "Domain/PacingPolicy.h"

#include <algorithm>

namespace GekkoAddon::Domain
{
	PacingDecision PacingPolicy::Evaluate(float framesAhead, uint32_t nowMs, uint32_t lastStallMs)
	{
		if (framesAhead < kNudgeThresholdFrames)
			return {};

		if (framesAhead >= kStallThresholdFrames)
		{
			if (nowMs - lastStallMs < kStallCooldownMs)
				return {};

			return { PacingActionKind::StallFrame, 0.0 };
		}

		const double nudgeMs = (std::min)(kMaxNudgeMs, static_cast<double>(framesAhead) * kNudgeScaleMs);
		return { PacingActionKind::NudgeFrameWait, nudgeMs };
	}

	int64_t PacingPolicy::ComputeDeltaTicks(double nudgeMs, int64_t qpcFrequency)
	{
		if (nudgeMs <= 0.0 || qpcFrequency <= 0)
			return 0;

		return static_cast<int64_t>((nudgeMs / 1000.0) * static_cast<double>(qpcFrequency));
	}
}
