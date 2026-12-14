#include "Domain/StreamingQuantile.h"

#include <algorithm>
#include <cmath>

namespace GekkoAddon::Domain
{
	StreamingQuantile::StreamingQuantile(double quantile, int windowSamples)
		: m_p(std::clamp(quantile, 0.01, 0.99))
		, m_windowSamples(windowSamples <= 0 ? 0 : (std::max)(20, windowSamples))
	{
		Reset();
	}

	void StreamingQuantile::Reset()
	{
		m_count = 0;
		m_hasPreviousWindow = false;
		m_lastWindowEstimate = 0.0;
		for (int i = 0; i < 5; ++i)
		{
			m_q[i] = 0.0;
			m_n[i] = i + 1;
			m_np[i] = 0.0;
			m_dn[i] = 0.0;
		}
	}

	void StreamingQuantile::Add(double value)
	{
		if (m_windowSamples > 0 && m_count >= m_windowSamples)
		{
			m_lastWindowEstimate = Value();
			m_hasPreviousWindow = true;
			m_count = 0;
		}

		if (m_count < 5)
		{
			m_q[m_count++] = value;
			if (m_count == 5)
			{
				std::sort(m_q, m_q + 5);
				for (int i = 0; i < 5; ++i)
					m_n[i] = i + 1;

				m_np[0] = 1.0;
				m_np[1] = 1.0 + 2.0 * m_p;
				m_np[2] = 1.0 + 4.0 * m_p;
				m_np[3] = 3.0 + 2.0 * m_p;
				m_np[4] = 5.0;

				m_dn[0] = 0.0;
				m_dn[1] = m_p / 2.0;
				m_dn[2] = m_p;
				m_dn[3] = (1.0 + m_p) / 2.0;
				m_dn[4] = 1.0;
			}
			return;
		}

		int k = 0;
		if (value < m_q[0])
		{
			m_q[0] = value;
			k = 0;
		}
		else if (value >= m_q[4])
		{
			m_q[4] = value;
			k = 3;
		}
		else
		{
			for (int i = 0; i < 4; ++i)
			{
				if (value >= m_q[i] && value < m_q[i + 1])
				{
					k = i;
					break;
				}
			}
		}

		for (int i = k + 1; i < 5; ++i)
			++m_n[i];

		for (int i = 0; i < 5; ++i)
			m_np[i] += m_dn[i];

		for (int i = 1; i <= 3; ++i)
		{
			const double d = m_np[i] - static_cast<double>(m_n[i]);
			if ((d >= 1.0 && m_n[i + 1] - m_n[i] > 1) || (d <= -1.0 && m_n[i - 1] - m_n[i] < -1))
			{
				const int step = d >= 0.0 ? 1 : -1;
				const double qParabolic = Parabolic(i, step);
				m_q[i] = (m_q[i - 1] < qParabolic && qParabolic < m_q[i + 1]) ? qParabolic : Linear(i, step);
				m_n[i] += step;
			}
		}

		++m_count;
	}

	double StreamingQuantile::Value() const
	{
		if (m_count == 0)
			return m_hasPreviousWindow ? m_lastWindowEstimate : 0.0;

		if (m_count < 5)
		{
			if (m_hasPreviousWindow)
				return m_lastWindowEstimate;

			double sorted[5] = {};
			std::copy(m_q, m_q + m_count, sorted);
			std::sort(sorted, sorted + m_count);
			const int idx = std::clamp(static_cast<int>(std::lround(m_p * static_cast<double>(m_count - 1))), 0, m_count - 1);
			return sorted[idx];
		}

		if (m_hasPreviousWindow && m_count < 30)
		{
			const double weight = static_cast<double>(m_count) / 30.0;
			return m_lastWindowEstimate * (1.0 - weight) + m_q[2] * weight;
		}

		return m_q[2];
	}

	double StreamingQuantile::Parabolic(int i, int d) const
	{
		const double dd = static_cast<double>(d);
		const double span = static_cast<double>(m_n[i + 1] - m_n[i - 1]);
		const double left = (static_cast<double>(m_n[i] - m_n[i - 1]) + dd) * (m_q[i + 1] - m_q[i]) /
			static_cast<double>(m_n[i + 1] - m_n[i]);
		const double right = (static_cast<double>(m_n[i + 1] - m_n[i]) - dd) * (m_q[i] - m_q[i - 1]) /
			static_cast<double>(m_n[i] - m_n[i - 1]);
		return m_q[i] + (dd / span) * (left + right);
	}

	double StreamingQuantile::Linear(int i, int d) const
	{
		return m_q[i] + static_cast<double>(d) * (m_q[i + d] - m_q[i]) /
			static_cast<double>(m_n[i + d] - m_n[i]);
	}
}
