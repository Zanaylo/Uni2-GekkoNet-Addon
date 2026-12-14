#include "Domain/SoundRewind.h"

#include <algorithm>

namespace GekkoAddon::Domain
{
	int SoundRewind::FramesRolledBack(int netplayFrame, int loadedFrame, int runahead)
	{
		// The game stamps a sound with its netplay frame, which runs `runahead` frames behind the frame on screen.
		return (std::max)(0, netplayFrame - (loadedFrame + 1) + runahead);
	}

	int SoundRewind::SimFrameBefore(int advanceFrame, int runahead)
	{
		return advanceFrame - runahead;
	}

	void SoundRewind::OpenedByLoad()
	{
		m_open = true;
		++m_loads;
	}

	void SoundRewind::OpenedDirectly()
	{
		m_open = true;
		++m_directOpens;
	}

	bool SoundRewind::Close()
	{
		const bool wasOpen = m_open;
		m_open = false;
		return wasOpen;
	}
}
