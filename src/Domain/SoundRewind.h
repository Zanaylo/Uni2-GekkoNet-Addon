#pragma once

namespace GekkoAddon::Domain
{
	class SoundRewind
	{
	public:
		static int FramesRolledBack(int netplayFrame, int loadedFrame, int runahead);
		static int SimFrameBefore(int advanceFrame, int runahead);

		bool IsOpen() const { return m_open; }
		void OpenedByLoad();
		void OpenedDirectly();
		bool Close();

		int Loads() const { return m_loads; }
		int DirectOpens() const { return m_directOpens; }

	private:
		bool m_open = false;
		int m_loads = 0;
		int m_directOpens = 0;
	};
}
