#include "Infra/GameBinding.h"

#include "Infra/GameOffsets.h"

namespace
{
	using GekkoAddon::Core::AddonHost;
	using GekkoAddon::Infra::GameBinding;

	void ResolveByRva(const AddonHost& host, GameBinding& game)
	{
		namespace Offsets = GekkoAddon::Infra::GameOffsets;

		game.startSession = host.SignatureAddress(Offsets::kFnStartSessionFromDescription);
		game.peer2PeerCtor = host.SignatureAddress(Offsets::kFnPeer2PeerCtor);
		game.operatorDelete = host.SignatureAddress(Offsets::kFnOperatorDeleteSized);
		game.serializeState = host.SignatureAddress(Offsets::kFnSerializeBattleState);
		game.ggpoSession = host.RvaToAddress(Offsets::kGgpoSession);
		game.savedFrames = host.RvaToAddress(Offsets::kGgpoSavedFrames);
		game.netplayFrame = host.RvaToAddress(Offsets::kNetplayFrame);
		game.netplaySimFrame = host.RvaToAddress(Offsets::kNetplaySimFrame);
		game.soundRollbackActive = host.RvaToAddress(Offsets::kSoundRollbackActive);
	}

	void ResolveByName(const AddonHost& host, GameBinding& game)
	{
		game.startSession = host.GameAddress(UNI2_ADDRESS_START_SESSION);
		game.peer2PeerCtor = host.GameAddress(UNI2_ADDRESS_PEER2PEER_CTOR);
		game.operatorDelete = host.GameAddress(UNI2_ADDRESS_OPERATOR_DELETE_SIZED);
		game.serializeState = host.GameAddress(UNI2_ADDRESS_SERIALIZE_STATE);
		game.ggpoSession = host.GameAddress(UNI2_ADDRESS_GGPO_SESSION);
		game.savedFrames = host.GameAddress(UNI2_ADDRESS_SAVED_FRAMES);
		game.netplayFrame = host.GameAddress(UNI2_ADDRESS_NETPLAY_FRAME);
		game.netplaySimFrame = host.GameAddress(UNI2_ADDRESS_NETPLAY_SIM_FRAME);
		game.soundRollbackActive = host.GameAddress(UNI2_ADDRESS_SOUND_ROLLBACK);
	}
}

namespace GekkoAddon::Infra
{
	bool GameBinding::IsComplete() const
	{
		return profile != nullptr && startSession != 0 && peer2PeerCtor != 0 && operatorDelete != 0 &&
			ggpoSession != 0 && savedFrames != 0 && netplayFrame != 0 && netplaySimFrame != 0 &&
			soundRollbackActive != 0;
	}

	GameBinding GameBinding::Resolve(const Core::AddonHost& host)
	{
		GameBinding game;
		game.profile = FindGameProfile(host.GameId());

		if (game.profile == &kUni2Profile)
			ResolveByRva(host, game);
		else if (game.profile != nullptr)
			ResolveByName(host, game);

		return game;
	}
}
