#pragma once

#include <cstdint>

namespace GekkoAddon::Domain
{
	struct LinkQuality
	{
		int rttMs = 0;
		int jitterMs = 0;
		int samples = 0;
	};

	LinkQuality WorstOf(const LinkQuality& a, const LinkQuality& b);

	class LinkProbe
	{
	public:
		static constexpr int kCapacity = 16;

		void Reset();
		void Add(uint32_t rttMs);
		int Count() const { return m_count; }
		LinkQuality Measure() const;

	private:
		uint32_t m_samples[kCapacity] = {};
		int m_count = 0;
	};
}
