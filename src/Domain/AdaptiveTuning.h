#pragma once

#include "Domain/AutoTuning.h"
#include "Domain/StreamingQuantile.h"

namespace GekkoAddon::Domain
{
	class AdaptiveTuning
	{
	public:
		static constexpr double kDelayHysteresisFrames = 0.45;
		static constexpr int kMinSamplesForAdapt = 12;
		static constexpr int kTailSafetyFrames = 6;

		static constexpr double kAutoMax2RttHysteresisMs = 10.0;

		void Reset(int initialDelay, int initialWindow, bool autoDelayEnabled, bool autoMax2 = false);
		void AddRttSampleMs(double rttMs);
		void NotifyStall();

		int RecommendedWindow(int currentDelay) const;
		int EvaluateRoundBoundaryDelay(int roundIndex);

		double MedianRttMs() const { return m_p50.Value(); }
		double TailP99RttMs() const { return m_p99.Value(); }
		int CurrentDelay() const { return m_currentDelay; }
		int CurrentWindow() const { return m_currentWindow; }

	private:
		StreamingQuantile m_p50{ 0.50, 120 };
		StreamingQuantile m_p99{ 0.99, 120 };
		int m_currentDelay = 2;
		int m_currentWindow = 8;
		int m_stallFloorBonus = 0;
		bool m_autoDelay = true;
		bool m_autoMax2 = false;
		int m_lastRoundIndex = -1;
		int m_samples = 0;
	};
}
