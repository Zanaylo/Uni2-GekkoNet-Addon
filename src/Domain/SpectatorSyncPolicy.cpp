#include "Domain/SpectatorSyncPolicy.h"

namespace GekkoAddon::Domain
{
	SpectatorSyncAction SpectatorSyncPolicy::Next(const SpectatorSyncState& state)
	{
		if (state.readyToPlay)
			return SpectatorSyncAction::Play;

		// A host only accepts viewers once GekkoNet runs, so leaving before that means it went back to GGPO
		// (MBTL, 2026-12-15: Leave 5.0 s after the start, the negotiation timeout, and a match without inputs).
		if (!state.hostAccepted && (state.hostLeft || state.hostOnGgpo))
			return SpectatorSyncAction::UseGameBackend;

		if (state.hostLeft)
			return SpectatorSyncAction::Abort;

		const uint32_t timeoutMs = state.hostAccepted ? kSyncTimeoutMs : kAcceptTimeoutMs;
		return state.elapsedMs >= timeoutMs ? SpectatorSyncAction::Abort : SpectatorSyncAction::Wait;
	}
}
