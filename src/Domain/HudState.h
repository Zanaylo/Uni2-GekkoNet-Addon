#pragma once

#include <cstdint>
#include <string>

namespace GekkoAddon::Domain
{
	enum class BadgeTone : uint8_t
	{
		On = 0,
		Sync,
		Off
	};

	enum class PreviewMode : int
	{
		Off = 0,
		ActiveWithSpecs = 1,
		Syncing = 2,
		Fallback = 3
	};

	enum class NetplayBackendId : int
	{
		None = 0,
		Ggpo = 1,
		GgpoSpectator = 2,
		GekkoNet = 3
	};

	struct HudSnapshotInput
	{
		int rawScene = 0;
		bool inMatch = false;
		bool hostOnline = false;
		bool onlineFlag = false;
		bool addonEnabled = true;
		bool settingsOpen = false;
		bool devUiTest = false;
		PreviewMode previewMode = PreviewMode::Off;

		int backend = 0;
		bool synchronizing = false;
		int peerState = -1;
		int spectators = 0;
		bool inRoom = false;
		int roomSize = 0;
		int gekkoCount = 0;
	};

	struct BadgeState
	{
		bool visible = false;
		BadgeTone tone = BadgeTone::Sync;
		std::string label;
	};

	struct BattlePillState
	{
		bool visible = false;
		bool gekkoOn = false;
		int spectators = 0;
	};

	struct HudViewModel
	{
		bool previewActive = false;
		bool isLobbyScene = false;
		bool showLobbyLayer = false;
		BadgeState roomBadge;
		BadgeState vsBadge;
		BattlePillState battlePill;
		bool anyVisible = false;
	};

	class HudPresenter
	{
	public:
		static constexpr int kSceneNetwork = 5;
		static constexpr int kSceneRoomBattleStart = 15;
		static constexpr int kSceneRoom = 49;

		static HudViewModel Build(const HudSnapshotInput& input);

	private:
		static HudSnapshotInput ApplyPreview(const HudSnapshotInput& input);
		static BadgeState BuildRoomBadge(const HudSnapshotInput& data, bool preview);
		static BadgeState BuildVsBadge(const HudSnapshotInput& data, bool online, bool preview);
		static BattlePillState BuildBattlePill(const HudSnapshotInput& data, bool online, bool showVs, bool preview);
	};
}
