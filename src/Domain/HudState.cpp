#include "Domain/HudState.h"

#include <cstdio>

namespace GekkoAddon::Domain
{
	HudSnapshotInput HudPresenter::ApplyPreview(const HudSnapshotInput& input)
	{
		HudSnapshotInput data = input;
		if (!input.devUiTest || input.previewMode == PreviewMode::Off)
			return data;

		data.inRoom = true;
		if (input.previewMode == PreviewMode::ActiveWithSpecs)
		{
			data.backend = static_cast<int>(NetplayBackendId::GekkoNet);
			data.synchronizing = false;
			data.peerState = 1;
			data.spectators = 3;
			data.roomSize = 3;
			data.gekkoCount = 3;
			return data;
		}

		if (input.previewMode == PreviewMode::Syncing)
		{
			data.backend = static_cast<int>(NetplayBackendId::GekkoNet);
			data.synchronizing = true;
			data.peerState = 0;
			data.spectators = 1;
			data.roomSize = 3;
			data.gekkoCount = 2;
			return data;
		}

		data.backend = static_cast<int>(NetplayBackendId::Ggpo);
		data.synchronizing = false;
		data.peerState = 1;
		data.spectators = 0;
		data.roomSize = 2;
		data.gekkoCount = 0;
		return data;
	}

	BadgeState HudPresenter::BuildRoomBadge(const HudSnapshotInput& data, bool preview)
	{
		BadgeState badge = {};
		badge.visible = (data.rawScene == kSceneRoom && (data.inRoom || data.roomSize > 0)) || preview;
		if (!badge.visible)
			return badge;

		char text[64] = {};

		if (!data.addonEnabled && !preview)
		{
			badge.tone = BadgeTone::Off;
			badge.label = "GEKKONET OFF";
			return badge;
		}

		if (data.roomSize > 0 && data.gekkoCount >= data.roomSize)
		{
			snprintf(text, sizeof(text), "GEKKONET ON  %d/%d", data.gekkoCount, data.roomSize);
			badge.tone = BadgeTone::On;
			badge.label = text;
			return badge;
		}

		if (data.roomSize > 0 && data.gekkoCount > 0)
		{
			snprintf(text, sizeof(text), "GEKKONET  %d/%d (GGPO)", data.gekkoCount, data.roomSize);
			badge.tone = BadgeTone::Sync;
			badge.label = text;
			return badge;
		}

		if (data.roomSize > 0)
		{
			snprintf(text, sizeof(text), "GEKKONET OFF  0/%d", data.roomSize);
			badge.tone = BadgeTone::Off;
			badge.label = text;
			return badge;
		}

		badge.tone = BadgeTone::Sync;
		badge.label = "GEKKONET SYNC";
		return badge;
	}

	BadgeState HudPresenter::BuildVsBadge(const HudSnapshotInput& data, bool online, bool preview)
	{
		BadgeState badge = {};
		badge.visible = (data.rawScene == kSceneRoomBattleStart && online) || preview;
		if (!badge.visible)
			return badge;

		if (data.backend == static_cast<int>(NetplayBackendId::GekkoNet))
		{
			const bool stillSyncing = data.synchronizing && data.peerState == 0;
			badge.tone = stillSyncing ? BadgeTone::Sync : BadgeTone::On;
			badge.label = stillSyncing ? "GEKKONET SYNC" : "GEKKONET ON";
			return badge;
		}

		const bool isGgpo = data.backend == static_cast<int>(NetplayBackendId::Ggpo) ||
			data.backend == static_cast<int>(NetplayBackendId::GgpoSpectator);
		const bool missingRoomPeer = data.inRoom && data.roomSize >= 2 && data.gekkoCount < data.roomSize;

		if (isGgpo || !data.addonEnabled || missingRoomPeer)
		{
			badge.tone = BadgeTone::Off;
			badge.label = "GEKKONET OFF";
			return badge;
		}

		badge.tone = BadgeTone::Sync;
		badge.label = "GEKKONET SYNC";
		return badge;
	}

	BattlePillState HudPresenter::BuildBattlePill(const HudSnapshotInput& data, bool online, bool showVs, bool preview)
	{
		BattlePillState pill = {};
		pill.visible = (data.inMatch && online && !showVs) || preview;
		if (!pill.visible)
			return pill;

		pill.gekkoOn = data.backend == static_cast<int>(NetplayBackendId::GekkoNet);
		pill.spectators = data.spectators;
		return pill;
	}

	HudViewModel HudPresenter::Build(const HudSnapshotInput& input)
	{
		const bool preview = input.devUiTest && input.previewMode != PreviewMode::Off;
		const HudSnapshotInput data = ApplyPreview(input);

		const bool hasBackend =
			data.backend == static_cast<int>(NetplayBackendId::Ggpo) ||
			data.backend == static_cast<int>(NetplayBackendId::GgpoSpectator) ||
			data.backend == static_cast<int>(NetplayBackendId::GekkoNet);
		const bool online = data.hostOnline || hasBackend || data.onlineFlag || data.inRoom;

		HudViewModel vm = {};
		vm.previewActive = preview;
		vm.isLobbyScene = data.rawScene == kSceneRoom || data.rawScene == kSceneNetwork;
		vm.showLobbyLayer = vm.isLobbyScene || preview;
		vm.roomBadge = BuildRoomBadge(data, preview);
		vm.vsBadge = BuildVsBadge(data, online, preview);
		vm.battlePill = BuildBattlePill(data, online, vm.vsBadge.visible, preview);
		vm.anyVisible = input.settingsOpen || preview || vm.roomBadge.visible || vm.vsBadge.visible || vm.battlePill.visible;
		return vm;
	}
}
