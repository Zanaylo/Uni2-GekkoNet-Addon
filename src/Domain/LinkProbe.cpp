#include "Domain/LinkProbe.h"

#include <algorithm>

namespace GekkoAddon::Domain
{
	LinkQuality WorstOf(const LinkQuality& a, const LinkQuality& b)
	{
		LinkQuality worst;
		worst.rttMs = (std::max)(a.rttMs, b.rttMs);
		worst.jitterMs = (std::max)(a.jitterMs, b.jitterMs);
		worst.samples = (std::min)(a.samples, b.samples);
		return worst;
	}

	void LinkProbe::Reset()
	{
		m_count = 0;
	}

	void LinkProbe::Add(uint32_t rttMs)
	{
		if (m_count >= kCapacity)
			return;

		m_samples[m_count++] = rttMs;
	}

	LinkQuality LinkProbe::Measure() const
	{
		if (m_count == 0)
			return {};

		uint32_t sorted[kCapacity] = {};
		std::copy(m_samples, m_samples + m_count, sorted);
		std::sort(sorted, sorted + m_count);

		const int outliers = m_count / 8;
		const uint32_t median = sorted[m_count / 2];
		const uint32_t high = sorted[m_count - 1 - outliers];

		LinkQuality link;
		link.rttMs = static_cast<int>(median);
		link.jitterMs = static_cast<int>(high - median);
		link.samples = m_count;
		return link;
	}
}
