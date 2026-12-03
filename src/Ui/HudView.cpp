#include "Ui/HudView.h"

#include "Infra/SteamTransport.h"
#include "Ui/RmlTemplates.h"

#include <cstdio>

namespace
{
	constexpr float kLobbyIconDotOffsetX = 40.0f;
	constexpr float kLobbyIconDotOffsetY = 6.0f;
	constexpr float kDotRadius = 6.0f;
	constexpr uint32_t kMaxSlotAgeFrames = 3u;
}

namespace GekkoAddon::Ui
{
	bool HudView::Bind(Rml::Context* context)
	{
		Reset();
		if (context == nullptr)
			return false;

		m_doc = context->LoadDocumentFromMemory(Templates::kHudRml, "gekkonet_hud.rml");
		if (m_doc == nullptr)
			return false;

		m_lobbyLayer = m_doc->GetElementById("lobby-layer");
		for (int i = 0; i < Infra::GameOffsets::kLobbySlotCount; ++i)
		{
			char idBuf[16] = {};
			snprintf(idBuf, sizeof(idBuf), "ld-%d", i);
			m_lobbyDots[i] = m_doc->GetElementById(idBuf);
		}

		m_roomBadge.root = m_doc->GetElementById("room-badge");
		m_roomBadge.dot = m_doc->GetElementById("room-dot");
		m_roomBadge.label = m_doc->GetElementById("room-label");

		m_vsBadge.root = m_doc->GetElementById("vs-badge");
		m_vsBadge.dot = m_doc->GetElementById("vs-dot");
		m_vsBadge.label = m_doc->GetElementById("vs-label");

		m_battleHud = m_doc->GetElementById("battle-hud");
		m_battleDot = m_doc->GetElementById("battle-dot");
		m_battleSpecCount = m_doc->GetElementById("battle-spec-count");

		m_doc->Show();
		return true;
	}

	void HudView::Reset()
	{
		m_doc = nullptr;
		m_lobbyLayer = nullptr;
		for (auto*& dot : m_lobbyDots)
			dot = nullptr;

		m_roomBadge = {};
		m_vsBadge = {};
		m_battleHud = nullptr;
		m_battleDot = nullptr;
		m_battleSpecCount = nullptr;
		m_lastSpecCount = -1;
	}

	bool HudView::PeerHasGekko(const Core::AddonHost& host, uint64_t steamId)
	{
		if (steamId == 0)
			return false;

		char val[16] = {};
		return host.GetLobbyMemberData(steamId, Infra::SteamTransport::kLobbyGekkoKey, val, sizeof(val)) && val[0] == '1';
	}

	void HudView::ApplyBadge(CachedBadge& badge, const Domain::BadgeState& state)
	{
		if (badge.root == nullptr)
			return;

		badge.root->SetClass("hidden", !state.visible);
		if (!state.visible)
			return;

		const bool isOn = state.tone == Domain::BadgeTone::On;
		const bool isSync = state.tone == Domain::BadgeTone::Sync;
		const bool isOff = state.tone == Domain::BadgeTone::Off;

		badge.root->SetClass("state-on", isOn);
		badge.root->SetClass("state-sync", isSync);
		badge.root->SetClass("state-off", isOff);

		if (badge.dot != nullptr)
		{
			badge.dot->SetClass("orb-on", isOn);
			badge.dot->SetClass("orb-sync", isSync);
			badge.dot->SetClass("orb-off", isOff);
		}

		if (badge.label != nullptr && badge.lastText != state.label)
		{
			badge.label->SetInnerRML(state.label);
			badge.lastText = state.label;
		}
	}

	bool HudView::UpdateLobbyDots(
		const Core::AddonHost& host,
		const Domain::HudViewModel& vm,
		const DrawnLobbySlot (&slots)[Infra::GameOffsets::kLobbySlotCount],
		int viewportWidth,
		int viewportHeight,
		uint32_t nowFrame)
	{
		if (m_lobbyLayer != nullptr)
			m_lobbyLayer->SetClass("hidden", !vm.showLobbyLayer);

		if (!vm.showLobbyLayer)
			return false;

		const float sx = static_cast<float>(viewportWidth) / kVirtualWidth;
		const float sy = static_cast<float>(viewportHeight) / kVirtualHeight;
		bool anyDotVisible = false;

		for (int i = 0; i < Infra::GameOffsets::kLobbySlotCount; ++i)
		{
			Rml::Element* const dot = m_lobbyDots[i];
			if (dot == nullptr)
				continue;

			bool active = false;
			float iconX = 0.0f;
			float iconY = 0.0f;

			if (vm.previewActive && !vm.isLobbyScene)
			{
				active = i < 3;
				iconX = LobbySlotTracker::kIconOffsetX;
				iconY = LobbySlotTracker::kRowBaseY + static_cast<float>(i) * LobbySlotTracker::kRowStepY;
			}
			else
			{
				const DrawnLobbySlot& slot = slots[i];
				active = slot.steamId != 0 &&
					(nowFrame - slot.frame) <= kMaxSlotAgeFrames &&
					slot.iconX >= -48.0f && slot.iconX <= kVirtualWidth &&
					PeerHasGekko(host, slot.steamId);
				iconX = slot.iconX;
				iconY = slot.iconY;
			}

			dot->SetClass("hidden", !active);
			if (!active)
				continue;

			char posX[32] = {};
			char posY[32] = {};
			snprintf(posX, sizeof(posX), "%.1fpx", (iconX + kLobbyIconDotOffsetX - kDotRadius) * sx);
			snprintf(posY, sizeof(posY), "%.1fpx", (iconY + kLobbyIconDotOffsetY - kDotRadius) * sy);
			dot->SetProperty("left", posX);
			dot->SetProperty("top", posY);
			anyDotVisible = true;
		}

		return anyDotVisible;
	}

	void HudView::UpdateBattlePill(const Domain::BattlePillState& state)
	{
		if (m_battleHud == nullptr)
			return;

		m_battleHud->SetClass("hidden", !state.visible);
		if (!state.visible)
			return;

		const bool hasSpecs = state.spectators > 0;
		m_battleHud->SetClass("gekko-on", state.gekkoOn);
		m_battleHud->SetClass("has-specs", hasSpecs);

		if (m_battleDot != nullptr)
		{
			m_battleDot->SetClass("orb-on", state.gekkoOn);
			m_battleDot->SetClass("orb-gray", !state.gekkoOn);
		}

		if (m_battleSpecCount == nullptr)
			return;

		m_battleSpecCount->SetClass("has-specs", hasSpecs);
		if (m_lastSpecCount == state.spectators)
			return;

		char countBuf[16] = {};
		snprintf(countBuf, sizeof(countBuf), "%d", state.spectators);
		m_battleSpecCount->SetInnerRML(countBuf);
		m_lastSpecCount = state.spectators;
	}

	bool HudView::Update(
		const Core::AddonHost& host,
		const Domain::HudViewModel& vm,
		const DrawnLobbySlot (&slots)[Infra::GameOffsets::kLobbySlotCount],
		int viewportWidth,
		int viewportHeight,
		uint32_t nowFrame)
	{
		if (m_doc == nullptr)
			return false;

		const bool anyLobbyDot = UpdateLobbyDots(host, vm, slots, viewportWidth, viewportHeight, nowFrame);
		ApplyBadge(m_roomBadge, vm.roomBadge);
		ApplyBadge(m_vsBadge, vm.vsBadge);
		UpdateBattlePill(vm.battlePill);
		return vm.anyVisible || anyLobbyDot;
	}
}
