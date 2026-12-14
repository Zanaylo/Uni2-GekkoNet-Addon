#pragma once

#include "Domain/ClockFilter.h"

namespace GekkoAddon::Domain
{
	class PacingPolicy
	{
	public:
		static constexpr float kHoldThresholdFrames = 0.75f;
		static constexpr float kFastThresholdFrames = 2.5f;
		static constexpr float kHistoryWindowFrames = 32.0f;
		static constexpr float kFrameMs = 1000.0f / 60.0f;
		static constexpr int kWarmupMarginFrames = 4;
		static constexpr int kFastSpacingFrames = 6;
		static constexpr int kNormalSpacingFrames = 12;

		void Reset(int rttMs = 0);
		bool Step(float framesAhead, int liveFrames);
		bool StepWithLiveRtt(float framesAhead, int liveFrames, float liveRttMs);

		int WarmupFrames() const { return m_warmupFrames; }
		float PendingCorrection() const { return m_lastPending; }
		float EstimatedOffset() const { return m_filter.OffsetFrames(); }
		float EstimatedDriftFps() const { return m_filter.DriftFramesPerSecond(); }

	private:
		static constexpr int kMaxTrackedHolds = 16;

		float ExactPendingCorrection(int tick, float rttFrames) const;
		void RecordHold(int tick);

		ClockFilter m_filter;
		float m_rttFrames = 0.0f;
		int m_warmupFrames = 0;
		int m_cooldownFrames = 0;
		int m_tick = 0;
		int m_holdTicks[kMaxTrackedHolds] = {};
		int m_holdCount = 0;
		int m_holdWrite = 0;
		float m_lastPending = 0.0f;
	};
}
