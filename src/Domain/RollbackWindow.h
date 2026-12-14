#pragma once

#include <cstdint>

namespace GekkoAddon::Domain
{
	class RollbackWindow
	{
	public:
		static constexpr int kFrames = 60;

		void Reset();
		void Push(int resimulatedFrames);
		int Max() const;

	private:
		uint8_t m_frames[kFrames] = {};
		int m_next = 0;
	};
}
