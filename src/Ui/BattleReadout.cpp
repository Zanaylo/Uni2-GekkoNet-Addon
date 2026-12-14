#include "Ui/BattleReadout.h"

#include "Domain/ReadoutText.h"
#include "Session/SessionBackend.h"

#include <cstdint>

namespace
{
	constexpr int kRightX = 1264;
	constexpr int kTop = 674;
	constexpr int kScale = 75;
	constexpr int kShadowLayer = 319;
	constexpr int kBattleHudLayer = 320;
	constexpr uint32_t kTextColour = 0xFFFFFFFF;
	constexpr uint32_t kShadowColour = 0xF0000000;
	constexpr size_t kTextBytes = 48;

	void DrawOutlined(const GekkoAddon::Core::AddonHost& host, const char* text)
	{
		static constexpr int kShadowOffsets[][2] = {
			{ -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 }, { 1, 1 }
		};

		for (const auto& offset : kShadowOffsets)
		{
			host.DrawGameText(UNI2_TEXT_RIGHT, kRightX + offset[0], kTop + offset[1], text, kShadowColour,
				kShadowLayer, kScale);
		}

		host.DrawGameText(UNI2_TEXT_RIGHT, kRightX, kTop, text, kTextColour, kBattleHudLayer, kScale);
	}
}

namespace GekkoAddon::Ui::BattleReadout
{
	void Draw(const Core::AddonHost& host)
	{
		Session::ReadoutState state;
		if (!Session::SessionBackend::ReadReadout(state))
			return;

		char text[kTextBytes] = {};
		if (!Domain::ReadoutText::Format(text, sizeof(text), state.inputDelay, state.rollbackFrames,
			state.runaheadFrames))
		{
			return;
		}

		DrawOutlined(host, text);
	}
}
