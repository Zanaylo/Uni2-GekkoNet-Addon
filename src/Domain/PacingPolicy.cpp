#include "Domain/PacingPolicy.h"

#include <algorithm>
#include <cmath>

namespace
{
	constexpr float kDriftBiasHorizonFrames = 30.0f;
	constexpr float kMaxDriftBiasFrames = 0.25f;
	constexpr float kMinSignificantDrift = 0.0004f;
	constexpr float kRttSmoothingAlpha = 0.10f;
	constexpr float kMaxPlausibleRttMs = 2000.0f;
}

namespace GekkoAddon::Domain
{
	void PacingPolicy::Reset(int rttMs)
	{
		m_filter.Reset();
		const int clampedRttMs = std::clamp(rttMs, 0, static_cast<int>(kMaxPlausibleRttMs));
		m_rttFrames = static_cast<float>(clampedRttMs) / kFrameMs;
		const float feedbackWindow = kHistoryWindowFrames + m_rttFrames;
		m_warmupFrames = static_cast<int>(std::ceil(feedbackWindow)) + kWarmupMarginFrames;
		m_cooldownFrames = 0;
		m_tick = 0;
		m_holdCount = 0;
		m_holdWrite = 0;
		m_lastPending = 0.0f;
	}

	bool PacingPolicy::Step(float framesAhead, int liveFrames)
	{
		return StepWithLiveRtt(framesAhead, liveFrames, -1.0f);
	}

	bool PacingPolicy::StepWithLiveRtt(float framesAhead, int liveFrames, float liveRttMs)
	{
		++m_tick;
		if (liveRttMs > 0.0f)
		{
			const float clampedRttMs = (std::min)(liveRttMs, kMaxPlausibleRttMs);
			const float sampleFrames = clampedRttMs / kFrameMs;
			m_rttFrames = m_rttFrames > 0.0f
				? m_rttFrames * (1.0f - kRttSmoothingAlpha) + sampleFrames * kRttSmoothingAlpha
				: sampleFrames;
		}

		m_lastPending = ExactPendingCorrection(m_tick, m_rttFrames);
		const float effectiveAhead = framesAhead - m_lastPending;

		if (liveFrames < m_warmupFrames)
			return false;

		m_filter.Predict(0.0f);
		m_filter.Update(effectiveAhead);

		if (m_cooldownFrames > 0)
		{
			--m_cooldownFrames;
			return false;
		}

		float driftBias = 0.0f;
		if (m_filter.IsPrimed() && m_filter.OffsetFrames() > 0.5f && effectiveAhead > 0.5f &&
			m_filter.DriftPerFrame() > kMinSignificantDrift)
		{
			driftBias = std::clamp(m_filter.DriftPerFrame() * kDriftBiasHorizonFrames, 0.0f, kMaxDriftBiasFrames);
		}

		const float triggerLevel = effectiveAhead + driftBias;
		if (triggerLevel < kHoldThresholdFrames)
			return false;

		if (m_filter.IsPrimed() && effectiveAhead < kFastThresholdFrames &&
			m_filter.OffsetFrames() + driftBias < kHoldThresholdFrames - 0.15f)
		{
			return false;
		}

		RecordHold(m_tick);
		m_filter.ApplyControlHold(1.0f);
		m_lastPending = ExactPendingCorrection(m_tick, m_rttFrames);
		m_cooldownFrames = effectiveAhead >= kFastThresholdFrames ? kFastSpacingFrames : kNormalSpacingFrames;
		return true;
	}

	float PacingPolicy::ExactPendingCorrection(int tick, float rttFrames) const
	{
		float pending = 0.0f;
		const float window = kHistoryWindowFrames;

		for (int i = 0; i < m_holdCount; ++i)
		{
			const float age = static_cast<float>(tick - m_holdTicks[i]);
			if (age < 0.0f || age >= window + rttFrames)
				continue;

			const float localReflected = std::clamp(age / window, 0.0f, 1.0f);
			const float remoteReflected = std::clamp((age - rttFrames) / window, 0.0f, 1.0f);
			pending += 1.0f - 0.5f * localReflected - 0.5f * remoteReflected;
		}

		return pending;
	}

	void PacingPolicy::RecordHold(int tick)
	{
		m_holdTicks[m_holdWrite] = tick;
		m_holdWrite = (m_holdWrite + 1) % kMaxTrackedHolds;
		if (m_holdCount < kMaxTrackedHolds)
			++m_holdCount;
	}
}
