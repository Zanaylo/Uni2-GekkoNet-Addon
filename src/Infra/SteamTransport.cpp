#include "Infra/SteamTransport.h"

#include "Infra/Clock.h"

#include <Windows.h>

#include <cstdlib>
#include <cstring>

namespace
{
	// k_EP2PSendUnreliableNoDelay drops stale packets if the session is reconnecting instead of queueing bursts.
	constexpr int kSendUnreliableNoDelay = 1;
	constexpr uint32_t kPublishRetryMs = 3000;
	constexpr uint32_t kNegotiationBufferBytes = 128;

	using AccessorFn = void* (__cdecl*)();
	using SendP2PPacketFn = bool (__cdecl*)(void*, uint64_t, const void*, uint32_t, int, int);
	using IsP2PPacketAvailableFn = bool (__cdecl*)(void*, uint32_t*, int);
	using ReadP2PPacketFn = bool (__cdecl*)(void*, void*, uint32_t, uint32_t*, uint64_t*, int);
	using SetLobbyMemberDataFn = void (__cdecl*)(void*, uint64_t, const char*, const char*);
	using GetLobbyMemberDataFn = const char* (__cdecl*)(void*, uint64_t, uint64_t, const char*);
	using GetNumLobbyMembersFn = int (__cdecl*)(void*, uint64_t);
	using GetLobbyMemberByIndexFn = uint64_t (__cdecl*)(void*, uint64_t, int);
	using GetLobbyByIndexFn = uint64_t (__cdecl*)(void*, int);
	using GetLobbyOwnerFn = uint64_t (__cdecl*)(void*, uint64_t);
	using GetLobbyDataFn = const char* (__cdecl*)(void*, uint64_t, const char*);
	using SetLobbyDataFn = bool (__cdecl*)(void*, uint64_t, const char*, const char*);
	using GetSteamIdFn = uint64_t (__cdecl*)(void*);

	constexpr const char* kUserAccessors[] = {
		"SteamAPI_SteamUser_v024", "SteamAPI_SteamUser_v023", "SteamAPI_SteamUser_v022",
		"SteamAPI_SteamUser_v021", "SteamAPI_SteamUser_v020", "SteamAPI_SteamUser_v019",
		"SteamAPI_SteamUser_v018", "SteamUser"
	};

	AccessorFn g_netAccessor = nullptr;
	SendP2PPacketFn g_sendP2P = nullptr;
	IsP2PPacketAvailableFn g_isAvailable = nullptr;
	ReadP2PPacketFn g_readP2P = nullptr;

	AccessorFn g_matchmakingAccessor = nullptr;
	SetLobbyMemberDataFn g_setLobbyMemberData = nullptr;
	GetLobbyMemberDataFn g_getLobbyMemberData = nullptr;
	GetNumLobbyMembersFn g_getNumLobbyMembers = nullptr;
	GetLobbyMemberByIndexFn g_getLobbyMemberByIndex = nullptr;
	GetLobbyByIndexFn g_getLobbyByIndex = nullptr;
	GetLobbyOwnerFn g_getLobbyOwner = nullptr;
	GetLobbyDataFn g_getLobbyData = nullptr;
	SetLobbyDataFn g_setLobbyData = nullptr;
	AccessorFn g_userAccessor = nullptr;
	GetSteamIdFn g_getSteamId = nullptr;

	void* SafeCallAccessor(AccessorFn fn)
	{
		if (fn == nullptr)
			return nullptr;

		__try
		{
			return fn();
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return nullptr;
		}
	}

