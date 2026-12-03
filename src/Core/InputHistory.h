#pragma once

#include "Core/Config.h"

#include <cstdint>
#include <memory>

namespace GekkoAddon::Core
{
	class InputHistory
	{
	public:
		static constexpr int kSlotCount = 65536;

		void Allocate();
		void Clear();

		bool IsAllocated() const { return static_cast<bool>(m_slots); }
		int MaxRecordedFrame() const { return m_maxRecordedFrame; }

		void Record(int frame, const void* inputs, uint32_t length);
		bool Read(int frame, int maxConfirmedFrame, uint8_t* out32) const;

	private:
		struct FrameSlot
		{
			int32_t frame;
			uint8_t data[kTotalInputBytes];
		};

		std::unique_ptr<FrameSlot[]> m_slots;
		int m_maxRecordedFrame = -1;
	};
}
