#pragma once

#include <cstdint>

namespace GekkoAddon::Domain
{
	class PacketDeduplicator
	{
	public:
		enum class Path : uint8_t
		{
			Primary = 0,
			Secondary = 1
		};

		void Reset();
		uint16_t NextSequence();
		bool Accept(uint16_t seq, Path path);

		uint32_t PrimaryWins() const { return m_primaryWins; }
		uint32_t SecondaryWins() const { return m_secondaryWins; }
		uint32_t DuplicatesDropped() const { return m_duplicatesDropped; }

	private:
		static constexpr int kWindowBits = 64;

		uint16_t m_nextSendSeq = 0;
		bool m_initialized = false;
		uint16_t m_highestSeq = 0;
		uint64_t m_seenMask = 0;
		uint32_t m_primaryWins = 0;
		uint32_t m_secondaryWins = 0;
		uint32_t m_duplicatesDropped = 0;
	};
}
