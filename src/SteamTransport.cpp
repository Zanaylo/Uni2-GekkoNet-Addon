#include "SteamTransport.h"

#include <Windows.h>

#include <cstring>

namespace GekkoAddon
{
	namespace
	{
		constexpr int kSendUnreliableNoDelay = 1;
		constexpr uint32_t kPublishRetryMs = 3000;

		using AccessorFn = void* (__cdecl*)();
		using SendP2PPacketFn = bool (__cdecl*)(void*, uint64_t, const void*, uint32_t, int, int);
		using IsP2PPacketAvailableFn = bool (__cdecl*)(void*, uint32_t*, int);
		using ReadP2PPacketFn = bool (__cdecl*)(void*, void*, uint32_t, uint32_t*, uint64_t*, int);
		using SetLobbyMemberDataFn = void (__cdecl*)(void*, uint64_t, const char*, const char*);
		using GetLobbyMemberDataFn = const char* (__cdecl*)(void*, uint64_t, uint64_t, const char*);

		AccessorFn g_netAccessor = nullptr;
		SendP2PPacketFn g_sendP2P = nullptr;
		IsP2PPacketAvailableFn g_isAvailable = nullptr;
		ReadP2PPacketFn g_readP2P = nullptr;

		AccessorFn g_matchmakingAccessor = nullptr;
		SetLobbyMemberDataFn g_setLobbyMemberData = nullptr;
		GetLobbyMemberDataFn g_getLobbyMemberData = nullptr;

		void* SafeCallAccessor(AccessorFn fn)
		{
			if (fn == nullptr)
				return nullptr;

			void* result = nullptr;

			__try
			{
				result = fn();
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
				result = nullptr;
			}

			return result;
		}
	}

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

		g_netAccessor = reinterpret_cast<AccessorFn>(GetProcAddress(steam, "SteamAPI_SteamNetworking_v006"));
		g_sendP2P = reinterpret_cast<SendP2PPacketFn>(GetProcAddress(steam, "SteamAPI_ISteamNetworking_SendP2PPacket"));
		g_isAvailable = reinterpret_cast<IsP2PPacketAvailableFn>(
			GetProcAddress(steam, "SteamAPI_ISteamNetworking_IsP2PPacketAvailable"));
		g_readP2P = reinterpret_cast<ReadP2PPacketFn>(GetProcAddress(steam, "SteamAPI_ISteamNetworking_ReadP2PPacket"));

		g_matchmakingAccessor = reinterpret_cast<AccessorFn>(GetProcAddress(steam, "SteamAPI_SteamMatchmaking_v009"));
		g_setLobbyMemberData = reinterpret_cast<SetLobbyMemberDataFn>(
			GetProcAddress(steam, "SteamAPI_ISteamMatchmaking_SetLobbyMemberData"));
		g_getLobbyMemberData = reinterpret_cast<GetLobbyMemberDataFn>(
			GetProcAddress(steam, "SteamAPI_ISteamMatchmaking_GetLobbyMemberData"));

		if (g_netAccessor == nullptr || g_sendP2P == nullptr || g_isAvailable == nullptr || g_readP2P == nullptr)
			return false;

		if (GetNetworking() == nullptr)
			return false;

