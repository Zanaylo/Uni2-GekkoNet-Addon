#pragma once

#include <cstddef>
#include <cstdint>

namespace GekkoAddon::Infra
{
	constexpr int kGgpoOk = 0;
	constexpr int kGgpoErrorInvalidHandle = 3;
	constexpr int kGgpoErrorNotSynchronized = 4;
	constexpr int kGgpoErrorPredictionThreshold = 5;

	constexpr int kGgpoPlayerTypeLocal = 0;
	constexpr int kGgpoPlayerTypeRemote = 1;
	constexpr int kGgpoPlayerTypeSpectator = 2;

	constexpr int kGgpoEventConnected = 1000;
	constexpr int kGgpoEventSynchronizing = 1001;
	constexpr int kGgpoEventSynchronized = 1002;
	constexpr int kGgpoEventRunning = 1003;
	constexpr int kGgpoEventDisconnected = 1004;

	constexpr uint32_t kPeerStateSyncing = 0;
	constexpr uint32_t kPeerStateRunning = 2;
	constexpr uint32_t kPeerStateDisconnected = 3;

	struct GgpoEvent
	{
		int32_t code;
		int32_t values[7];
	};

	struct GgpoPlayer
	{
		int32_t size;
		int32_t type;
		int32_t playerNum;
		uint32_t reserved;
		char ipAddress[32];
		uint16_t port;
		uint16_t pad;
		uint32_t reserved2;
		uint32_t steamLow;
		uint32_t steamHigh;
	};
	static_assert(sizeof(GgpoPlayer) == 0x40, "GGPOPlayer size mismatch");

	struct MbtlGgpoPlayer
	{
		int32_t size;
		int32_t type;
		int32_t playerNum;
		char ipAddress[32];
		uint16_t port;
		uint16_t pad;
	};
	static_assert(sizeof(MbtlGgpoPlayer) == 0x30, "MBTL GGPOPlayer size mismatch");

	struct GgpoNetworkStats
	{
		struct
		{
			int32_t sendQueueLen;
			int32_t recvQueueLen;
			int32_t ping;
			int32_t kbpsSent;
		} network;
		struct
		{
			int32_t localFramesBehind;
			int32_t remoteFramesBehind;
		} timesync;
	};
	static_assert(sizeof(GgpoNetworkStats) == 24, "GGPONetworkStats is six ints in uni2.exe");

	struct GgpoCallbacks
	{
		bool (__cdecl* beginGame)(const char* game);
		bool (__cdecl* saveGameState)(unsigned char** buffer, int* len, int* checksum, int frame);
		bool (__cdecl* loadGameState)(unsigned char* buffer, int len, int framesRolledBack);
		bool (__cdecl* logGameState)();
		bool (__cdecl* stub)();
		void (__cdecl* freeBuffer)(void* buffer);
		bool (__cdecl* advanceFrame)(int flags);
		bool (__cdecl* onEvent)(GgpoEvent* info);
	};
	static_assert(sizeof(GgpoCallbacks) == 0x20, "GGPOSessionCallbacks size mismatch");

	using AddPlayerFn = int (__fastcall*)(void* self, void* edx, const GgpoPlayer* player, int* handle);
	using AddPlayerWithSteamIdFn = int (__fastcall*)(
		void* self, void* edx, const MbtlGgpoPlayer* player, int* handle, const uint64_t* steamId);

	template <typename AddPlayer>
	struct SessionVTableOf
	{
		void* (__fastcall* scalarDeletingDtor)(void* self, void* edx, uint32_t flags);
		int (__fastcall* doPoll)(void* self, void* edx, int timeout, int extra);
		AddPlayer addPlayer;
		int (__fastcall* addLocalInput)(void* self, void* edx, int handle, void* values, int size);
		int (__fastcall* syncInput)(void* self, void* edx, void* values, int size, int* disconnectFlags);
		int (__fastcall* incrementFrame)(void* self, void* edx);
		int (__fastcall* chat)(void* self, void* edx, const char* text);
		int (__fastcall* disconnectPlayer)(void* self, void* edx, int handle);
		int (__fastcall* getNetworkStats)(void* self, void* edx, int handle, GgpoNetworkStats* stats);
		int (__fastcall* logv)(void* self, void* edx, const char* fmt, void* args);
		int (__fastcall* setFrameDelay)(void* self, void* edx, int handle, int delay);
		int (__fastcall* setDisconnectTimeout)(void* self, void* edx, int timeout);
		int (__fastcall* setDisconnectNotifyStart)(void* self, void* edx, int timeout);
		int (__fastcall* setExtraTimeout)(void* self, void* edx, int timeout);
		bool (__fastcall* isSynchronizing)(void* self, void* edx);
		void (__fastcall* onLoopPoll)(void* self, void* edx, void* arg);
	};

	using GgpoSessionVTable = SessionVTableOf<AddPlayerFn>;
	using GgpoSessionVTableWithSteamId = SessionVTableOf<AddPlayerWithSteamIdFn>;

	using StartSessionFn = void (__fastcall*)(void* holder, void* edx);
	using Peer2PeerCtorFn = void* (__fastcall*)(
		void* self, void* edx, GgpoCallbacks* callbacks, const char* game,
		uint32_t localPort, uint32_t numPlayers, uint32_t inputSize);
	using OperatorDeleteSizedFn = void (__cdecl*)(void* ptr, size_t size);
	using SerializeBattleStateFn = int (__stdcall*)(int full, void* buffer, void** outPtr);

	inline const GgpoSessionVTable* ReadSessionVTable(void* session)
	{
		if (session == nullptr)
			return nullptr;

		return *reinterpret_cast<const GgpoSessionVTable**>(session);
	}
}
