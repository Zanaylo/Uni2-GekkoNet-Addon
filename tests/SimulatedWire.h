#pragma once

#include <gekkonet.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace GekkoSim
{
	struct PathImpairment
	{
		double oneWayUs = 35000.0;
		double jitterUs = 2000.0;
		double lossRate = 0.0;
		double burstStayProb = 0.5;
		double spikeProb = 0.0;
		double spikeUs = 0.0;
	};

	struct WireProfile
	{
		const char* name = "default";
		PathImpairment aToB;
		PathImpairment bToA;
		bool dualPath = false;
		PathImpairment sdrAToB;
		PathImpairment sdrBToA;
		double peerBDriftPpm = 0.0;
		double initialPhaseUs = 0.0;
		int routeShiftFrame = -1;
		PathImpairment shiftedAToB;
		PathImpairment shiftedBToA;
	};

	class DeterministicRng
	{
	public:
		explicit DeterministicRng(uint64_t seed) : m_state(seed != 0 ? seed : 0x9e3779b97f4a7c15ull) {}

		uint64_t NextU64()
		{
			uint64_t x = m_state;
			x ^= x >> 12;
			x ^= x << 25;
			x ^= x >> 27;
			m_state = x;
			return x * 0x2545F4914F6CDD1Dull;
		}

		double Uniform01()
		{
			return static_cast<double>(NextU64() >> 11) * (1.0 / 9007199254740992.0);
		}

		double Exponential(double mean)
		{
			if (mean <= 0.0)
				return 0.0;
			const double u = (std::max)(1e-12, 1.0 - Uniform01());
			return -std::log(u) * mean;
		}

	private:
		uint64_t m_state;
	};

	struct SimPacket
	{
		int64_t deliverAtUs = 0;
		int64_t sentAtUs = 0;
		uint64_t fromId = 0;
		uint64_t toId = 0;
		std::vector<uint8_t> bytes;
	};

	class SimulatedWire
	{
	public:
		explicit SimulatedWire(uint64_t seed = 0x51A0CAFEu) : m_rng(seed) {}

		void Reset(const WireProfile& profile, uint64_t seed = 0x51A0CAFEu)
		{
			m_profile = profile;
			m_rng = DeterministicRng(seed);
			m_flight.clear();
			m_inBurst[0] = false;
			m_inBurst[1] = false;
			m_inBurst[2] = false;
			m_inBurst[3] = false;
			m_shifted = false;
			m_sentPackets = 0;
			m_droppedPackets = 0;
		}

		void TriggerRouteShift()
		{
			m_shifted = true;
		}

		void Enqueue(uint64_t fromId, uint64_t toId, const void* data, size_t len, int64_t nowUs)
		{
			++m_sentPackets;
			const bool aToB = (fromId < toId);
			const PathImpairment& primary = ActivePrimary(aToB);
			const int burstSlot = aToB ? 0 : 1;

			if (!m_profile.dualPath)
			{
				EnqueueSingle(primary, burstSlot, fromId, toId, data, len, nowUs);
				return;
			}

			const PathImpairment& secondary = aToB ? m_profile.sdrAToB : m_profile.sdrBToA;
			const bool drop1 = ShouldDrop(primary, burstSlot);
			const bool drop2 = ShouldDrop(secondary, burstSlot + 2);
			if (drop1 && drop2)
			{
				++m_droppedPackets;
				return;
			}

			int64_t delayUs = INT64_MAX;
			if (!drop1)
				delayUs = (std::min)(delayUs, SampleDelayUs(primary));
			if (!drop2)
				delayUs = (std::min)(delayUs, SampleDelayUs(secondary));

			SimPacket pkt;
			pkt.sentAtUs = nowUs;
			pkt.deliverAtUs = nowUs + delayUs;
			pkt.fromId = fromId;
			pkt.toId = toId;
			pkt.bytes.assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + len);
			m_flight.push_back(std::move(pkt));
		}

		void DrainFor(uint64_t targetId, int64_t nowUs, std::vector<SimPacket>& outDelivered)
		{
			outDelivered.clear();
			std::vector<SimPacket> remaining;
			remaining.reserve(m_flight.size());

			for (SimPacket& pkt : m_flight)
			{
				if (pkt.toId == targetId && pkt.deliverAtUs <= nowUs)
					outDelivered.push_back(std::move(pkt));
				else
					remaining.push_back(std::move(pkt));
			}

			m_flight.swap(remaining);
			std::sort(outDelivered.begin(), outDelivered.end(),
				[](const SimPacket& a, const SimPacket& b) { return a.deliverAtUs < b.deliverAtUs; });
		}

		uint64_t SentPackets() const { return m_sentPackets; }
		uint64_t DroppedPackets() const { return m_droppedPackets; }

	private:
		const PathImpairment& ActivePrimary(bool aToB) const
		{
			if (m_shifted)
				return aToB ? m_profile.shiftedAToB : m_profile.shiftedBToA;

			return aToB ? m_profile.aToB : m_profile.bToA;
		}

		bool ShouldDrop(const PathImpairment& p, int burstSlot)
		{
			if (p.lossRate <= 0.0)
				return false;

			if (m_inBurst[burstSlot])
			{
				m_inBurst[burstSlot] = m_rng.Uniform01() < p.burstStayProb;
				return true;
			}

			const double enterProb = p.lossRate * (1.0 - p.burstStayProb) / (std::max)(0.05, 1.0 - p.lossRate);
			if (m_rng.Uniform01() < enterProb)
			{
				m_inBurst[burstSlot] = true;
				return true;
			}

			return false;
		}

		int64_t SampleDelayUs(const PathImpairment& p)
		{
			double delay = p.oneWayUs + m_rng.Exponential(p.jitterUs);
			if (p.spikeProb > 0.0 && m_rng.Uniform01() < p.spikeProb)
				delay += p.spikeUs;
			return static_cast<int64_t>(std::llround((std::max)(1000.0, delay)));
		}

		void EnqueueSingle(const PathImpairment& p, int burstSlot, uint64_t fromId, uint64_t toId,
			const void* data, size_t len, int64_t nowUs)
		{
			if (ShouldDrop(p, burstSlot))
			{
				++m_droppedPackets;
				return;
			}

			SimPacket pkt;
			pkt.sentAtUs = nowUs;
			pkt.deliverAtUs = nowUs + SampleDelayUs(p);
			pkt.fromId = fromId;
			pkt.toId = toId;
			pkt.bytes.assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + len);
			m_flight.push_back(std::move(pkt));
		}

		WireProfile m_profile;
		DeterministicRng m_rng;
		std::vector<SimPacket> m_flight;
		bool m_inBurst[4] = {};
		bool m_shifted = false;
		uint64_t m_sentPackets = 0;
		uint64_t m_droppedPackets = 0;
	};
}
