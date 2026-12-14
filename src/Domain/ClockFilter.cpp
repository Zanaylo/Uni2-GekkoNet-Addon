#include "Domain/ClockFilter.h"

#include <algorithm>

namespace GekkoAddon::Domain
{
	void ClockFilter::Reset()
	{
		m_theta = 0.0f;
		m_drift = 0.0f;
		m_p00 = 4.0f;
		m_p01 = 0.0f;
		m_p11 = 1e-5f;
		m_updates = 0;
	}

	void ClockFilter::Predict(float controlHoldFrames)
	{
		m_theta = m_theta + m_drift - controlHoldFrames;

		const float p00 = m_p00 + 2.0f * m_p01 + m_p11 + kProcessVarTheta;
		const float p01 = m_p01 + m_p11;
		const float p11 = m_p11 + kProcessVarDrift;

		m_p00 = p00;
		m_p01 = p01;
		m_p11 = p11;
	}

	void ClockFilter::ApplyControlHold(float controlHoldFrames)
	{
		m_theta -= controlHoldFrames;
	}

	void ClockFilter::Update(float measuredFramesAhead)
	{
		const float innovation = measuredFramesAhead - m_theta;
		float measureVar = kBaseMeasureVar;
		const float baseS = m_p00 + measureVar;
		if (m_updates >= 8 && innovation * innovation > kOutlierSigmaSq * baseS)
			measureVar *= kOutlierInflation;

		const float s = m_p00 + measureVar;
		const float k0 = m_p00 / s;
		const float k1 = m_p01 / s;

		m_theta += k0 * innovation;
		m_drift = std::clamp(m_drift + k1 * innovation, -kMaxDriftPerFrame, kMaxDriftPerFrame);

		const float nextP00 = (1.0f - k0) * m_p00;
		const float nextP01 = (1.0f - k0) * m_p01;
		const float nextP11 = m_p11 - k1 * m_p01;

		m_p00 = (std::max)(1e-6f, nextP00);
		m_p01 = nextP01;
		m_p11 = (std::max)(1e-10f, nextP11);
		++m_updates;
	}
}
