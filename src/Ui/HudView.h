#pragma once

#include "Core/AddonHost.h"
#include "Domain/HudState.h"
#include "Infra/GameOffsets.h"
#include "Ui/LobbySlotTracker.h"

#include <RmlUi/Core.h>

#include <cstdint>
#include <string>

namespace GekkoAddon::Ui
{
	class HudView
	{
	public:
		static constexpr float kVirtualWidth = 1280.0f;
		static constexpr float kVirtualHeight = 720.0f;

		bool Bind(Rml::Context* context);
		void Reset();

		bool Update(
			const Core::AddonHost& host,
			const Domain::HudViewModel& vm,
			const DrawnLobbySlot (&slots)[Infra::GameOffsets::kLobbySlotCount],
			int viewportWidth,
			int viewportHeight,
			uint32_t nowFrame);

	private:
		struct CachedBadge
		{
			Rml::Element* root = nullptr;
			Rml::Element* dot = nullptr;
			Rml::Element* label = nullptr;
			std::string lastText;
		};

		static bool PeerHasGekko(const Core::AddonHost& host, uint64_t steamId);
		static void ApplyBadge(CachedBadge& badge, const Domain::BadgeState& state);

		bool UpdateLobbyDots(
			const Core::AddonHost& host,
			const Domain::HudViewModel& vm,
			const DrawnLobbySlot (&slots)[Infra::GameOffsets::kLobbySlotCount],
			int viewportWidth,
			int viewportHeight,
			uint32_t nowFrame);
		void UpdateBattlePill(const Domain::BattlePillState& state);

		Rml::ElementDocument* m_doc = nullptr;
		Rml::Element* m_lobbyLayer = nullptr;
		Rml::Element* m_lobbyDots[Infra::GameOffsets::kLobbySlotCount] = {};
		CachedBadge m_roomBadge = {};
		CachedBadge m_vsBadge = {};
		Rml::Element* m_battleHud = nullptr;
		Rml::Element* m_battleDot = nullptr;
		Rml::Element* m_battleSpecCount = nullptr;
		int m_lastSpecCount = -1;
	};
}
