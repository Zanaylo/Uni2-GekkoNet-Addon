#include "Infra/SteamMessagesTransport.h"

#include <Windows.h>

#include <algorithm>
#include <cstddef>
#include <cstring>

namespace
{
	constexpr int kIdentitySteamId = 16;
	constexpr int kSendUnreliableNoNagle = 1;
	constexpr int kSendAutoRestartBrokenSession = 32;
	constexpr int kSendFlags = kSendUnreliableNoNagle | kSendAutoRestartBrokenSession;
	constexpr int kTakeBatch = 8;

#pragma pack(push, 1)
	struct SteamIdentity
	{
		int32_t type;
		int32_t size;
		uint64_t steamId;
		uint8_t rest[120];
	};
#pragma pack(pop)
	static_assert(sizeof(SteamIdentity) == 136, "SteamNetworkingIdentity size mismatch");

#pragma pack(push, 8)
	struct SteamRealTimeStatus
	{
		int32_t state;
		int32_t ping;
		float qualityLocal;
		float qualityRemote;
		float outPacketsPerSec;
		float outBytesPerSec;
		float inPacketsPerSec;
		float inBytesPerSec;
		int32_t sendRateBytesPerSecond;
		int32_t pendingUnreliable;
		int32_t pendingReliable;
		int32_t sentUnackedReliable;
		int64_t queueMicros;
		uint32_t reserved[16];
	};

	struct SteamNetworkingMessage
	{
		void* data;
		int32_t size;
		uint32_t conn;
		SteamIdentity identityPeer;
		int64_t connUserData;
		int64_t usecTimeReceived;
		int64_t messageNumber;
		void (__cdecl* freeData)(SteamNetworkingMessage*);
		void (__cdecl* release)(SteamNetworkingMessage*);
		int32_t channel;
		int32_t flags;
		int64_t userData;
		uint16_t lane;
	};
#pragma pack(pop)

	using AccessorFn = void* (__cdecl*)();
	using SendMessageToUserFn = int (__cdecl*)(void*, const SteamIdentity*, const void*, uint32_t, int, int);
	using ReceiveMessagesFn = int (__cdecl*)(void*, int, SteamNetworkingMessage**, int);
	using GetConnectionInfoFn = int (__cdecl*)(void*, const SteamIdentity*, uint8_t*, SteamRealTimeStatus*);
	using GetLocalTimestampFn = int64_t (__cdecl*)(void*);
	using ReleaseMessageFn = void (__cdecl*)(SteamNetworkingMessage*);

	AccessorFn g_messagesAccessor = nullptr;
	AccessorFn g_utilsAccessor = nullptr;
	SendMessageToUserFn g_sendToUser = nullptr;
	ReceiveMessagesFn g_receiveMessages = nullptr;
	GetConnectionInfoFn g_getConnInfo = nullptr;
	GetLocalTimestampFn g_getLocalTimestamp = nullptr;
	ReleaseMessageFn g_releaseMessage = nullptr;

	template <typename T>
	T Export(HMODULE steam, const char* name)
	{
		return reinterpret_cast<T>(GetProcAddress(steam, name));
	}

	void* SafeAccessor(AccessorFn fn)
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

	SteamIdentity MakeIdentity(uint64_t steamId)
	{
		SteamIdentity id = {};
		id.type = kIdentitySteamId;
		id.size = sizeof(uint64_t);
		id.steamId = steamId;
		return id;
	}

	void ReleaseMsg(SteamNetworkingMessage* msg)
	{
		if (msg == nullptr)
			return;

		__try
		{
			if (g_releaseMessage != nullptr)
				g_releaseMessage(msg);
			else if (msg->release != nullptr)
				msg->release(msg);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
		}
	}
}

