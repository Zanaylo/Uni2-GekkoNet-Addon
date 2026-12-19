#include "Ui/BattleReadout.h"

#include "Domain/ReadoutText.h"
#include "Session/SessionBackend.h"

#include <cstdint>

namespace
{
	// UNI2 draws titles centered at x=364/916, y=28 (top ~17) and the timer centered at x=640 (top ~32).
	constexpr int kTimerCenterX = 640;
	constexpr int kP1BarCenterX = 364;
	constexpr int kP2BarCenterX = 916;
	constexpr int kTopY = 5;
	constexpr int kScale = 65;
	constexpr int kShadowLayer = 319;
	constexpr int kBattleHudLayer = 320;
	constexpr uint32_t kTextColour = 0xFFFFFFFF;
	constexpr uint32_t kShadowColour = 0xF0000000;
	constexpr size_t kTextBytes = 64;

	void DrawOutlined(const GekkoAddon::Core::AddonHost& host, int x, int y, const char* text)
	{
		static constexpr int kShadowOffsets[][2] = {
			{ -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 }, { 1, 1 }
		};

		for (const auto& offset : kShadowOffsets)
		{
			host.DrawGameText(UNI2_TEXT_CENTRE, x + offset[0], y + offset[1], text, kShadowColour,
				kShadowLayer, kScale);
		}

		host.DrawGameText(UNI2_TEXT_CENTRE, x, y, text, kTextColour, kBattleHudLayer, kScale);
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
		if (!state.isSpectator)
		{
			if (Domain::ReadoutText::Format(text, sizeof(text), state.inputDelay, state.rollbackFrames,
				state.runaheadFrames, state.matchPingMs))
			{
				DrawOutlined(host, kTimerCenterX, kTopY, text);
			}
			return;
		}

		if (Domain::ReadoutText::FormatSpectatorHeader(text, sizeof(text), state.matchPingMs))
			DrawOutlined(host, kTimerCenterX, kTopY, text);

		if (Domain::ReadoutText::FormatSpectatorSide(text, sizeof(text), state.p1Delay, state.p1Runahead))
			DrawOutlined(host, kP1BarCenterX, kTopY, text);

		if (Domain::ReadoutText::FormatSpectatorSide(text, sizeof(text), state.p2Delay, state.p2Runahead))
			DrawOutlined(host, kP2BarCenterX, kTopY, text);
	}
}
