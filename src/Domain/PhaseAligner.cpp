#include "Domain/PhaseAligner.h"

#include <algorithm>
#include <cmath>

namespace
{
	constexpr int64_t kFrameNs = 16666667;
	constexpr int kSlotChangeCooldown = 48;
}

namespace GekkoAddon::Domain
{
	void PhaseAligner::Reset()
	{
		m_sampleCount = 0;
		m_writeIndex = 0;
		m_medianLocalWaste = 0.0;
		m_medianRemoteWaste = 0.0;
		m_lastJitterMs = 0.0;
		m_targetOffsetNs = 0;
		m_currentOffsetNs = 0;
		m_cooldownFrames = 0;
	}

	void PhaseAligner::ConfigureDisplay(double refreshHz, int refreshesPerFrame, bool isLeader)
	{
		m_isLeader = isLeader;
		m_refreshesPerFrame = (std::max)(1, refreshesPerFrame);
		m_enabled = refreshHz >= 110.0 && m_refreshesPerFrame >= 2;
		m_slotNs = m_enabled ? (kFrameNs / m_refreshesPerFrame) : 0;
		if (!m_enabled)
		{
			m_targetOffsetNs = 0;
			m_currentOffsetNs = 0;
		}
	}

	void PhaseAligner::AddSample(int localWasteUs, int remoteWasteUs, double jitterMs)
	{
		const double localF = std::clamp(static_cast<double>(localWasteUs) / kFrameUs, 0.0, 1.0);
		const double remoteF = std::clamp(static_cast<double>(remoteWasteUs) / kFrameUs, 0.0, 1.0);

		m_localSamples[m_writeIndex] = localF;
		m_remoteSamples[m_writeIndex] = remoteF;
		m_writeIndex = (m_writeIndex + 1) % kWindowSize;
		if (m_sampleCount < kWindowSize)
			++m_sampleCount;

		m_lastJitterMs = (std::max)(0.0, jitterMs);
		if (m_sampleCount < kWindowSize)
			return;

		m_medianLocalWaste = Median(m_localSamples, m_sampleCount);
		m_medianRemoteWaste = Median(m_remoteSamples, m_sampleCount);

		if (!IsActive() || !m_isLeader)
			return;

		const double combinedWaste = m_medianLocalWaste + m_medianRemoteWaste;
		const double jitterFrames = m_lastJitterMs / (kFrameUs / 1000.0);
		// Only shift phase when combined quantization waste exceeds 1 full frame plus jitter headroom.
		const double recoverable = combinedWaste - 1.0;
		if (recoverable < jitterFrames + kMinSafetyMarginFrames)
			return;

		if (m_cooldownFrames > 0)
			return;

		const double rawShift = (1.0 - m_medianLocalWaste + m_medianRemoteWaste) * 0.5;
		const double deltaFrames = rawShift - std::round(rawShift);
		const int64_t deltaNs = static_cast<int64_t>(std::llround(deltaFrames * static_cast<double>(kFrameNs)));

		if (m_slotNs > 0)
		{
			int64_t candidateNs = m_targetOffsetNs + deltaNs;
			while (candidateNs > kFrameNs / 2)
				candidateNs -= kFrameNs;
			while (candidateNs < -kFrameNs / 2)
				candidateNs += kFrameNs;

			const int64_t snappedSlots = static_cast<int64_t>(
				std::llround(static_cast<double>(candidateNs) / static_cast<double>(m_slotNs)));
			const int64_t snappedNs = std::clamp(snappedSlots * m_slotNs, -kFrameNs / 2, kFrameNs / 2);
			if (snappedNs != m_targetOffsetNs)
			{
				m_targetOffsetNs = snappedNs;
				m_cooldownFrames = kSlotChangeCooldown;
			}
		}
	}

	int64_t PhaseAligner::StepOffsetNs()
	{
		if (m_cooldownFrames > 0)
			--m_cooldownFrames;

		if (!IsActive())
		{
			m_currentOffsetNs = 0;
			return 0;
		}

		const int64_t delta = m_targetOffsetNs - m_currentOffsetNs;
		const int64_t step = std::clamp(delta, -kMaxSlewNsPerFrame, kMaxSlewNsPerFrame);
		m_currentOffsetNs += step;
		return m_currentOffsetNs;
	}

	double PhaseAligner::Median(const double* values, int count)
	{
		double sorted[kWindowSize] = {};
		const int n = std::clamp(count, 1, kWindowSize);
		std::copy(values, values + n, sorted);
		std::sort(sorted, sorted + n);
		return sorted[n / 2];
	}
}
