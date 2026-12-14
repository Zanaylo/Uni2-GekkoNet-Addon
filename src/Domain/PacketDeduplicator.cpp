#include "Domain/PacketDeduplicator.h"

namespace GekkoAddon::Domain
{
	void PacketDeduplicator::Reset()
	{
		m_nextSendSeq = 0;
		m_initialized = false;
		m_highestSeq = 0;
		m_seenMask = 0;
		m_primaryWins = 0;
		m_secondaryWins = 0;
		m_duplicatesDropped = 0;
	}

	uint16_t PacketDeduplicator::NextSequence()
	{
		return ++m_nextSendSeq;
	}

	bool PacketDeduplicator::Accept(uint16_t seq, Path path)
	{
		if (!m_initialized)
		{
			m_initialized = true;
			m_highestSeq = seq;
			m_seenMask = 1ull;
			if (path == Path::Primary)
				++m_primaryWins;
			else
				++m_secondaryWins;
			return true;
		}

		const int16_t diff = static_cast<int16_t>(seq - m_highestSeq);
		if (diff > 0)
		{
			if (diff >= kWindowBits)
				m_seenMask = 1ull;
			else
				m_seenMask = (m_seenMask << diff) | 1ull;

			m_highestSeq = seq;
			if (path == Path::Primary)
				++m_primaryWins;
			else
				++m_secondaryWins;
			return true;
		}

		const int age = -static_cast<int>(diff);
		if (age >= kWindowBits)
		{
			++m_duplicatesDropped;
			return false;
		}

		const uint64_t bit = 1ull << age;
		if ((m_seenMask & bit) != 0)
		{
			++m_duplicatesDropped;
			return false;
		}

		m_seenMask |= bit;
		if (path == Path::Primary)
			++m_primaryWins;
		else
			++m_secondaryWins;
		return true;
	}
}