		m_adapter.send_data = &SteamTransport::AdapterSend;
		m_adapter.receive_data = &SteamTransport::AdapterReceive;
		m_adapter.free_data = &SteamTransport::AdapterFree;
		m_ready = true;
		return true;
	}

	void* SteamTransport::GetNetworking() const
	{
		return SafeCallAccessor(g_netAccessor);
	}

	void* SteamTransport::GetMatchmaking() const
	{
		return SafeCallAccessor(g_matchmakingAccessor);
	}

	void SteamTransport::PublishLobbyPresence(uint64_t lobbyId, bool enabled)
	{
		if (lobbyId != m_publishedLobby)
		{
			m_publishedLobby = lobbyId;
			m_publishedState = -1;
			m_lastPublishMs = 0;
		}

		if (lobbyId == 0 || !Initialize())
			return;

		const int desired = enabled ? 1 : 0;
		const uint32_t now = GetTickCount();

		if (m_publishedState == desired)
			return;

		if (m_lastPublishMs != 0 && now - m_lastPublishMs < kPublishRetryMs)
			return;

		m_lastPublishMs = now;
		void* const matchmaking = GetMatchmaking();

		if (matchmaking == nullptr || g_setLobbyMemberData == nullptr)
			return;

		const char* const value = enabled ? "1" : "0";
		bool ok = false;

		__try
		{
			g_setLobbyMemberData(matchmaking, lobbyId, kLobbyGekkoKey, value);
			ok = true;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			ok = false;
		}

		if (ok)
			m_publishedState = desired;
	}

	LobbyPeerKnowledge SteamTransport::QueryLobbyPeer(uint64_t lobbyId, uint64_t peerSteamId)
	{
		if (lobbyId == 0 || peerSteamId == 0 || !Initialize())
			return LobbyPeerKnowledge::Unknown;

		void* const matchmaking = GetMatchmaking();

		if (matchmaking == nullptr || g_getLobbyMemberData == nullptr)
			return LobbyPeerKnowledge::Unknown;

		const char* gekkoVal = nullptr;
		const char* modVal = nullptr;

		__try
		{
			gekkoVal = g_getLobbyMemberData(matchmaking, lobbyId, peerSteamId, kLobbyGekkoKey);
			modVal = g_getLobbyMemberData(matchmaking, lobbyId, peerSteamId, kLobbyModKey);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return LobbyPeerKnowledge::Unknown;
		}

		if (gekkoVal != nullptr && strcmp(gekkoVal, "1") == 0)
			return LobbyPeerKnowledge::HasGekkoNet;

		if (gekkoVal != nullptr && strcmp(gekkoVal, "0") == 0)
			return LobbyPeerKnowledge::MissingGekkoNet;

		if (modVal != nullptr && modVal[0] != '\0')
			return LobbyPeerKnowledge::MissingGekkoNet;

		return LobbyPeerKnowledge::Unknown;
	}

	void SteamTransport::ClearAllowedPeers()
	{
		m_allowedPeerCount = 0;
	}

	void SteamTransport::AddAllowedPeer(uint64_t steamId)
	{
		if (steamId == 0 || IsPeerAllowed(steamId))
			return;

		if (m_allowedPeerCount < kMaxAllowedPeers)
			m_allowedPeers[m_allowedPeerCount++] = steamId;
	}

	bool SteamTransport::IsPeerAllowed(uint64_t steamId) const
	{
		if (steamId == 0)
			return false;

		for (int i = 0; i < m_allowedPeerCount; ++i)
		{
			if (m_allowedPeers[i] == steamId)
				return true;
		}

		return false;
	}

	bool SteamTransport::SendRaw(uint64_t peerSteamId, const void* data, int length, int channel) const
	{
		if (!m_ready || peerSteamId == 0 || data == nullptr || length <= 0 ||
			static_cast<uint32_t>(length) > kMaxPacketBytes)
		{
			return false;
		}

		void* const net = GetNetworking();

		if (net == nullptr)
			return false;

		bool sent = false;

		__try
		{
			sent = g_sendP2P(net, peerSteamId, data, static_cast<uint32_t>(length), kSendUnreliableNoDelay, channel);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			sent = false;
		}

		return sent;
	}

	bool SteamTransport::PopRaw(
		void* buffer,
		uint32_t capacity,
		uint32_t& outSize,
		uint64_t& outSender,
		bool& outOversized,
		int channel) const
	{
		outSize = 0;
		outSender = 0;
		outOversized = false;

		if (!m_ready || buffer == nullptr || capacity == 0)
			return false;

		void* const net = GetNetworking();

		if (net == nullptr)
			return false;

		uint32_t avail = 0;
		uint32_t got = 0;
		uint64_t sender = 0;
		bool hadPacket = false;
		bool readOk = false;

		__try
		{
			hadPacket = g_isAvailable(net, &avail, channel) && avail != 0;

			if (hadPacket)
				readOk = g_readP2P(net, buffer, capacity, &got, &sender, channel);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			hadPacket = false;
			readOk = false;
		}

		if (!hadPacket)
			return false;

		if (!readOk || avail > capacity || got == 0 || got > capacity)
		{
			outOversized = true;
			return true;
		}

		outSize = got;
		outSender = sender;
		return true;
	}

	bool SteamTransport::SendNegotiation(uint64_t peerSteamId, const WirePacket& packet)
	{
		if (!Initialize())
			return false;

		return SendRaw(peerSteamId, &packet, static_cast<int>(sizeof(packet)), kNegotiationChannel);
	}

	bool SteamTransport::ReceiveNegotiation(WirePacket& outPacket, uint64_t& outSender)
	{
		if (!Initialize())
			return false;

		uint8_t buffer[128] = {};
		uint32_t size = 0;
		uint64_t sender = 0;
		bool oversized = false;

		for (int n = 0; n < kMaxDrainPerPoll; ++n)
		{
			if (!PopRaw(buffer, sizeof(buffer), size, sender, oversized, kNegotiationChannel))
				return false;

			if (oversized)
				continue;

			if (m_allowedPeerCount > 0 && !IsPeerAllowed(sender))
				continue;

			if (NegotiationProtocol::IsValidPacket(buffer, static_cast<int>(size), outPacket))
			{
				outSender = sender;
				return true;
			}
		}

		return false;
	}

	void SteamTransport::DrainNegotiation()
	{
		if (!m_ready)
			return;

		uint8_t discard[256] = {};
		uint32_t size = 0;
		uint64_t sender = 0;
		bool oversized = false;

		for (int n = 0; n < kMaxDrainPerPoll * 2; ++n)
		{
			if (!PopRaw(discard, sizeof(discard), size, sender, oversized, kNegotiationChannel))
				break;
		}
	}

	bool SteamTransport::HasChannel1Packet()
	{
		if (!Initialize())
			return false;

		void* const net = GetNetworking();

		if (net == nullptr)
			return false;

		uint32_t avail = 0;
		bool hasPacket = false;

		__try
		{
			hasPacket = g_isAvailable(net, &avail, kGgpoChannel) && avail > 0;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			hasPacket = false;
		}

		return hasPacket;
	}

	void SteamTransport::DrainGekkoChannel()
	{
		if (!m_ready)
			return;

		uint8_t discard[kMaxPacketBytes] = {};
		uint32_t size = 0;
		uint64_t sender = 0;
		bool oversized = false;

		for (int n = 0; n < kMaxDrainPerPoll * 2; ++n)
		{
			if (!PopRaw(discard, sizeof(discard), size, sender, oversized, kGekkoChannel))
				break;
		}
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

		if (!self.IsPeerAllowed(peerSteamId))
			return;

		self.SendRaw(peerSteamId, data, length, kGekkoChannel);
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
			bool oversized = false;

			if (!self.PopRaw(slot.payload, kMaxPacketBytes, got, sender, oversized, kGekkoChannel))
				break;

			if (oversized || !self.IsPeerAllowed(sender))
				continue;

			slot.steamId = sender;
			slot.result.addr.data = &slot.steamId;
			slot.result.addr.size = sizeof(slot.steamId);
			slot.result.data = slot.payload;
			slot.result.data_len = got;
			self.m_results[count] = &slot.result;
			++count;
		}

		*length = count;
		return self.m_results;
	}

	void SteamTransport::AdapterFree(void*)
	{
		// Packet slots live in the fixed m_pool array and are reused on the next Poll.
	}
}