namespace GekkoAddon::Infra
{
	bool SteamMessagesTransport::Initialize()
	{
		if (m_ready)
			return true;

		const HMODULE steam = GetModuleHandleA("steam_api.dll");
		if (steam == nullptr)
			return false;

		g_messagesAccessor = Export<AccessorFn>(steam, "SteamAPI_SteamNetworkingMessages_SteamAPI_v002");
		g_utilsAccessor = Export<AccessorFn>(steam, "SteamAPI_SteamNetworkingUtils_SteamAPI_v004");
		if (g_utilsAccessor == nullptr)
			g_utilsAccessor = Export<AccessorFn>(steam, "SteamAPI_SteamNetworkingUtils_SteamAPI_v003"); // MBTL ships v003; UNI2 ships v004.
		g_sendToUser = Export<SendMessageToUserFn>(steam, "SteamAPI_ISteamNetworkingMessages_SendMessageToUser");
		g_receiveMessages = Export<ReceiveMessagesFn>(steam, "SteamAPI_ISteamNetworkingMessages_ReceiveMessagesOnChannel");
		g_getConnInfo = Export<GetConnectionInfoFn>(steam, "SteamAPI_ISteamNetworkingMessages_GetSessionConnectionInfo");
		g_getLocalTimestamp = Export<GetLocalTimestampFn>(steam, "SteamAPI_ISteamNetworkingUtils_GetLocalTimestamp");
		g_releaseMessage = Export<ReleaseMessageFn>(steam, "SteamAPI_SteamNetworkingMessage_t_Release");

		if (g_messagesAccessor == nullptr || g_sendToUser == nullptr || g_receiveMessages == nullptr)
			return false;

		if (SafeAccessor(g_messagesAccessor) == nullptr)
			return false;

		m_ready = true;
		return true;
	}

	bool SteamMessagesTransport::Send(uint64_t peerSteamId, const void* data, uint32_t length, int channel) const
	{
		if (!m_ready || peerSteamId == 0 || data == nullptr || length == 0 || length > 2048)
			return false;

		void* const msgs = SafeAccessor(g_messagesAccessor);
		if (msgs == nullptr)
			return false;

		const SteamIdentity id = MakeIdentity(peerSteamId);
		__try
		{
			return g_sendToUser(msgs, &id, data, length, kSendFlags, channel) == 1;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}

	int SteamMessagesTransport::Receive(int channel, ReceivedMessage* outMessages, int maxMessages) const
	{
		if (!m_ready || outMessages == nullptr || maxMessages <= 0)
			return 0;

		void* const msgs = SafeAccessor(g_messagesAccessor);
		if (msgs == nullptr)
			return 0;

		SteamNetworkingMessage* raw[64] = {};
		const int cap = (std::min)(maxMessages, 64);
		int count = 0;

		__try
		{
			count = g_receiveMessages(msgs, channel, raw, cap);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return 0;
		}

		count = std::clamp(count, 0, cap);

		int written = 0;
		for (int i = 0; i < count; ++i)
		{
			SteamNetworkingMessage* const m = raw[i];
			if (m == nullptr)
				continue;

			if (m->data != nullptr && m->size > 0 && static_cast<size_t>(m->size) <= sizeof(outMessages[written].payload) &&
				m->identityPeer.type == kIdentitySteamId)
			{
				ReceivedMessage& dst = outMessages[written++];
				dst.senderSteamId = m->identityPeer.steamId;
				dst.recvTimeUs = m->usecTimeReceived;
				dst.size = static_cast<uint32_t>(m->size);
				memcpy(dst.payload, m->data, dst.size);
			}

			ReleaseMsg(m);
		}

		return written;
	}

	void SteamMessagesTransport::Drain(int channel) const
	{
		if (!m_ready)
			return;

		ReceivedMessage discard[8];
		for (int pass = 0; pass < 16; ++pass)
		{
			if (Receive(channel, discard, 8) == 0)
				return;
		}
	}

	bool SteamMessagesTransport::TakeAnyFrom(uint64_t peerSteamId, int channel) const
	{
		if (peerSteamId == 0)
			return false;

		ReceivedMessage messages[kTakeBatch];
		const int count = Receive(channel, messages, kTakeBatch);
		return std::any_of(messages, messages + count,
			[peerSteamId](const ReceivedMessage& message) { return message.senderSteamId == peerSteamId; });
	}

	int SteamMessagesTransport::QueryPingMs(uint64_t peerSteamId) const
	{
		if (!m_ready || peerSteamId == 0 || g_getConnInfo == nullptr)
			return -1;

		void* const msgs = SafeAccessor(g_messagesAccessor);
		if (msgs == nullptr)
			return -1;

		const SteamIdentity id = MakeIdentity(peerSteamId);
		SteamRealTimeStatus status = {};

		__try
		{
			const int state = g_getConnInfo(msgs, &id, nullptr, &status);
			if (state == 3 && status.ping > 0)
				return status.ping;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
		}

		return -1;
	}

	int64_t SteamMessagesTransport::LocalTimestampUs() const
	{
		if (!m_ready || g_getLocalTimestamp == nullptr)
			return 0;

		void* const utils = SafeAccessor(g_utilsAccessor);
		if (utils == nullptr)
			return 0;

		__try
		{
			return g_getLocalTimestamp(utils);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return 0;
		}
	}
}
