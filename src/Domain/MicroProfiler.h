#pragma once

#include <cstdint>

namespace GekkoAddon::Domain
{
	class MicroStat
	{
	public:
		void Reset();
		void Add(uint32_t valueUs);

		uint32_t Count() const { return m_count; }
		uint32_t MinUs() const { return m_count > 0 ? m_minUs : 0; }
		uint32_t MaxUs() const { return m_maxUs; }
		double MeanUs() const;
		uint32_t PercentileUs(double fraction) const;

	private:
		static constexpr int kBucketCount = 32;

		static int BucketFor(uint32_t valueUs);
		static uint32_t BucketUpperUs(int bucket);

		uint32_t m_count = 0;
		uint64_t m_sumUs = 0;
		uint32_t m_minUs = UINT32_MAX;
		uint32_t m_maxUs = 0;
		uint32_t m_buckets[kBucketCount] = {};
	};

	struct SessionProfile
	{
		MicroStat saveUs;
		MicroStat loadUs;
		MicroStat advanceUs;
		MicroStat tickUs;
		MicroStat phaseWasteUs;

		void Reset();
		int RecommendedSaveStride(int rollbackFrames, int maxStride = 4) const;
		int RecommendedSaveStrideForRate(double rollbacksPerFrame, int maxStride = 4) const;
	};
}
