#include "Core/InputHistory.h"

#include <algorithm>
#include <cstring>

namespace GekkoAddon::Core
{
	void InputHistory::Allocate()
	{
		m_slots = std::make_unique<FrameSlot[]>(kSlotCount);
		for (int i = 0; i < kSlotCount; ++i)
			m_slots[i].frame = -1;

		m_maxRecordedFrame = -1;
	}

	void InputHistory::Clear()
	{
		m_slots.reset();
		m_maxRecordedFrame = -1;
	}

	void InputHistory::Record(int frame, const void* inputs, uint32_t length)
	{
		if (!m_slots || frame < 0 || inputs == nullptr || length == 0)
			return;

		FrameSlot& slot = m_slots[static_cast<size_t>(frame) & (kSlotCount - 1)];
		slot.frame = frame;
		memset(slot.data, 0, sizeof(slot.data));
		memcpy(slot.data, inputs, (std::min)(static_cast<size_t>(length), kTotalInputBytes));

		if (frame > m_maxRecordedFrame)
			m_maxRecordedFrame = frame;
	}

	bool InputHistory::Read(int frame, int maxConfirmedFrame, uint8_t* out32) const
	{
		if (!m_slots || frame < 0 || out32 == nullptr || frame > maxConfirmedFrame)
			return false;

		const FrameSlot& slot = m_slots[static_cast<size_t>(frame) & (kSlotCount - 1)];
		if (slot.frame != frame)
			return false;

		memcpy(out32, slot.data, kTotalInputBytes);
		return true;
	}
}
