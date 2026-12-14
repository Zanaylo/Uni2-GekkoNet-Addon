#include "Domain/MicroProfiler.h"

#include <algorithm>
#include <cmath>

namespace
{
	constexpr uint32_t kBucketEdgesUs[32] = {
		25, 50, 75, 100, 125, 150, 175, 200,
		250, 300, 350, 400, 500, 600, 750, 900,
		1100, 1300, 1600, 2000, 2500, 3000, 4000, 5000,
		6500, 8000, 10000, 13000, 16667, 25000, 40000, 100000
	};
	constexpr uint32_t kMinSamplesForStride = 32;
}

namespace GekkoAddon::Domain
{
	void MicroStat::Reset()
	{
		m_count = 0;
		m_sumUs = 0;
		m_minUs = UINT32_MAX;
		m_maxUs = 0;
		std::fill(m_buckets, m_buckets + kBucketCount, 0u);
	}

	void MicroStat::Add(uint32_t valueUs)
	{
		++m_count;
		m_sumUs += valueUs;
		if (valueUs < m_minUs)
			m_minUs = valueUs;
		if (valueUs > m_maxUs)
			m_maxUs = valueUs;
		++m_buckets[BucketFor(valueUs)];
	}

	double MicroStat::MeanUs() const
	{
		if (m_count == 0)
			return 0.0;

		return static_cast<double>(m_sumUs) / static_cast<double>(m_count);
	}

	uint32_t MicroStat::PercentileUs(double fraction) const
	{
		if (m_count == 0)
			return 0;

		const double clamped = std::clamp(fraction, 0.0, 1.0);
		const uint32_t target = static_cast<uint32_t>(std::ceil(clamped * static_cast<double>(m_count)));
		const uint32_t rank = (std::max)(1u, target);

		uint32_t seen = 0;
		for (int i = 0; i < kBucketCount; ++i)
		{
			seen += m_buckets[i];
			if (seen >= rank)
				return (std::min)(BucketUpperUs(i), m_maxUs);
		}

		return m_maxUs;
	}

	int MicroStat::BucketFor(uint32_t valueUs)
	{
		for (int i = 0; i < kBucketCount - 1; ++i)
		{
			if (valueUs <= kBucketEdgesUs[i])
				return i;
		}
		return kBucketCount - 1;
	}

	uint32_t MicroStat::BucketUpperUs(int bucket)
	{
		const int idx = std::clamp(bucket, 0, kBucketCount - 1);
		return kBucketEdgesUs[idx];
	}

	void SessionProfile::Reset()
	{
		saveUs.Reset();
		loadUs.Reset();
		advanceUs.Reset();
		tickUs.Reset();
		phaseWasteUs.Reset();
	}

	int SessionProfile::RecommendedSaveStride(int rollbackFrames, int maxStride) const
	{
		if (rollbackFrames <= 0)
			return RecommendedSaveStrideForRate(0.05, maxStride);

		return RecommendedSaveStrideForRate(0.15, maxStride);
	}

	int SessionProfile::RecommendedSaveStrideForRate(double rollbacksPerFrame, int maxStride) const
	{
		const int cap = (std::max)(1, maxStride);
		if (saveUs.Count() < kMinSamplesForStride || advanceUs.Count() < kMinSamplesForStride)
			return (std::min)(3, cap);

		constexpr double kMaxExtraSpikeUs = 2500.0;
		const double saveCost = saveUs.MeanUs();
		const double simCost = (std::max)(1.0, advanceUs.MeanUs());
		const double rate = std::clamp(rollbacksPerFrame, 0.01, 1.0);

		int bestStride = 1;
		double bestCost = saveCost;
		for (int s = 2; s <= cap; ++s)
		{
			if (static_cast<double>(s - 1) * simCost > kMaxExtraSpikeUs)
				break;

			const double cost = saveCost / static_cast<double>(s) +
				rate * 0.5 * static_cast<double>(s - 1) * simCost;
			if (cost < bestCost)
			{
				bestCost = cost;
				bestStride = s;
			}
		}

		return bestStride;
	}
}
