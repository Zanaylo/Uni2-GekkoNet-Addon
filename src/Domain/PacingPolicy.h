#pragma once

#include <cstdint>

namespace GekkoAddon::Domain
{
	enum class PacingActionKind : uint8_t
	{
		None = 0,
		StallFrame,
		NudgeFrameWait
	};

	struct PacingDecision
	{
		PacingActionKind kind = PacingActionKind::None;
		double nudgeMs = 0.0;
	};

	class PacingPolicy
	{
	public:
		static constexpr float kNudgeThresholdFrames = 0.25f;
		static constexpr float kStallThresholdFrames = 1.5f;
		static constexpr uint32_t kStallCooldownMs = 250;
		static constexpr double kMaxNudgeMs = 0.35;
		static constexpr double kNudgeScaleMs = 0.22;

		static PacingDecision Evaluate(float framesAhead, uint32_t nowMs, uint32_t lastStallMs);
		static int64_t ComputeDeltaTicks(double nudgeMs, int64_t qpcFrequency);
	};
}