	bool SafeSetLobbyMemberData(void* matchmaking, uint64_t lobbyId, const char* key, const char* value)
	{
		__try
		{
			g_setLobbyMemberData(matchmaking, lobbyId, key, value);
			return true;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}

	bool SafeGetLobbyFlags(void* matchmaking, uint64_t lobbyId, uint64_t peerSteamId, const char* gekkoKey,
		const char* modKey, const char*& outGekko, const char*& outMod)
	{
		__try
		{
			outGekko = g_getLobbyMemberData(matchmaking, lobbyId, peerSteamId, gekkoKey);
			outMod = g_getLobbyMemberData(matchmaking, lobbyId, peerSteamId, modKey);
			return true;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}

	const char* SafeGetLobbyMemberValue(void* matchmaking, uint64_t lobbyId, uint64_t steamId, const char* key)
	{
		__try
		{
			return g_getLobbyMemberData(matchmaking, lobbyId, steamId, key);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return nullptr;
		}
	}

	const char* SafeGetLobbyValue(void* matchmaking, uint64_t lobbyId, const char* key)
	{
		__try
		{
			return g_getLobbyData(matchmaking, lobbyId, key);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return nullptr;
		}
	}

	bool SafeSetLobbyData(void* matchmaking, uint64_t lobbyId, const char* key, const char* value)
	{
		__try
		{
			return g_setLobbyData(matchmaking, lobbyId, key, value);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}

	uint64_t SafeGetLobbyOwner(void* matchmaking, uint64_t lobbyId)
	{
		__try
		{
			return g_getLobbyOwner(matchmaking, lobbyId);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return 0;
		}
	}

	bool SafeSearchLobbyOwnerHasKey(void* matchmaking, uint64_t ownerSteamId, const char* ownerKey,
		const char* key)
	{
		__try
		{
			// MBTL's lobby count stores the post-filter room count, not Steam's raw match count;
			// scan GetLobbyByIndex until it returns 0 so filtered-out lobbies ahead of a match cannot hide it.
			for (int i = 0; i < 64; ++i)
			{
				const uint64_t lobbyId = g_getLobbyByIndex(matchmaking, i);
				if (lobbyId == 0)
					break;

				uint64_t lobbyOwner = g_getLobbyOwner(matchmaking, lobbyId);
				if (lobbyOwner == 0 && ownerKey != nullptr)
				{
					// GetLobbyOwner returns 0 for unjoined lobbies; games mirror the host Steam ID in lobby data.
					const char* const ownerStr = g_getLobbyData(matchmaking, lobbyId, ownerKey);
					if (ownerStr != nullptr && ownerStr[0] != '\0')
						lobbyOwner = std::strtoull(ownerStr, nullptr, 0);
				}

				if (lobbyOwner != ownerSteamId)
					continue;

				const char* const val = g_getLobbyData(matchmaking, lobbyId, key);
				if (val != nullptr && val[0] == '1' && val[1] == '\0')
					return true;
			}
			return false;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}

	bool SafeIsLobbyMember(void* matchmaking, uint64_t lobbyId, uint64_t steamId)
	{
		__try
		{
			const int count = g_getNumLobbyMembers(matchmaking, lobbyId);
			const int clamped = count > 64 ? 64 : count;
			for (int i = 0; i < clamped; ++i)
			{
				if (g_getLobbyMemberByIndex(matchmaking, lobbyId, i) == steamId)
					return true;
			}
			return false;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}

	bool SafeSendP2P(void* net, uint64_t peerSteamId, const void* data, uint32_t length, int channel)
	{
		__try
		{
			return g_sendP2P(net, peerSteamId, data, length, kSendUnreliableNoDelay, channel);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}

	void SafePopPacket(void* net, void* buffer, uint32_t capacity, int channel, bool& outHadPacket, bool& outReadOk,
		uint32_t& outAvail, uint32_t& outGot, uint64_t& outSender)
	{
		__try
		{
			outHadPacket = g_isAvailable(net, &outAvail, channel) && outAvail != 0;
			if (outHadPacket)
				outReadOk = g_readP2P(net, buffer, capacity, &outGot, &outSender, channel);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			outHadPacket = false;
			outReadOk = false;
		}
	}

	template <typename T>
	T SteamExport(HMODULE steam, const char* name)
	{
		return reinterpret_cast<T>(GetProcAddress(steam, name));
	}

	uint64_t SafeGetSteamId(void* user)
	{
		__try
		{
			return g_getSteamId(user);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return 0;
		}
	}
}

namespace GekkoAddon::Infra
{
	SteamTransport& SteamTransport::Instance()
	{
		static SteamTransport instance;
		return instance;
	}

	bool SteamTransport::Initialize()
	{
		if (m_ready)
			return true;

		const HMODULE steam = GetModuleHandleA("steam_api.dll");
		if (steam == nullptr)
			return false;

		g_netAccessor = SteamExport<AccessorFn>(steam, "SteamAPI_SteamNetworking_v006");
		g_sendP2P = SteamExport<SendP2PPacketFn>(steam, "SteamAPI_ISteamNetworking_SendP2PPacket");
		g_isAvailable = SteamExport<IsP2PPacketAvailableFn>(steam, "SteamAPI_ISteamNetworking_IsP2PPacketAvailable");
		g_readP2P = SteamExport<ReadP2PPacketFn>(steam, "SteamAPI_ISteamNetworking_ReadP2PPacket");
		g_matchmakingAccessor = SteamExport<AccessorFn>(steam, "SteamAPI_SteamMatchmaking_v009");
		g_setLobbyMemberData = SteamExport<SetLobbyMemberDataFn>(steam, "SteamAPI_ISteamMatchmaking_SetLobbyMemberData");
		g_getLobbyMemberData = SteamExport<GetLobbyMemberDataFn>(steam, "SteamAPI_ISteamMatchmaking_GetLobbyMemberData");
		g_getNumLobbyMembers = SteamExport<GetNumLobbyMembersFn>(steam, "SteamAPI_ISteamMatchmaking_GetNumLobbyMembers");
		g_getLobbyMemberByIndex = SteamExport<GetLobbyMemberByIndexFn>(steam, "SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex");
		g_getLobbyByIndex = SteamExport<GetLobbyByIndexFn>(steam, "SteamAPI_ISteamMatchmaking_GetLobbyByIndex");
		g_getLobbyOwner = SteamExport<GetLobbyOwnerFn>(steam, "SteamAPI_ISteamMatchmaking_GetLobbyOwner");
		g_getLobbyData = SteamExport<GetLobbyDataFn>(steam, "SteamAPI_ISteamMatchmaking_GetLobbyData");
		g_setLobbyData = SteamExport<SetLobbyDataFn>(steam, "SteamAPI_ISteamMatchmaking_SetLobbyData");
		g_getSteamId = SteamExport<GetSteamIdFn>(steam, "SteamAPI_ISteamUser_GetSteamID");
		g_userAccessor = nullptr;
		for (const char* name : kUserAccessors)
		{
			g_userAccessor = SteamExport<AccessorFn>(steam, name);
			if (g_userAccessor != nullptr)
				break;
		}

		if (g_netAccessor == nullptr || g_sendP2P == nullptr || g_isAvailable == nullptr || g_readP2P == nullptr)
			return false;

		if (SafeCallAccessor(g_netAccessor) == nullptr)
			return false;

		m_adapter.send_data = &SteamTransport::AdapterSend;
		m_adapter.receive_data = &SteamTransport::AdapterReceive;
		m_adapter.free_data = &SteamTransport::AdapterFree;
		m_ready = true;
		return true;
	}

	void SteamTransport::PublishLobbyPresence(uint64_t lobbyId, bool enabled)
	{
		if (lobbyId != m_publishedLobby)
		{
			m_publishedLobby = lobbyId;
			m_publishedState = -1;
			m_lastPublishMs = 0;
			m_publishedOwnerLobby = 0;
			m_publishedOwnerState = -1;
			m_lastOwnerPublishMs = 0;
		}

		const int desired = enabled ? 1 : 0;
		if (lobbyId == 0 || !Initialize())
			return;

		const uint32_t now = GetTickCount();
		void* const matchmaking = SafeCallAccessor(g_matchmakingAccessor);
		if (matchmaking == nullptr)
			return;

		const char* const desiredValue = enabled ? "1" : "0";
		const uint64_t localId = QueryLocalSteamId();

		// Steam clears member data on leave without always changing lobbyId across a quick leave/rejoin.
		if (m_publishedState == desired && localId != 0 && g_getLobbyMemberData != nullptr &&
			g_getNumLobbyMembers != nullptr && g_getLobbyMemberByIndex != nullptr &&
			now - m_lastPublishMs >= kPublishRetryMs)
		{
			m_lastPublishMs = now;
			if (SafeIsLobbyMember(matchmaking, lobbyId, localId))
			{
				const char* const current = SafeGetLobbyMemberValue(matchmaking, lobbyId, localId, m_game->lobbyGekkoKey);
				if (current == nullptr || strcmp(current, desiredValue) != 0)
				{
					m_publishedState = -1;
					m_lastPublishMs = 0;
				}
			}
		}

		if (m_publishedState != desired && g_setLobbyMemberData != nullptr &&
			(m_lastPublishMs == 0 || now - m_lastPublishMs >= kPublishRetryMs))
		{
			m_lastPublishMs = now;
			if (SafeSetLobbyMemberData(matchmaking, lobbyId, m_game->lobbyGekkoKey, desiredValue))
				m_publishedState = desired;
		}

		if (g_getLobbyOwner != nullptr && g_setLobbyData != nullptr &&
			(m_lastOwnerPublishMs == 0 || now - m_lastOwnerPublishMs >= kPublishRetryMs))
		{
			m_lastOwnerPublishMs = now;
			if (localId != 0 && SafeGetLobbyOwner(matchmaking, lobbyId) == localId)
			{
				bool ownerNeedsPublish = m_publishedOwnerLobby != lobbyId || m_publishedOwnerState != desired;
				if (!ownerNeedsPublish && g_getLobbyData != nullptr)
				{
					const char* const current = SafeGetLobbyValue(matchmaking, lobbyId, m_game->lobbyGekkoKey);
					ownerNeedsPublish = current == nullptr || strcmp(current, desiredValue) != 0;
				}
				if (ownerNeedsPublish && SafeSetLobbyData(matchmaking, lobbyId, m_game->lobbyGekkoKey, desiredValue))
				{
					m_publishedOwnerLobby = lobbyId;
					m_publishedOwnerState = desired;
				}
			}
		}
	}

	Domain::LobbyPeerKnowledge SteamTransport::QueryLobbyPeer(uint64_t lobbyId, uint64_t peerSteamId)
	{
		if (lobbyId == 0 || peerSteamId == 0 || !Initialize() || g_getLobbyMemberData == nullptr)
			return Domain::LobbyPeerKnowledge::Unknown;

		void* const matchmaking = SafeCallAccessor(g_matchmakingAccessor);
		if (matchmaking == nullptr)
			return Domain::LobbyPeerKnowledge::Unknown;

		const char* gekkoVal = nullptr;
		const char* modVal = nullptr;
		if (!SafeGetLobbyFlags(matchmaking, lobbyId, peerSteamId, m_game->lobbyGekkoKey, m_game->lobbyModKey,
			gekkoVal, modVal))
			return Domain::LobbyPeerKnowledge::Unknown;

		if (gekkoVal != nullptr && strcmp(gekkoVal, "1") == 0)
			return Domain::LobbyPeerKnowledge::HasGekkoNet;

		if (gekkoVal != nullptr && strcmp(gekkoVal, "0") == 0)
			return Domain::LobbyPeerKnowledge::MissingGekkoNet;

		if (modVal != nullptr && modVal[0] != '\0')
			return Domain::LobbyPeerKnowledge::MissingGekkoNet;

		return Domain::LobbyPeerKnowledge::Unknown;
	}

	bool SteamTransport::IsLobbyMember(uint64_t lobbyId, uint64_t steamId)
	{
		if (lobbyId == 0 || steamId == 0 || !Initialize() ||
			g_getNumLobbyMembers == nullptr || g_getLobbyMemberByIndex == nullptr)
		{
			return false;
		}

		void* const matchmaking = SafeCallAccessor(g_matchmakingAccessor);
		if (matchmaking == nullptr)
			return false;

		return SafeIsLobbyMember(matchmaking, lobbyId, steamId);
	}

	bool SteamTransport::SendChannel(uint64_t peerSteamId, const void* data, int length, int channel) const
	{
		if (!m_ready || peerSteamId == 0 || data == nullptr || length <= 0 ||
			static_cast<uint32_t>(length) > kMaxPacketBytes)
		{
			return false;
		}

		void* const net = SafeCallAccessor(g_netAccessor);
		if (net == nullptr)
			return false;

		return SafeSendP2P(net, peerSteamId, data, static_cast<uint32_t>(length), channel);
	}

	bool SteamTransport::PopChannel(void* buffer, uint32_t capacity, uint32_t& outSize, uint64_t& outSender,
		bool& outUsable, int channel) const
	{
		outSize = 0;
		outSender = 0;
		outUsable = false;

		if (!m_ready || buffer == nullptr || capacity == 0)
			return false;

		void* const net = SafeCallAccessor(g_netAccessor);
		if (net == nullptr)
			return false;

		bool hadPacket = false;
		bool readOk = false;
		uint32_t avail = 0;
		uint32_t got = 0;
		uint64_t sender = 0;
		SafePopPacket(net, buffer, capacity, channel, hadPacket, readOk, avail, got, sender);

		if (!hadPacket)
			return false;

		outUsable = readOk && avail <= capacity && got != 0 && got <= capacity;
		outSize = got;
		outSender = sender;
		return true;
	}

	void SteamTransport::DrainChannel(int channel) const
	{
		uint8_t discard[kMaxPacketBytes] = {};
		uint32_t size = 0;
		uint64_t sender = 0;
		bool usable = false;

		for (int n = 0; n < kMaxDrainPerPoll * 2; ++n)
		{
			if (!PopChannel(discard, sizeof(discard), size, sender, usable, channel))
				return;
		}
	}

	uint64_t SteamTransport::QueryLocalSteamId()
	{
		if (!Initialize() || g_userAccessor == nullptr || g_getSteamId == nullptr)
			return 0;

		void* const user = SafeCallAccessor(g_userAccessor);
		return user != nullptr ? SafeGetSteamId(user) : 0;
	}

	bool SteamTransport::SearchLobbyOwnerHasGekko(uint64_t ownerSteamId, int lobbyCount)
	{
		if (ownerSteamId == 0 || lobbyCount <= 0 || !Initialize() ||
			g_getLobbyByIndex == nullptr || g_getLobbyOwner == nullptr || g_getLobbyData == nullptr)
		{
			return false;
		}

		void* const matchmaking = SafeCallAccessor(g_matchmakingAccessor);
		if (matchmaking == nullptr)
			return false;

		return SafeSearchLobbyOwnerHasKey(matchmaking, ownerSteamId, m_game->lobbyOwnerKey,
			m_game->lobbyGekkoKey);
	}

	bool SteamTransport::SendNegotiation(const Domain::WirePacket& packet)
	{
		return Initialize() && SendChannel(m_peer, &packet, static_cast<int>(sizeof(packet)), kNegotiationChannel);
	}

	bool SteamTransport::ReceiveNegotiation(Domain::WirePacket& outPacket, uint64_t& outSender)
	{
		if (!Initialize())
			return false;

		uint8_t buffer[kNegotiationBufferBytes] = {};
		uint32_t size = 0;
		uint64_t sender = 0;
		bool usable = false;

		for (int n = 0; n < kMaxDrainPerPoll; ++n)
		{
			if (!PopChannel(buffer, sizeof(buffer), size, sender, usable, kNegotiationChannel))
				return false;

			if (!usable || sender != m_peer)
				continue;

			if (!Domain::NegotiationProtocol::Parse(buffer, static_cast<int>(size), outPacket))
				continue;

			outSender = sender;
			return true;
		}

		return false;
	}

	bool SteamTransport::SendSpectator(uint64_t targetSteamId, const void* data, int length)
	{
		return Initialize() && SendChannel(targetSteamId, data, length, kSpectatorChannel);
	}

	bool SteamTransport::ReceiveSpectator(void* buffer, uint32_t capacity, uint32_t& outSize, uint64_t& outSender)
	{
		if (!Initialize())
			return false;

		bool usable = false;
		for (int n = 0; n < kMaxDrainPerPoll; ++n)
		{
			if (!PopChannel(buffer, capacity, outSize, outSender, usable, kSpectatorChannel))
				return false;

			if (usable)
				return true;
		}
		return false;
	}

	bool SteamTransport::SendGgpo(uint64_t targetSteamId, const void* data, int length)
	{
		return Initialize() && SendChannel(targetSteamId, data, length, kGgpoChannel);
	}

	bool SteamTransport::ReceiveGgpo(void* buffer, uint32_t capacity, uint32_t& outSize, uint64_t& outSender)
	{
		if (!Initialize())
			return false;

		bool usable = false;
		for (int n = 0; n < kMaxDrainPerPoll; ++n)
		{
			if (!PopChannel(buffer, capacity, outSize, outSender, usable, kGgpoChannel))
				return false;

			if (usable)
				return true;
		}
		return false;
	}

	int64_t SteamTransport::NowUs() const
	{
		return Clock::NowUs();
	}

	void SteamTransport::DrainSessionChannels()
	{
		if (!Initialize())
			return;

		DrainChannel(kNegotiationChannel);
		DrainChannel(kGekkoChannel);
		DrainChannel(kSpectatorChannel);
		DrainChannel(kGgpoChannel);
	}

	bool SteamTransport::HasGgpoTraffic()
	{
		if (!Initialize() || m_peer == 0)
			return false;

		uint8_t discard[kMaxPacketBytes] = {};
		uint32_t size = 0;
		uint64_t sender = 0;
		bool usable = false;

		// Only the match opponent's channel 1 traffic may trigger GGPO fallback; spectators'
		// transient SpectatorBackend startup packets arrive on channel 1 from other Steam IDs.
		for (int n = 0; n < kMaxDrainPerPoll; ++n)
		{
			if (!PopChannel(discard, sizeof(discard), size, sender, usable, kGgpoChannel))
				return false;

			if (usable && sender == m_peer)
				return true;
		}

		return false;
	}

	GekkoNetAdapter* SteamTransport::Adapter()
	{
		return Initialize() ? &m_adapter : nullptr;
	}

	void SteamTransport::AdapterSend(GekkoNetAddress* addr, const char* data, int length)
	{
		if (addr == nullptr || addr->data == nullptr || addr->size != sizeof(uint64_t))
			return;

		uint64_t peerSteamId = 0;
		memcpy(&peerSteamId, addr->data, sizeof(peerSteamId));

		SteamTransport& self = Instance();
		if (peerSteamId != self.m_peer)
			return;

		self.SendChannel(peerSteamId, data, length, kGekkoChannel);
	}

	GekkoNetResult** SteamTransport::AdapterReceive(int* length)
	{
		SteamTransport& self = Instance();
		int count = 0;

		for (int drained = 0; drained < kMaxDrainPerPoll && count < kMaxBatchPackets; ++drained)
		{
			PacketSlot& slot = self.m_pool[count];
			uint32_t got = 0;
			uint64_t sender = 0;
			bool usable = false;

			if (!self.PopChannel(slot.payload, kMaxPacketBytes, got, sender, usable, kGekkoChannel))
				break;

			if (!usable || sender != self.m_peer)
				continue;

			slot.steamId = sender;
			slot.result.addr.data = &slot.steamId;
			slot.result.addr.size = sizeof(slot.steamId);
			slot.result.data = slot.payload;
			slot.result.data_len = got;
			slot.result.recv_time_us = 0;
			self.m_results[count++] = &slot.result;
		}

		*length = count;
		return self.m_results;
	}

	void SteamTransport::AdapterFree(void*)
	{
	}
}
