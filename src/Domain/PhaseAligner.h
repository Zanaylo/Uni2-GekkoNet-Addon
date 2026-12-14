#pragma once

#include <cstdint>

namespace GekkoAddon::Domain
{
	class PhaseAligner
	{
	public:
		static constexpr double kFrameUs = 1000000.0 / 60.0;
		static constexpr int kWindowSize = 30;
		static constexpr double kMinSafetyMarginFrames = 0.12;
		static constexpr int64_t kMaxSlewNsPerFrame = 250000;

		void Reset();
		void ConfigureDisplay(double refreshHz, int refreshesPerFrame, bool isLeader);
		void AddSample(int localWasteUs, int remoteWasteUs, double jitterMs);

		int64_t StepOffsetNs();
		int64_t CurrentOffsetNs() const { return m_currentOffsetNs; }
		double LocalWasteFrames() const { return m_medianLocalWaste; }
		double RemoteWasteFrames() const { return m_medianRemoteWaste; }
		bool IsActive() const { return m_enabled && m_refreshesPerFrame >= 2; }

	private:
		static double Median(const double* values, int count);

		bool m_enabled = false;
		bool m_isLeader = false;
		int m_refreshesPerFrame = 1;
		int64_t m_slotNs = 0;

		double m_localSamples[kWindowSize] = {};
		double m_remoteSamples[kWindowSize] = {};
		int m_sampleCount = 0;
		int m_writeIndex = 0;

		double m_medianLocalWaste = 0.0;
		double m_medianRemoteWaste = 0.0;
		double m_lastJitterMs = 0.0;
		int64_t m_targetOffsetNs = 0;
		int64_t m_currentOffsetNs = 0;
		int m_cooldownFrames = 0;
	};
}
