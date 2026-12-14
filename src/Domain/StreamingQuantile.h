#pragma once

namespace GekkoAddon::Domain
{
	class StreamingQuantile
	{
	public:
		explicit StreamingQuantile(double quantile = 0.5, int windowSamples = 300);

		void Reset();
		void Add(double value);

		bool Ready() const { return m_count > 0; }
		int Count() const { return m_count; }
		double Value() const;

	private:
		double Parabolic(int i, int d) const;
		double Linear(int i, int d) const;

		double m_p = 0.5;
		int m_windowSamples = 300;
		int m_count = 0;
		double m_q[5] = {};
		int m_n[5] = {};
		double m_np[5] = {};
		double m_dn[5] = {};
		double m_lastWindowEstimate = 0.0;
		bool m_hasPreviousWindow = false;
	};
}
