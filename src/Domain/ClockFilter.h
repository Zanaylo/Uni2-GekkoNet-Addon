#pragma once

namespace GekkoAddon::Domain
{
	class ClockFilter
	{
	public:
		static constexpr float kMaxDriftPerFrame = 0.005f;
		static constexpr float kOutlierSigmaSq = 9.0f;

		void Reset();
		void Predict(float controlHoldFrames);
		void ApplyControlHold(float controlHoldFrames);
		void Update(float measuredFramesAhead);

		float OffsetFrames() const { return m_theta; }
		float DriftPerFrame() const { return m_drift; }
		float DriftFramesPerSecond() const { return m_drift * 60.0f; }
		bool IsPrimed() const { return m_updates >= 120; }

	private:
		static constexpr float kProcessVarTheta = 1e-4f;
		static constexpr float kProcessVarDrift = 1e-9f;
		static constexpr float kBaseMeasureVar = 0.20f;
		static constexpr float kOutlierInflation = 16.0f;

		float m_theta = 0.0f;
		float m_drift = 0.0f;
		float m_p00 = 4.0f;
		float m_p01 = 0.0f;
		float m_p11 = 1e-5f;
		int m_updates = 0;
	};
}
