#include "Domain/RollbackWindow.h"

#include <algorithm>

namespace
{
	constexpr int kLargestStored = 255;
}

namespace GekkoAddon::Domain
{
	void RollbackWindow::Reset()
	{
		std::fill(m_frames, m_frames + kFrames, static_cast<uint8_t>(0));
		m_next = 0;
	}

	void RollbackWindow::Push(int resimulatedFrames)
	{
		m_frames[m_next] = static_cast<uint8_t>(std::clamp(resimulatedFrames, 0, kLargestStored));
		m_next = (m_next + 1) % kFrames;
	}

	int RollbackWindow::Max() const
	{
		return *std::max_element(m_frames, m_frames + kFrames);
	}
}
