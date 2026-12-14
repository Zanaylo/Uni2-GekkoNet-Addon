#include "Domain/AdaptiveTuning.h"

#include <algorithm>
#include <cmath>

namespace GekkoAddon::Domain
{
	void AdaptiveTuning::Reset(int initialDelay, int initialWindow, bool autoDelayEnabled)
	{
		m_p50.Reset();
		m_p99.Reset();
		m_currentDelay = std::clamp(initialDelay, 0, AutoTuning::kMaxDelay);
		m_currentWindow = std::clamp(initialWindow, AutoTuning::kMinWindow, AutoTuning::kMaxWindow);
		m_stallFloorBonus = 0;
		m_autoDelay = autoDelayEnabled;
		m_lastRoundIndex = -1;
		m_samples = 0;
	}

	void AdaptiveTuning::NotifyStall()
	{
		if (m_stallFloorBonus < 4)
			m_stallFloorBonus = (std::min)(4, m_stallFloorBonus + 2);
		m_currentWindow = std::clamp(m_currentWindow + 2, AutoTuning::kMinWindow, AutoTuning::kMaxWindow);
	}

	void AdaptiveTuning::AddRttSampleMs(double rttMs)
	{
		if (rttMs <= 0.0 || rttMs > 2000.0)
			return;

		m_p50.Add(rttMs);
		m_p99.Add(rttMs);
		++m_samples;
	}

	int AdaptiveTuning::RecommendedWindow(int currentDelay) const
	{
		if (m_samples < kMinSamplesForAdapt)
			return m_currentWindow;

		const double p99OneWayFrames = (m_p99.Value() / 2.0) / AutoTuning::kFrameMs;
		const int needed = static_cast<int>(std::ceil(p99OneWayFrames)) - currentDelay +
			kTailSafetyFrames + m_stallFloorBonus;
		return std::clamp(needed, AutoTuning::kMinWindow, AutoTuning::kMaxWindow);
	}

	int AdaptiveTuning::EvaluateRoundBoundaryDelay(int roundIndex)
	{
		if (m_lastRoundIndex < 0)
		{
			m_lastRoundIndex = roundIndex;
			return m_currentDelay;
		}

		if (!m_autoDelay || m_samples < kMinSamplesForAdapt || roundIndex <= m_lastRoundIndex)
			return m_currentDelay;

		m_lastRoundIndex = roundIndex;

		const double p50OneWay = (m_p50.Value() / 2.0) / AutoTuning::kFrameMs;
		const double jitterMs = (std::max)(0.0, m_p99.Value() - m_p50.Value());
		const double effectiveOneWay = p50OneWay + (jitterMs * 0.25) / AutoTuning::kFrameMs;
		const double idealDelay = effectiveOneWay - static_cast<double>(AutoTuning::kRollbackBudgetFrames);

		if (idealDelay > static_cast<double>(m_currentDelay) + kDelayHysteresisFrames)
		{
			m_currentDelay = std::clamp(m_currentDelay + 1, AutoTuning::kMinDelay, AutoTuning::kMaxAutoDelay);
		}
		else if (idealDelay < static_cast<double>(m_currentDelay) - (1.0 + kDelayHysteresisFrames))
		{
			m_currentDelay = std::clamp(m_currentDelay - 1, AutoTuning::kMinDelay, AutoTuning::kMaxAutoDelay);
		}

		m_currentWindow = RecommendedWindow(m_currentDelay);
		return m_currentDelay;
	}
}
