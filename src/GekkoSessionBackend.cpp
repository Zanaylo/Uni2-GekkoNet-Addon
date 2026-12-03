#include "GekkoSessionBackend.h"

#include "NegotiationProtocol.h"
#include "SteamTransport.h"

#include <gekkonet.h>

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <random>

namespace GekkoAddon
{
	namespace
	{
		constexpr uintptr_t kRvaStartSessionFromDescription = 0x1c21c0;
		constexpr uintptr_t kRvaPeer2PeerCtor = 0x09d110;
		constexpr uintptr_t kRvaSpectatorFactory = 0x09e840;
		constexpr uintptr_t kRvaOperatorDeleteSized = 0x099082;
		constexpr uintptr_t kRvaSerializeBattleState = 0x1bff80;

		constexpr uintptr_t kRvaGgpoSession = 0x4448858;
		constexpr uintptr_t kRvaGgpoSavedFrames = 0x4448854;
		constexpr uintptr_t kRvaNetplayFrame = 0x5a49a4;
		constexpr uintptr_t kRvaRollbackCount = 0x845194;
		constexpr uintptr_t kRvaTimeSyncPendingStalls = 0x38c5a9c;
		constexpr uintptr_t kRvaTimeSyncLevel = 0x3802a5c;
		constexpr uintptr_t kRvaFrameWaitHasQpc = 0x848e48;
		constexpr uintptr_t kRvaFrameWaitFrequency = 0x848e50;
		constexpr uintptr_t kRvaFrameWaitStart = 0x848e68;
		constexpr uintptr_t kRvaSessionManagerLobbyId = 0x849031;

		constexpr uintptr_t kDescGgpo = 0x00;
		constexpr uintptr_t kDescOfflineFlag = 0x04;
		constexpr uintptr_t kDescLocalIndex = 0x08;
		constexpr uintptr_t kDescRemoteSteamLow = 0x5c;
		constexpr uintptr_t kDescRemoteSteamHigh = 0x60;
		constexpr uintptr_t kDescSpectatorEntries = 0x64;
		constexpr uintptr_t kDescSpectatorStride = 0x4c;
		constexpr uintptr_t kDescSpectatorSteamLow = 0x44;
		constexpr uintptr_t kDescSpectatorSteamHigh = 0x48;
		constexpr uintptr_t kDescSpectatorCount = 0x278;

		constexpr int kMaxSpectators = 7;
		constexpr int kMaxGgpoPlayers = 2 + kMaxSpectators;
		constexpr int kHistorySlots = 65536;
		constexpr uint32_t kSpectatorFallbackMs = 3500;
		constexpr unsigned char kSpectatorBufferFrames = 4;

		constexpr size_t kPeer2PeerAllocationBytes = 0x5d890;
		constexpr size_t kInputBytesPerPlayer = 16;
		constexpr size_t kTotalInputBytes = 32;
		constexpr uint32_t kStateBufferBytes = 0x80000;

		constexpr int kGgpoOk = 0;
		constexpr int kGgpoErrorNotSynchronized = 4;
		constexpr int kGgpoErrorPredictionThreshold = 5;
		constexpr int kGgpoErrorInvalidHandle = 3;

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

		struct GgpoNetworkStats
		{
			struct
			{
				int32_t sendQueueLen;
				int32_t ping;
				int32_t kbpsSent;
			} network;
			struct
			{
				int32_t localFramesBehind;
				int32_t remoteFramesBehind;
			} timesync;
		};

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

		using StartSessionFn = void (__fastcall*)(void* holder, void* edx);
		using Peer2PeerCtorFn = void* (__fastcall*)(
			void* self, void* edx, GgpoCallbacks* callbacks, const char* game,
			uint32_t localPort, uint32_t numPlayers, uint32_t inputSize);
		using OperatorDeleteSizedFn = void (__cdecl*)(void* ptr, size_t size);
		using SerializeBattleStateFn = int (__stdcall*)(int full, void* buffer, void** outPtr);

		Uni2AddonHost g_hostCopy = {};
		const Uni2AddonHost* g_host = nullptr;
		Config g_config = {};

		StartSessionFn g_origStartSession = nullptr;
		Peer2PeerCtorFn g_origPeer2PeerCtor = nullptr;
		void* g_origSpectatorFactory = nullptr;
		OperatorDeleteSizedFn g_fnOperatorDelete = nullptr;
		SerializeBattleStateFn g_fnSerializeState = nullptr;
		void* g_startSessionTarget = nullptr;
		void* g_peer2PeerCtorTarget = nullptr;
		void* g_spectatorFactoryTarget = nullptr;

		struct PendingContext
		{
			bool armed = false;
			uint64_t localSteamId = 0;
			uint64_t remoteSteamId = 0;
			LobbyPeerKnowledge lobbyKnowledge = LobbyPeerKnowledge::Unknown;
			int spectatorCount = 0;
			uint64_t spectators[kMaxSpectators] = {};
		};

		PendingContext g_pending = {};

		class HybridSession;
		class HybridSpectatorSession;
		SRWLOCK g_sessionLock = SRWLOCK_INIT;
		std::atomic<HybridSession*> g_activeSession{ nullptr };
		std::atomic<HybridSpectatorSession*> g_activeSpectator{ nullptr };

		void LogMsg(int level, const char* fmt, ...)
		{
			if (g_host == nullptr || g_host->log == nullptr)
				return;

			char buffer[512] = {};
			va_list args;
			va_start(args, fmt);
			vsnprintf(buffer, sizeof(buffer), fmt, args);
			va_end(args);
			g_host->log(level, buffer);
		}

		void ShowToast(int kind, const char* fmt, ...)
		{
			if (!g_config.showToast || g_host == nullptr || g_host->showToast == nullptr)
				return;

			char buffer[256] = {};
			va_list args;
			va_start(args, fmt);
			vsnprintf(buffer, sizeof(buffer), fmt, args);
			va_end(args);
			g_host->showToast(kind, "GekkoNet", buffer);
		}

		uint64_t ReadLobbyId()
		{
			if (g_host == nullptr || g_host->rvaToAddress == nullptr || g_host->readMemory == nullptr)
				return 0;

			const uintptr_t addr = g_host->rvaToAddress(kRvaSessionManagerLobbyId);

			if (addr == 0)
				return 0;

			uint32_t low = 0;
			uint32_t high = 0;

			if (!g_host->readMemory(&low, addr, sizeof(low)) ||
				!g_host->readMemory(&high, addr + 4, sizeof(high)))
			{
				return 0;
			}

			const uint64_t id = (static_cast<uint64_t>(high) << 32) | low;
			const bool isLobby = ((id >> 56) & 0xffu) == 1u && ((id >> 52) & 0x0fu) == 8u;
			return isLobby ? id : 0;
		}

		uint32_t ReadDwordRva(uintptr_t rva)
		{
			if (g_host == nullptr)
				return 0;

			uint32_t value = 0;
			g_host->readMemory(&value, g_host->rvaToAddress(rva), sizeof(value));
			return value;
		}

		void WriteDwordRva(uintptr_t rva, uint32_t value)
		{
			if (g_host == nullptr)
				return;

			g_host->writeMemory(g_host->rvaToAddress(rva), &value, sizeof(value));
		}

		uint32_t HashBytes(const uint8_t* data, uint32_t length)
		{
			uint32_t hash = 2166136261u;
			uint32_t i = 0;

			for (; i + 4 <= length; i += 4)
			{
				uint32_t word = 0;
				memcpy(&word, data + i, sizeof(word));
				hash ^= word;
				hash *= 16777619u;
				hash = (hash << 13) | (hash >> 19);
			}

			for (; i < length; ++i)
			{
				hash ^= data[i];
				hash *= 16777619u;
			}

			return hash;
		}

		uint32_t NextNonce()
		{
			std::random_device rd;
			const uint32_t value = rd();
			return value != 0 ? value : 1u;
		}

		struct GgpoSessionVTable
		{
			void* (__fastcall* scalarDeletingDtor)(void* self, void* edx, uint32_t flags);
			int (__fastcall* doPoll)(void* self, void* edx, int timeout, int extra);
			int (__fastcall* addPlayer)(void* self, void* edx, const GgpoPlayer* player, int* handle);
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

		class HybridSession
		{
		public:
			// Constructed in-place inside UNI2's 0x5d890 Peer2PeerBackend allocation so fallback can construct stock Peer2PeerBackend in-place.
			const GgpoSessionVTable* m_vtable = nullptr;

			HybridSession(
				const GgpoCallbacks& callbacks,
				const char* game,
				uint32_t localPort,
				uint32_t numPlayers,
				uint32_t inputSize,
				const PendingContext& ctx)
				: m_vtable(&kVTable)
				, m_callbacks(callbacks)
				, m_localPort(localPort)
				, m_numPlayers(numPlayers)
				, m_inputSize(inputSize)
				, m_localSteamId(ctx.localSteamId)
				, m_remoteSteamId(ctx.remoteSteamId)
			{
				strncpy_s(m_gameName, game != nullptr ? game : "battle", _TRUNCATE);

				SteamTransport& transport = SteamTransport::Instance();
				transport.ClearAllowedPeers();
				transport.AddAllowedPeer(m_remoteSteamId);

				for (int i = 0; i < ctx.spectatorCount && i < kMaxSpectators; ++i)
					transport.AddAllowedPeer(ctx.spectators[i]);

				transport.DrainNegotiation();
				transport.DrainGekkoChannel();

				m_nonce = NextNonce();
				m_negotiation.Begin(
					m_localSteamId,
					m_remoteSteamId,
					m_nonce,
					g_config,
					ctx.lobbyKnowledge,
					GetTickCount());

				if (m_callbacks.beginGame != nullptr)
					m_callbacks.beginGame(m_gameName);

				g_activeSession.store(this, std::memory_order_release);
				LogMsg(UNI2_LOG_INFO, "GekkoNet: negotiating session with %llu (lobby=%d, spectators=%d)",
					static_cast<unsigned long long>(m_remoteSteamId), static_cast<int>(ctx.lobbyKnowledge),
					ctx.spectatorCount);
			}

			~HybridSession()
			{
				AcquireSRWLockExclusive(&g_sessionLock);
				if (g_activeSession.load(std::memory_order_acquire) == this)
					g_activeSession.store(nullptr, std::memory_order_release);

				if (m_gekko != nullptr)
				{
					try
					{
						if (m_localGekkoHandle >= 0)
							gekko_disconnect_actor(m_gekko, m_localGekkoHandle);

						gekko_destroy(&m_gekko);
					}
					catch (...)
					{
					}
					m_gekko = nullptr;
				}
				ReleaseSRWLockExclusive(&g_sessionLock);

				SteamTransport::Instance().ClearAllowedPeers();
			}

			int GetConfirmedFrame() const
			{
				if (m_mode != BackendMode::GekkoNet || m_gekko == nullptr || !m_history)
					return -1;

				const int confirmed = gekko_confirmed_frame(m_gekko);
				return (std::min)(confirmed, m_maxRecordedFrame);
			}

			bool ReadConfirmedInput(int frame, uint8_t* out32) const
			{
				if (frame < 0 || out32 == nullptr || !m_history || frame > GetConfirmedFrame())
					return false;

				const FrameSlot& slot = m_history[static_cast<size_t>(frame) & (kHistorySlots - 1)];

				if (slot.frame != frame)
					return false;

				memcpy(out32, slot.data, kTotalInputBytes);
				return true;
			}

			bool QueryStatus(Uni2NetSessionStatus& out)
			{
				out = {};
				out.peerSteamId = m_remoteSteamId;
				out.players = 2;
				out.spectators = m_spectatorCount;
				out.synchronizing = m_synchronizing;
				out.isSpectator = false;

				if (m_mode == BackendMode::GekkoNet && m_gekko != nullptr && m_remoteGekkoHandle >= 0)
				{
					out.peerState = m_remoteDisconnected ? kPeerStateDisconnected
						: (m_synchronizing ? kPeerStateSyncing : kPeerStateRunning);

					GekkoNetworkStats net = {};
					gekko_network_stats(m_gekko, m_remoteGekkoHandle, &net);
					out.pingMs = net.avg_ping > 0.5f ? static_cast<int32_t>(std::lround(net.avg_ping))
						: static_cast<int32_t>(net.last_ping);
					out.kbpsSent = static_cast<int32_t>(std::lround(net.kb_sent));

					const float ahead = gekko_frames_ahead(m_gekko);
					out.localFramesBehind = ahead < 0.0f ? static_cast<int32_t>(std::lround(-ahead)) : 0;
					out.remoteFramesBehind = ahead > 0.0f ? static_cast<int32_t>(std::lround(ahead)) : 0;
					return true;
				}

				out.peerState = kPeerStateSyncing;
				return true;
			}

		private:
			void FireEvent(int code, int v0 = 0, int v1 = 0, int v2 = 0)
			{
				if (m_callbacks.onEvent == nullptr)
					return;

				GgpoEvent ev = {};
				ev.code = code;
				ev.values[0] = v0;
				ev.values[1] = v1;
				ev.values[2] = v2;
				m_callbacks.onEvent(&ev);
			}

			bool ActivateGekkoNet(const NegotiatedParams& agreed)
			{
				GekkoNetAdapter* const adapter = SteamTransport::Instance().Adapter();

				if (adapter == nullptr || !gekko_create(&m_gekko, GekkoGameSession) || m_gekko == nullptr)
					return false;

				m_agreed = agreed;

				GekkoConfig cfg = {};
				cfg.num_players = 2;
				cfg.max_spectators = kMaxSpectators;
				cfg.max_input_prediction_window = static_cast<unsigned char>(agreed.maxPrediction);
				cfg.spectator_delay = 0;
				cfg.input_size = kInputBytesPerPlayer;
				cfg.state_size = kStateBufferBytes;
				cfg.limited_saving = false;
				cfg.desync_detection = agreed.desyncCheck;
				cfg.check_distance = 0;

				gekko_start(m_gekko, &cfg);
				gekko_net_adapter_set(m_gekko, adapter);

				m_spectatorCount = 0;
				SteamTransport& transport = SteamTransport::Instance();
				transport.ClearAllowedPeers();

				// Add active players in strict playerNum order (1 -> handle 0, 2 -> handle 1)
				// so P1/P2 input slots always match UNI2 regardless of addPlayer() call order.
				int orderedPlayers[2] = { -1, -1 };
				for (int i = 0; i < m_playerCount; ++i)
				{
					const GgpoPlayer& p = m_players[i];
					if (p.type == 2)
						continue;

					const int slot = (p.playerNum == 1) ? 0 : (p.playerNum == 2 ? 1 : -1);
					if (slot >= 0 && orderedPlayers[slot] < 0)
						orderedPlayers[slot] = i;
				}

				for (int slot = 0; slot < 2; ++slot)
				{
					const int idx = orderedPlayers[slot];
					if (idx < 0)
						continue;

					const GgpoPlayer& p = m_players[idx];
					if (p.type == 0)
					{
						m_localGekkoHandle = gekko_add_actor(m_gekko, GekkoLocalPlayer, nullptr);
						m_localGgpoHandle = p.playerNum;
					}
					else
					{
						uint64_t peerId = (static_cast<uint64_t>(p.steamHigh) << 32) | p.steamLow;
						if (peerId == 0)
							peerId = m_remoteSteamId;

						transport.AddAllowedPeer(peerId);
						GekkoNetAddress addr = {};
						addr.data = &peerId;
						addr.size = sizeof(peerId);
						m_remoteGekkoHandle = gekko_add_actor(m_gekko, GekkoRemotePlayer, &addr);
						m_remoteGgpoHandle = p.playerNum;
					}
				}

				// Then add room spectators.
				for (int i = 0; i < m_playerCount; ++i)
				{
					const GgpoPlayer& p = m_players[i];
					if (p.type != 2)
						continue;

					const uint64_t peerId = (static_cast<uint64_t>(p.steamHigh) << 32) | p.steamLow;
					if (peerId == 0)
						continue;

					transport.AddAllowedPeer(peerId);
					GekkoNetAddress specAddr = {};
					specAddr.data = const_cast<uint64_t*>(&peerId);
					specAddr.size = sizeof(peerId);

					if (gekko_add_actor(m_gekko, GekkoSpectator, &specAddr) >= 0)
						++m_spectatorCount;
				}

				if (m_localGekkoHandle < 0 || m_remoteGekkoHandle < 0)
				{
					gekko_destroy(&m_gekko);
					m_gekko = nullptr;
					return false;
				}

				m_history = std::make_unique<FrameSlot[]>(kHistorySlots);

				for (int i = 0; i < kHistorySlots; ++i)
					m_history[i].frame = -1;

				m_maxRecordedFrame = -1;

				const int effectiveDelay = g_config.inputDelayOverride >= 0
					? g_config.inputDelayOverride
					: m_frameDelay;
				const int clampedDelay = (std::max)(0, (std::min)(effectiveDelay, 10));
				gekko_set_local_delay(m_gekko, m_localGekkoHandle, static_cast<unsigned char>(clampedDelay));

				if (g_config.runahead > 0)
				{
					const int clampedRunahead = (std::min)(g_config.runahead, 2);
					gekko_set_runahead(m_gekko, static_cast<unsigned char>(clampedRunahead));
				}

				gekko_set_disconnect_timeout(m_gekko, static_cast<unsigned int>(m_disconnectTimeout > 0 ? m_disconnectTimeout : 8000));

				m_mode = BackendMode::GekkoNet;
				m_processedPollEvents = 0;
				m_synchronizing = true;
				m_remoteConnectedNotified = false;
				m_remoteDisconnected = false;

				LogMsg(UNI2_LOG_INFO, "GekkoNet: active vs %llu (delay=%df, maxRB=%df, runahead=%df, desync=%d, spectators=%d)",
					static_cast<unsigned long long>(m_remoteSteamId), clampedDelay, agreed.maxPrediction,
					g_config.runahead, agreed.desyncCheck ? 1 : 0, m_spectatorCount);
				ShowToast(UNI2_TOAST_SUCCESS, "Active (delay %df, max RB %df)", clampedDelay, agreed.maxPrediction);
				return true;
			}

			void RecordFrameInput(int frame, const void* inputs, uint32_t length)
			{
				if (!m_history || frame < 0 || inputs == nullptr || length == 0)
					return;

				FrameSlot& slot = m_history[static_cast<size_t>(frame) & (kHistorySlots - 1)];
				slot.frame = frame;
				memset(slot.data, 0, sizeof(slot.data));
				memcpy(slot.data, inputs, (std::min)(static_cast<size_t>(length), kTotalInputBytes));

				if (frame > m_maxRecordedFrame)
					m_maxRecordedFrame = frame;
			}

			void ProcessSessionEvents(bool fromUpdateSession)
			{
				if (m_gekko == nullptr)
					return;

				int count = 0;
				GekkoSessionEvent** const events = gekko_session_events(m_gekko, &count);

				const int startIndex = fromUpdateSession ? 0 : m_processedPollEvents;

				if (fromUpdateSession)
					m_processedPollEvents = 0;

				for (int i = startIndex; i < count; ++i)
				{
					const GekkoSessionEvent* const ev = events[i];

					if (ev == nullptr)
						continue;

					switch (ev->type)
					{
					case GekkoPlayerSyncing:
						if (ev->data.syncing.handle == m_remoteGekkoHandle)
						{
							FireEvent(kGgpoEventSynchronizing, m_remoteGgpoHandle > 0 ? m_remoteGgpoHandle : (ev->data.syncing.handle + 1),
								ev->data.syncing.current, ev->data.syncing.max);
						}
						break;

					case GekkoPlayerConnected:
						if (ev->data.connected.handle == m_remoteGekkoHandle)
						{
							if (!m_remoteConnectedNotified)
							{
								m_remoteConnectedNotified = true;
								const int peerHandle = m_remoteGgpoHandle > 0 ? m_remoteGgpoHandle : (ev->data.connected.handle + 1);
								FireEvent(kGgpoEventConnected, peerHandle);
								FireEvent(kGgpoEventSynchronized, peerHandle);

								if (m_spectatorCount == 0 && m_synchronizing)
								{
									m_synchronizing = false;
									FireEvent(kGgpoEventRunning);
									LogMsg(UNI2_LOG_INFO, "GekkoNet: peer %llu synchronized, starting battle",
										static_cast<unsigned long long>(m_remoteSteamId));
								}
							}
						}
						else
						{
							LogMsg(UNI2_LOG_INFO, "GekkoNet: spectator handle %d connected", ev->data.connected.handle);
						}
						break;

					case GekkoSessionStarted:
						if (m_synchronizing)
						{
							if (!m_remoteConnectedNotified)
							{
								m_remoteConnectedNotified = true;
								const int peerHandle = m_remoteGgpoHandle > 0 ? m_remoteGgpoHandle : (m_remoteGekkoHandle + 1);
								FireEvent(kGgpoEventConnected, peerHandle);
								FireEvent(kGgpoEventSynchronized, peerHandle);
							}

							m_synchronizing = false;
							FireEvent(kGgpoEventRunning);
							LogMsg(UNI2_LOG_INFO, "GekkoNet: session started with %d spectator(s)", m_spectatorCount);
						}
						break;

					case GekkoPlayerDisconnected:
					{
						const int disconnectedGekko = ev->data.disconnected.handle;

						// Spectator drops must never disconnect the active players.
						if (disconnectedGekko != m_remoteGekkoHandle)
						{
							LogMsg(UNI2_LOG_INFO, "GekkoNet: spectator handle %d disconnected", disconnectedGekko);
							break;
						}

						m_remoteDisconnected = true;

						if (disconnectedGekko >= 0 && disconnectedGekko < 2)
							m_disconnectFlags |= (1 << disconnectedGekko);

						FireEvent(kGgpoEventDisconnected, m_remoteGgpoHandle > 0 ? m_remoteGgpoHandle : (disconnectedGekko + 1));
						LogMsg(UNI2_LOG_WARN, "GekkoNet: peer handle %d disconnected", disconnectedGekko + 1);
						break;
					}

					case GekkoDesyncDetected:
						++m_desyncCount;
						LogMsg(UNI2_LOG_ERROR, "GekkoNet: DESYNC at frame %d (local=0x%08x remote=0x%08x)",
							ev->data.desynced.frame, ev->data.desynced.local_checksum, ev->data.desynced.remote_checksum);

						if (m_desyncCount == 1)
							ShowToast(UNI2_TOAST_WARNING, "Desync detected at frame %d", ev->data.desynced.frame);
						break;

					default:
						break;
					}
				}

				if (!fromUpdateSession)
					m_processedPollEvents = count;
			}

			void ExecuteSave(const GekkoGameEvent::GekkoEventData::GekkoSave& save)
			{
				if (save.state == nullptr || save.state_len == nullptr)
					return;

				uint32_t written = 0;

				if (g_fnSerializeState != nullptr)
				{
					void* dummyPtr = save.state;
					const int bytes = g_fnSerializeState(1, save.state, &dummyPtr);

					if (bytes > 0 && static_cast<uint32_t>(bytes) <= kStateBufferBytes)
					{
						written = static_cast<uint32_t>(bytes);
						WriteDwordRva(kRvaGgpoSavedFrames, ReadDwordRva(kRvaGgpoSavedFrames) + 1);
					}
				}

				if (written == 0 && m_callbacks.saveGameState != nullptr)
				{
					unsigned char* buf = nullptr;
					int len = 0;
					int checksum = 0;

					if (m_callbacks.saveGameState(&buf, &len, &checksum, save.frame) && buf != nullptr && len > 0)
					{
						written = static_cast<uint32_t>((std::min)(static_cast<uint32_t>(len), kStateBufferBytes));
						memcpy(save.state, buf, written);

						if (m_callbacks.freeBuffer != nullptr)
							m_callbacks.freeBuffer(buf);
					}
				}

				*save.state_len = written;

				if (save.checksum != nullptr)
					*save.checksum = (m_agreed.desyncCheck && written > 0) ? HashBytes(save.state, written) : 0u;
			}

			void ExecuteLoad(const GekkoGameEvent::GekkoEventData::GekkoLoad& load)
			{
				if (m_callbacks.loadGameState == nullptr || load.state == nullptr || load.state_len == 0)
					return;

				const int currentNetFrame = static_cast<int>(ReadDwordRva(kRvaNetplayFrame));
				const int framesRolledBack = (std::max)(0, currentNetFrame - (load.frame + 1));
				const uint32_t rollbacksBefore = ReadDwordRva(kRvaRollbackCount);

				m_callbacks.loadGameState(load.state, static_cast<int>(load.state_len), framesRolledBack);

				// load_game_state increments kRollbackCount unconditionally; don't inflate it on runahead rewinds.
				if (framesRolledBack == 0)
					WriteDwordRva(kRvaRollbackCount, rollbacksBefore);
			}

			void ApplySmoothPacing()
			{
				if (!g_config.smoothPacing || m_gekko == nullptr || m_synchronizing)
					return;

				const float ahead = gekko_frames_ahead(m_gekko);

				if (ahead < 0.25f)
					return;

				if (ahead >= 1.5f)
				{
					const uint32_t now = GetTickCount();

					if (now - m_lastStallMs >= 250)
					{
						m_lastStallMs = now;
						WriteDwordRva(kRvaTimeSyncPendingStalls, 1);
						WriteDwordRva(kRvaTimeSyncLevel, 0);
					}

					return;
				}

				if (ReadDwordRva(kRvaFrameWaitHasQpc) == 0 || g_host == nullptr)
					return;

				int64_t freq = 0;
				int64_t start = 0;

				if (!g_host->readMemory(&freq, g_host->rvaToAddress(kRvaFrameWaitFrequency), sizeof(freq)) ||
					!g_host->readMemory(&start, g_host->rvaToAddress(kRvaFrameWaitStart), sizeof(start)) ||
					freq <= 0)
				{
					return;
				}

				// Shift the frame-wait anchor slightly later so the local 60 Hz clock slows smoothly without dropping a frame.
				const double nudgeMs = (std::min)(0.35, static_cast<double>(ahead) * 0.22);
				const int64_t deltaTicks = static_cast<int64_t>((nudgeMs / 1000.0) * static_cast<double>(freq));

				if (deltaTicks > 0)
				{
					const int64_t updated = start + deltaTicks;
					g_host->writeMemory(g_host->rvaToAddress(kRvaFrameWaitStart), &updated, sizeof(updated));
				}
			}

			void PumpNegotiationTraffic()
			{
				WirePacket pkt = {};
				uint64_t sender = 0;
				const uint32_t now = GetTickCount();

				while (SteamTransport::Instance().ReceiveNegotiation(pkt, sender))
				{
					const NegotiationStep step = m_negotiation.OnPacket(pkt, sender, now);

					if (step.sendPacket)
						SteamTransport::Instance().SendNegotiation(m_remoteSteamId, step.packet);
				}
			}

			static void FallbackToPeer2Peer(HybridSession* self, FallbackReason reason)
			{
				const GgpoCallbacks callbacks = self->m_callbacks;
				char gameName[32] = {};
				strncpy_s(gameName, self->m_gameName, _TRUNCATE);
				const uint32_t localPort = self->m_localPort;
				const uint32_t numPlayers = self->m_numPlayers;
				const uint32_t inputSize = self->m_inputSize;
				const int playerCount = self->m_playerCount;
				GgpoPlayer players[kMaxGgpoPlayers] = {};

				for (int i = 0; i < playerCount && i < kMaxGgpoPlayers; ++i)
					players[i] = self->m_players[i];

				const int delayHandle = self->m_delayHandle;
				const int frameDelay = self->m_frameDelay;
				const int disconnectTimeout = self->m_disconnectTimeout;
				const int disconnectNotify = self->m_disconnectNotifyStart;
				const int extraTimeout = self->m_extraTimeout;
				const uint64_t remoteId = self->m_remoteSteamId;

				LogMsg(UNI2_LOG_INFO, "GekkoNet: falling back to vanilla GGPO vs %llu (%s)",
					static_cast<unsigned long long>(remoteId), FallbackReasonText(reason));
				ShowToast(UNI2_TOAST_INFO, "Fallback to GGPO (%s)", FallbackReasonText(reason));

				void* const rawBlock = self;
				self->~HybridSession();
				memset(rawBlock, 0, sizeof(HybridSession));

				g_origPeer2PeerCtor(rawBlock, nullptr, const_cast<GgpoCallbacks*>(&callbacks), gameName,
					localPort, numPlayers, inputSize);

				auto* const vt = *reinterpret_cast<const GgpoSessionVTable**>(rawBlock);

				if (disconnectTimeout > 0)
					vt->setDisconnectTimeout(rawBlock, nullptr, disconnectTimeout);

				if (disconnectNotify > 0)
					vt->setDisconnectNotifyStart(rawBlock, nullptr, disconnectNotify);

				if (extraTimeout > 0)
					vt->setExtraTimeout(rawBlock, nullptr, extraTimeout);

				for (int i = 0; i < playerCount && i < kMaxGgpoPlayers; ++i)
				{
					int handle = 0;
					vt->addPlayer(rawBlock, nullptr, &players[i], &handle);
				}

				if (delayHandle > 0)
					vt->setFrameDelay(rawBlock, nullptr, delayHandle, frameDelay);

				vt->doPoll(rawBlock, nullptr, 0, 0);
			}

			static void* __fastcall ThunkDtor(void* raw, void*, uint32_t flags)
			{
				auto* const self = static_cast<HybridSession*>(raw);
				self->~HybridSession();

				if ((flags & 1u) != 0 && g_fnOperatorDelete != nullptr)
					g_fnOperatorDelete(raw, kPeer2PeerAllocationBytes);

				return raw;
			}

			static int __fastcall ThunkDoPoll(void* raw, void*, int, int)
			{
				auto* const self = static_cast<HybridSession*>(raw);

				if (self->m_mode == BackendMode::Negotiating)
				{
					self->PumpNegotiationTraffic();

					if (self->m_negotiation.Mode() == BackendMode::Negotiating)
					{
						const bool ch1HasPacket = SteamTransport::Instance().HasChannel1Packet();
						const NegotiationStep step = self->m_negotiation.Tick(GetTickCount(), ch1HasPacket);

						if (step.sendPacket)
							SteamTransport::Instance().SendNegotiation(self->m_remoteSteamId, step.packet);
					}

					if (self->m_negotiation.Mode() == BackendMode::GekkoNet)
					{
						if (!self->ActivateGekkoNet(self->m_negotiation.Agreed()))
						{
							FallbackToPeer2Peer(self, FallbackReason::InitFailed);
							return kGgpoOk;
						}
					}
					else if (self->m_negotiation.Mode() == BackendMode::FallbackGgpo)
					{
						FallbackToPeer2Peer(self, self->m_negotiation.Reason());
						return kGgpoOk;
					}
				}

				if (self->m_mode == BackendMode::GekkoNet && self->m_gekko != nullptr)
				{
					self->PumpNegotiationTraffic();
					try
					{
						gekko_network_poll(self->m_gekko);
						self->ProcessSessionEvents(false);
					}
					catch (...)
					{
					}
				}

				return kGgpoOk;
			}

			static int __fastcall ThunkAddPlayer(void* raw, void*, const GgpoPlayer* player, int* handle)
			{
				auto* const self = static_cast<HybridSession*>(raw);

				if (player == nullptr || handle == nullptr)
					return kGgpoErrorInvalidHandle;

				if (self->m_playerCount < kMaxGgpoPlayers)
					self->m_players[self->m_playerCount++] = *player;

				*handle = player->type == 2 ? (self->m_playerCount) : player->playerNum;
				return kGgpoOk;
			}

			static int __fastcall ThunkAddLocalInput(void* raw, void*, int handle, void* values, int size)
			{
				auto* const self = static_cast<HybridSession*>(raw);

				if (self->m_mode != BackendMode::GekkoNet || self->m_gekko == nullptr || self->m_synchronizing)
					return kGgpoErrorNotSynchronized;

				const int gekkoHandle = (handle == self->m_localGgpoHandle && self->m_localGekkoHandle >= 0)
					? self->m_localGekkoHandle
					: (handle - 1);

				if (values == nullptr || size != static_cast<int>(kInputBytesPerPlayer) ||
					gekkoHandle < 0 || gekkoHandle >= 2)
				{
					return kGgpoErrorInvalidHandle;
				}

				self->m_eventCount = 0;
				self->m_nextEventIndex = 0;
				self->m_hasLiveInputs = false;

				try
				{
					gekko_add_local_input(self->m_gekko, gekkoHandle, values);
					self->m_events = gekko_update_session(self->m_gekko, &self->m_eventCount);
					self->ProcessSessionEvents(true);
				}
				catch (...)
				{
					return kGgpoErrorPredictionThreshold;
				}

				bool ranRollbackAdvance = false;

				while (self->m_nextEventIndex < self->m_eventCount)
				{
					GekkoGameEvent* const ev = self->m_events[self->m_nextEventIndex++];

					if (ev == nullptr)
						continue;

					if (ev->type == GekkoSaveEvent)
					{
						self->ExecuteSave(ev->data.save);
						continue;
					}

					if (ev->type == GekkoLoadEvent)
					{
						self->ExecuteLoad(ev->data.load);
						continue;
					}

					if (ev->type != GekkoAdvanceEvent)
						continue;

					const size_t copyBytes = (std::min)(static_cast<size_t>(ev->data.adv.input_len), kTotalInputBytes);
					self->RecordFrameInput(ev->data.adv.frame, ev->data.adv.inputs, static_cast<uint32_t>(copyBytes));

					if (ev->data.adv.rolling_back)
					{
						memset(self->m_resimInputs, 0, sizeof(self->m_resimInputs));

						if (ev->data.adv.inputs != nullptr && copyBytes > 0)
							memcpy(self->m_resimInputs, ev->data.adv.inputs, copyBytes);

						self->m_inResimAdvance = true;

						if (self->m_callbacks.advanceFrame != nullptr)
							self->m_callbacks.advanceFrame(0);

						self->m_inResimAdvance = false;
						ranRollbackAdvance = true;
						continue;
					}

					if (ranRollbackAdvance && self->m_callbacks.logGameState != nullptr)
						self->m_callbacks.logGameState();

					memset(self->m_liveInputs, 0, sizeof(self->m_liveInputs));

					if (ev->data.adv.inputs != nullptr && copyBytes > 0)
						memcpy(self->m_liveInputs, ev->data.adv.inputs, copyBytes);

					self->m_hasLiveInputs = true;
					return kGgpoOk;
				}

				if (ranRollbackAdvance && self->m_callbacks.logGameState != nullptr)
					self->m_callbacks.logGameState();

				return kGgpoErrorPredictionThreshold;
			}

			static int __fastcall ThunkSyncInput(void* raw, void*, void* values, int size, int* disconnectFlags)
			{
				auto* const self = static_cast<HybridSession*>(raw);

				if (disconnectFlags != nullptr)
					*disconnectFlags = self->m_disconnectFlags;

				if (values == nullptr || size <= 0)
					return kGgpoErrorInvalidHandle;

				const size_t copyBytes = (std::min)(static_cast<size_t>(size), kTotalInputBytes);

				if (self->m_inResimAdvance)
				{
					memcpy(values, self->m_resimInputs, copyBytes);
					return kGgpoOk;
				}

				if (!self->m_hasLiveInputs)
					return kGgpoErrorNotSynchronized;

				memcpy(values, self->m_liveInputs, copyBytes);
				self->m_hasLiveInputs = false;
				return kGgpoOk;
			}

			static int __fastcall ThunkIncrementFrame(void* raw, void*)
			{
				auto* const self = static_cast<HybridSession*>(raw);

				if (self->m_inResimAdvance || self->m_mode != BackendMode::GekkoNet || self->m_gekko == nullptr)
					return kGgpoOk;

				while (self->m_nextEventIndex < self->m_eventCount)
				{
					GekkoGameEvent* const ev = self->m_events[self->m_nextEventIndex++];

					if (ev == nullptr)
						continue;

					if (ev->type == GekkoSaveEvent)
					{
						self->ExecuteSave(ev->data.save);
						continue;
					}

					if (ev->type == GekkoLoadEvent)
					{
						self->ExecuteLoad(ev->data.load);
						continue;
					}

					if (ev->type == GekkoAdvanceEvent)
					{
						const size_t copyBytes = (std::min)(static_cast<size_t>(ev->data.adv.input_len), kTotalInputBytes);
						self->RecordFrameInput(ev->data.adv.frame, ev->data.adv.inputs, static_cast<uint32_t>(copyBytes));
						memset(self->m_resimInputs, 0, sizeof(self->m_resimInputs));

						if (ev->data.adv.inputs != nullptr && copyBytes > 0)
							memcpy(self->m_resimInputs, ev->data.adv.inputs, copyBytes);

						self->m_inResimAdvance = true;

						if (self->m_callbacks.advanceFrame != nullptr)
							self->m_callbacks.advanceFrame(0);

						self->m_inResimAdvance = false;
					}
				}

				self->ApplySmoothPacing();
				return kGgpoOk;
			}

			static int __fastcall ThunkChat(void*, void*, const char*)
			{
				return kGgpoOk;
			}

			static int __fastcall ThunkDisconnectPlayer(void* raw, void*, int handle)
			{
				auto* const self = static_cast<HybridSession*>(raw);
				const int gekkoHandle = (handle == self->m_localGgpoHandle && self->m_localGekkoHandle >= 0)
					? self->m_localGekkoHandle
					: (handle == self->m_remoteGgpoHandle && self->m_remoteGekkoHandle >= 0)
					? self->m_remoteGekkoHandle
					: (handle - 1);

				if (self->m_gekko != nullptr && gekkoHandle >= 0)
					gekko_disconnect_actor(self->m_gekko, gekkoHandle);

				return kGgpoOk;
			}

			static int __fastcall ThunkGetNetworkStats(void* raw, void*, int handle, GgpoNetworkStats* stats)
			{
				auto* const self = static_cast<HybridSession*>(raw);

				if (stats == nullptr)
					return kGgpoErrorInvalidHandle;

				memset(stats, 0, sizeof(*stats));

				if (self->m_gekko == nullptr || self->m_mode != BackendMode::GekkoNet)
					return kGgpoOk;

				const int gekkoHandle = (handle == self->m_remoteGgpoHandle && self->m_remoteGekkoHandle >= 0)
					? self->m_remoteGekkoHandle
					: (handle - 1);

				if (gekkoHandle < 0)
					return kGgpoOk;

				GekkoNetworkStats net = {};
				gekko_network_stats(self->m_gekko, gekkoHandle, &net);
				stats->network.ping = net.avg_ping > 0.5f ? static_cast<int32_t>(std::lround(net.avg_ping))
					: static_cast<int32_t>(net.last_ping);
				stats->network.kbpsSent = static_cast<int32_t>(std::lround(net.kb_sent));

				const float ahead = gekko_frames_ahead(self->m_gekko);
				stats->timesync.localFramesBehind = ahead < 0.0f ? static_cast<int32_t>(std::lround(-ahead)) : 0;
				stats->timesync.remoteFramesBehind = ahead > 0.0f ? static_cast<int32_t>(std::lround(ahead)) : 0;
				return kGgpoOk;
			}

			static int __fastcall ThunkLogv(void*, void*, const char*, void*)
			{
				return kGgpoOk;
			}

			static int __fastcall ThunkSetFrameDelay(void* raw, void*, int handle, int delay)
			{
				auto* const self = static_cast<HybridSession*>(raw);
				self->m_delayHandle = handle;
				self->m_frameDelay = delay;

				if (self->m_gekko != nullptr && self->m_mode == BackendMode::GekkoNet)
				{
					const int gekkoHandle = (handle == self->m_localGgpoHandle && self->m_localGekkoHandle >= 0)
						? self->m_localGekkoHandle
						: (handle - 1);
					if (gekkoHandle >= 0 && gekkoHandle < 2)
					{
						const int effective = g_config.inputDelayOverride >= 0 ? g_config.inputDelayOverride : delay;
						const int clamped = (std::max)(0, (std::min)(effective, 10));
						gekko_set_local_delay(self->m_gekko, gekkoHandle, static_cast<unsigned char>(clamped));
					}
				}

				return kGgpoOk;
			}

			static int __fastcall ThunkSetDisconnectTimeout(void* raw, void*, int timeout)
			{
				auto* const self = static_cast<HybridSession*>(raw);
				self->m_disconnectTimeout = timeout;

				if (self->m_gekko != nullptr && timeout > 0)
					gekko_set_disconnect_timeout(self->m_gekko, static_cast<unsigned int>(timeout));

				return kGgpoOk;
			}

			static int __fastcall ThunkSetDisconnectNotifyStart(void* raw, void*, int timeout)
			{
				auto* const self = static_cast<HybridSession*>(raw);
				self->m_disconnectNotifyStart = timeout;
				return kGgpoOk;
			}

			static int __fastcall ThunkSetExtraTimeout(void* raw, void*, int timeout)
			{
				auto* const self = static_cast<HybridSession*>(raw);
				self->m_extraTimeout = timeout;
				return kGgpoOk;
			}

			static bool __fastcall ThunkIsSynchronizing(void* raw, void*)
			{
				auto* const self = static_cast<HybridSession*>(raw);
				return self->m_synchronizing;
			}

			static void __fastcall ThunkOnLoopPoll(void*, void*, void*)
			{
			}

			static const GgpoSessionVTable kVTable;

			GgpoCallbacks m_callbacks = {};
			char m_gameName[32] = {};
			uint32_t m_localPort = 0;
			uint32_t m_numPlayers = 2;
			uint32_t m_inputSize = kInputBytesPerPlayer;

			uint64_t m_localSteamId = 0;
			uint64_t m_remoteSteamId = 0;
			uint32_t m_nonce = 0;

			struct FrameSlot
			{
				int32_t frame;
				uint8_t data[kTotalInputBytes];
			};

			GgpoPlayer m_players[kMaxGgpoPlayers] = {};
			int m_playerCount = 0;
			int m_spectatorCount = 0;
			int m_delayHandle = 0;
			int m_frameDelay = 0;
			int m_disconnectTimeout = 8000;
			int m_disconnectNotifyStart = 1000;
			int m_extraTimeout = 3000;

			BackendMode m_mode = BackendMode::Negotiating;
			NegotiationProtocol m_negotiation = {};
			NegotiatedParams m_agreed = {};
			GekkoSession* m_gekko = nullptr;
			int m_localGekkoHandle = -1;
			int m_remoteGekkoHandle = -1;
			int m_localGgpoHandle = -1;
			int m_remoteGgpoHandle = -1;

			bool m_synchronizing = true;
			bool m_remoteConnectedNotified = false;
			bool m_remoteDisconnected = false;
			int m_processedPollEvents = 0;
			int m_disconnectFlags = 0;
			int m_desyncCount = 0;
			uint32_t m_lastStallMs = 0;

			std::unique_ptr<FrameSlot[]> m_history;
			int m_maxRecordedFrame = -1;

			GekkoGameEvent** m_events = nullptr;
			int m_eventCount = 0;
			int m_nextEventIndex = 0;
			bool m_hasLiveInputs = false;
			bool m_inResimAdvance = false;
			uint8_t m_liveInputs[kTotalInputBytes] = {};
			uint8_t m_resimInputs[kTotalInputBytes] = {};
		};

		static_assert(sizeof(HybridSession) <= kPeer2PeerAllocationBytes, "HybridSession exceeds Peer2PeerBackend size");

		const GgpoSessionVTable HybridSession::kVTable = {
			&HybridSession::ThunkDtor,
			&HybridSession::ThunkDoPoll,
			&HybridSession::ThunkAddPlayer,
			&HybridSession::ThunkAddLocalInput,
			&HybridSession::ThunkSyncInput,
			&HybridSession::ThunkIncrementFrame,
			&HybridSession::ThunkChat,
			&HybridSession::ThunkDisconnectPlayer,
			&HybridSession::ThunkGetNetworkStats,
			&HybridSession::ThunkLogv,
			&HybridSession::ThunkSetFrameDelay,
			&HybridSession::ThunkSetDisconnectTimeout,
			&HybridSession::ThunkSetDisconnectNotifyStart,
			&HybridSession::ThunkSetExtraTimeout,
			&HybridSession::ThunkIsSynchronizing,
			&HybridSession::ThunkOnLoopPoll
		};

		// 0x09e840 takes (ecx=outSession, edx=callbacks, 8 stack args) and returns with plain ret (caller cleans stack).
		__declspec(naked) int __cdecl CallOrigSpectatorFactory(
			void** outSession,
			GgpoCallbacks* callbacks,
			const char* game,
			uint32_t numPlayers,
			uint32_t inputSize,
			uint32_t localPort,
			const char* hostIp,
			uint32_t hostPort,
			uint32_t hostSteamLow,
			uint32_t hostSteamHigh)
		{
			__asm
			{
				push dword ptr [esp + 40]
				push dword ptr [esp + 40]
				push dword ptr [esp + 40]
				push dword ptr [esp + 40]
				push dword ptr [esp + 40]
				push dword ptr [esp + 40]
				push dword ptr [esp + 40]
				push dword ptr [esp + 40]
				mov ecx, dword ptr [esp + 36]
				mov edx, dword ptr [esp + 40]
				call dword ptr [g_origSpectatorFactory]
				add esp, 32
				ret
			}
		}

		class HybridSpectatorSession
		{
		public:
			const GgpoSessionVTable* m_vtable = nullptr;

			HybridSpectatorSession(
				void** outSessionSlot,
				const GgpoCallbacks& callbacks,
				const char* game,
				uint32_t numPlayers,
				uint32_t inputSize,
				uint32_t localPort,
				const char* hostIp,
				uint32_t hostPort,
				uint32_t hostSteamLow,
				uint32_t hostSteamHigh)
				: m_vtable(&kVTable)
				, m_outSessionSlot(outSessionSlot)
				, m_callbacks(callbacks)
				, m_numPlayers(numPlayers)
				, m_inputSize(inputSize)
				, m_localPort(localPort)
				, m_hostPort(hostPort)
				, m_hostSteamLow(hostSteamLow)
				, m_hostSteamHigh(hostSteamHigh)
				, m_hostSteamId((static_cast<uint64_t>(hostSteamHigh) << 32) | hostSteamLow)
				, m_startedAtMs(GetTickCount())
			{
				strncpy_s(m_gameName, game != nullptr ? game : "battle", _TRUNCATE);
				strncpy_s(m_hostIp, hostIp != nullptr ? hostIp : "127.0.0.1", _TRUNCATE);

				SteamTransport& transport = SteamTransport::Instance();
				transport.ClearAllowedPeers();
				transport.AddAllowedPeer(m_hostSteamId);
				transport.DrainGekkoChannel();

				GekkoNetAdapter* const adapter = transport.Adapter();

				if (adapter != nullptr && gekko_create(&m_gekko, GekkoSpectateSession) && m_gekko != nullptr)
				{
					GekkoConfig cfg = {};
					cfg.num_players = 2;
					cfg.max_spectators = 0;
					cfg.max_input_prediction_window = 0;
					cfg.spectator_delay = kSpectatorBufferFrames;
					cfg.input_size = kInputBytesPerPlayer;
					// Never accept remote raw battle snapshots into UNI2's load_game_state.
					cfg.state_size = 0;
					cfg.limited_saving = false;
					cfg.desync_detection = false;
					cfg.check_distance = 0;

					gekko_start(m_gekko, &cfg);
					gekko_net_adapter_set(m_gekko, adapter);

					GekkoNetAddress hostAddr = {};
					hostAddr.data = &m_hostSteamId;
					hostAddr.size = sizeof(m_hostSteamId);
					m_hostGekkoHandle = gekko_add_actor(m_gekko, GekkoRemotePlayer, &hostAddr);
					gekko_set_disconnect_timeout(m_gekko, static_cast<unsigned int>(m_disconnectTimeout));
				}

				if (m_callbacks.beginGame != nullptr)
					m_callbacks.beginGame(m_gameName);

				g_activeSpectator.store(this, std::memory_order_release);
				LogMsg(UNI2_LOG_INFO, "GekkoNet: spectating host %llu (inputs-only)",
					static_cast<unsigned long long>(m_hostSteamId));
			}

			~HybridSpectatorSession()
			{
				AcquireSRWLockExclusive(&g_sessionLock);
				if (g_activeSpectator.load(std::memory_order_acquire) == this)
					g_activeSpectator.store(nullptr, std::memory_order_release);

				if (m_gekko != nullptr)
				{
					try
					{
						if (m_hostGekkoHandle >= 0)
							gekko_disconnect_actor(m_gekko, m_hostGekkoHandle);

						gekko_destroy(&m_gekko);
					}
					catch (...)
					{
					}
					m_gekko = nullptr;
				}

				void* const stock = m_fallbackStock;
				m_fallbackStock = nullptr;
				ReleaseSRWLockExclusive(&g_sessionLock);

				if (stock != nullptr)
				{
					auto* const vt = *reinterpret_cast<const GgpoSessionVTable**>(stock);
					if (vt != nullptr && vt->scalarDeletingDtor != nullptr)
						vt->scalarDeletingDtor(stock, nullptr, 1u);
				}

				SteamTransport::Instance().ClearAllowedPeers();
			}

			bool IsValid() const
			{
				return m_gekko != nullptr && m_hostGekkoHandle >= 0;
			}

			bool QueryStatus(Uni2NetSessionStatus& out) const
			{
				if (m_fallbackStock != nullptr)
					return false;

				out = {};
				out.peerSteamId = m_hostSteamId;
				out.players = 2;
				out.spectators = 1;
				out.synchronizing = m_synchronizing;
				out.isSpectator = true;

				if (m_gekko != nullptr && m_hostGekkoHandle >= 0)
				{
					out.peerState = m_disconnected ? kPeerStateDisconnected
						: (m_synchronizing ? kPeerStateSyncing : kPeerStateRunning);

					GekkoNetworkStats net = {};
					gekko_network_stats(m_gekko, m_hostGekkoHandle, &net);
					out.pingMs = net.avg_ping > 0.5f ? static_cast<int32_t>(std::lround(net.avg_ping))
						: static_cast<int32_t>(net.last_ping);
					out.kbpsSent = static_cast<int32_t>(std::lround(net.kb_sent));
				}
				else
				{
					out.peerState = kPeerStateSyncing;
				}

				return true;
			}

		private:
			void FireEvent(int code, int v0 = 0, int v1 = 0, int v2 = 0)
			{
				if (m_callbacks.onEvent == nullptr)
					return;

				GgpoEvent ev = {};
				ev.code = code;
				ev.values[0] = v0;
				ev.values[1] = v1;
				ev.values[2] = v2;
				m_callbacks.onEvent(&ev);
			}

			void ProcessEvents(bool fromUpdate)
			{
				if (m_gekko == nullptr)
					return;

				int count = 0;
				GekkoSessionEvent** const events = gekko_session_events(m_gekko, &count);
				const int startIndex = fromUpdate ? 0 : m_processedPollEvents;

				if (fromUpdate)
					m_processedPollEvents = 0;

				for (int i = startIndex; i < count; ++i)
				{
					const GekkoSessionEvent* const ev = events[i];

					if (ev == nullptr)
						continue;

					switch (ev->type)
					{
					case GekkoPlayerConnected:
					case GekkoSessionStarted:
						if (m_synchronizing)
						{
							m_synchronizing = false;
							FireEvent(kGgpoEventConnected, 1);
							FireEvent(kGgpoEventSynchronized, 1);
							FireEvent(kGgpoEventRunning);
							LogMsg(UNI2_LOG_INFO, "GekkoNet: spectator synchronized with host %llu",
								static_cast<unsigned long long>(m_hostSteamId));
							ShowToast(UNI2_TOAST_SUCCESS, "Spectating via GekkoNet");
						}
						break;

					case GekkoPlayerDisconnected:
						m_disconnected = true;
						FireEvent(kGgpoEventDisconnected, 1);
						LogMsg(UNI2_LOG_WARN, "GekkoNet: spectator lost host %llu",
							static_cast<unsigned long long>(m_hostSteamId));
						break;

					default:
						break;
					}
				}

				if (!fromUpdate)
					m_processedPollEvents = count;
			}

			static void FallbackToStockSpectator(HybridSpectatorSession* self, const char* reason)
			{
				// Never delete `self` or write through the caller's expired stack pointer `m_outSessionSlot`.
				// Instead, create the stock SpectatorBackend inside `m_fallbackStock` and forward all vtable calls.
				LogMsg(UNI2_LOG_INFO, "GekkoNet: spectator falling back to vanilla GGPO for host %llu (%s)",
					static_cast<unsigned long long>(self->m_hostSteamId), reason);
				ShowToast(UNI2_TOAST_INFO, "Spectator fallback to GGPO (%s)", reason);

				AcquireSRWLockExclusive(&g_sessionLock);
				if (self->m_gekko != nullptr)
				{
					try
					{
						if (self->m_hostGekkoHandle >= 0)
							gekko_disconnect_actor(self->m_gekko, self->m_hostGekkoHandle);

						gekko_destroy(&self->m_gekko);
					}
					catch (...)
					{
					}
					self->m_gekko = nullptr;
				}
				self->m_hostGekkoHandle = -1;
				ReleaseSRWLockExclusive(&g_sessionLock);

				SteamTransport::Instance().ClearAllowedPeers();

				if (g_origSpectatorFactory == nullptr)
					return;

				void* stock = nullptr;
				CallOrigSpectatorFactory(&stock, &self->m_callbacks, self->m_gameName, self->m_numPlayers,
					self->m_inputSize, self->m_localPort, self->m_hostIp, self->m_hostPort,
					self->m_hostSteamLow, self->m_hostSteamHigh);

				if (stock == nullptr)
					return;

				AcquireSRWLockExclusive(&g_sessionLock);
				self->m_fallbackStock = stock;
				ReleaseSRWLockExclusive(&g_sessionLock);

				auto* const vt = *reinterpret_cast<const GgpoSessionVTable**>(stock);
				if (vt != nullptr)
				{
					if (self->m_disconnectTimeout > 0 && vt->setDisconnectTimeout != nullptr)
						vt->setDisconnectTimeout(stock, nullptr, self->m_disconnectTimeout);

					if (vt->setExtraTimeout != nullptr)
						vt->setExtraTimeout(stock, nullptr, self->m_extraTimeout);

					if (vt->doPoll != nullptr)
						vt->doPoll(stock, nullptr, 0, 0);
				}
			}

			static void* __fastcall ThunkDtor(void* raw, void*, uint32_t flags)
			{
				auto* const self = static_cast<HybridSpectatorSession*>(raw);

				if ((flags & 1u) != 0)
					delete self;
				else
					self->~HybridSpectatorSession();

				return raw;
			}

			static int __fastcall ThunkDoPoll(void* raw, void*, int timeout, int extra)
			{
				auto* const self = static_cast<HybridSpectatorSession*>(raw);

				if (self->m_fallbackStock != nullptr)
				{
					auto* const vt = *reinterpret_cast<const GgpoSessionVTable**>(self->m_fallbackStock);
					return vt->doPoll(self->m_fallbackStock, nullptr, timeout, extra);
				}

				if (self->m_synchronizing)
				{
					if (SteamTransport::Instance().HasChannel1Packet())
					{
						FallbackToStockSpectator(self, "host uses GGPO");
						return kGgpoOk;
					}

					if (GetTickCount() - self->m_startedAtMs >= kSpectatorFallbackMs)
					{
						FallbackToStockSpectator(self, "sync timeout");
						return kGgpoOk;
					}
				}

				if (self->m_gekko != nullptr)
				{
					try
					{
						gekko_network_poll(self->m_gekko);
						self->ProcessEvents(false);
					}
					catch (...)
					{
					}
				}

				return kGgpoOk;
			}

			static int __fastcall ThunkAddPlayer(void* raw, void*, const GgpoPlayer* player, int* handle)
			{
				auto* const self = static_cast<HybridSpectatorSession*>(raw);
				if (self->m_fallbackStock != nullptr)
				{
					auto* const vt = *reinterpret_cast<const GgpoSessionVTable**>(self->m_fallbackStock);
					return vt->addPlayer(self->m_fallbackStock, nullptr, player, handle);
				}
				return kGgpoOk;
			}

			static int __fastcall ThunkAddLocalInput(void* raw, void*, int handle, void* values, int size)
			{
				auto* const self = static_cast<HybridSpectatorSession*>(raw);
				if (self->m_fallbackStock != nullptr)
				{
					auto* const vt = *reinterpret_cast<const GgpoSessionVTable**>(self->m_fallbackStock);
					return vt->addLocalInput(self->m_fallbackStock, nullptr, handle, values, size);
				}
				return kGgpoOk;
			}

			static int __fastcall ThunkSyncInput(void* raw, void*, void* values, int size, int* disconnectFlags)
			{
				auto* const self = static_cast<HybridSpectatorSession*>(raw);

				if (self->m_fallbackStock != nullptr)
				{
					auto* const vt = *reinterpret_cast<const GgpoSessionVTable**>(self->m_fallbackStock);
					return vt->syncInput(self->m_fallbackStock, nullptr, values, size, disconnectFlags);
				}

				if (disconnectFlags != nullptr)
					*disconnectFlags = 0;

				if (self->m_synchronizing || self->m_gekko == nullptr || values == nullptr || size <= 0)
					return kGgpoErrorNotSynchronized;

				int count = 0;
				GekkoGameEvent** events = nullptr;
				try
				{
					events = gekko_update_session(self->m_gekko, &count);
					self->ProcessEvents(true);
				}
				catch (...)
				{
					return kGgpoErrorNotSynchronized;
				}

				for (int i = 0; i < count; ++i)
				{
					GekkoGameEvent* const ev = events[i];

					if (ev == nullptr || ev->type != GekkoAdvanceEvent)
						continue;

					const size_t copyBytes = (std::min)(
						static_cast<size_t>(size),
						(std::min)(static_cast<size_t>(ev->data.adv.input_len), kTotalInputBytes));
					memset(values, 0, static_cast<size_t>(size));

					if (ev->data.adv.inputs != nullptr && copyBytes > 0)
						memcpy(values, ev->data.adv.inputs, copyBytes);

					return kGgpoOk;
				}

				return kGgpoErrorNotSynchronized;
			}

			static int __fastcall ThunkIncrementFrame(void* raw, void*)
			{
				auto* const self = static_cast<HybridSpectatorSession*>(raw);
				if (self->m_fallbackStock != nullptr)
				{
					auto* const vt = *reinterpret_cast<const GgpoSessionVTable**>(self->m_fallbackStock);
					return vt->incrementFrame(self->m_fallbackStock, nullptr);
				}
				return kGgpoOk;
			}

			static int __fastcall ThunkChat(void* raw, void*, const char* text)
			{
				auto* const self = static_cast<HybridSpectatorSession*>(raw);
				if (self->m_fallbackStock != nullptr)
				{
					auto* const vt = *reinterpret_cast<const GgpoSessionVTable**>(self->m_fallbackStock);
					return vt->chat(self->m_fallbackStock, nullptr, text);
				}
				return kGgpoOk;
			}

			static int __fastcall ThunkDisconnectPlayer(void* raw, void*, int handle)
			{
				auto* const self = static_cast<HybridSpectatorSession*>(raw);
				if (self->m_fallbackStock != nullptr)
				{
					auto* const vt = *reinterpret_cast<const GgpoSessionVTable**>(self->m_fallbackStock);
					return vt->disconnectPlayer(self->m_fallbackStock, nullptr, handle);
				}
				return kGgpoOk;
			}

			static int __fastcall ThunkGetNetworkStats(void* raw, void*, int handle, GgpoNetworkStats* stats)
			{
				auto* const self = static_cast<HybridSpectatorSession*>(raw);

				if (self->m_fallbackStock != nullptr)
				{
					auto* const vt = *reinterpret_cast<const GgpoSessionVTable**>(self->m_fallbackStock);
					return vt->getNetworkStats(self->m_fallbackStock, nullptr, handle, stats);
				}

				if (stats == nullptr)
					return kGgpoErrorInvalidHandle;

				memset(stats, 0, sizeof(*stats));

				if (self->m_gekko != nullptr && self->m_hostGekkoHandle >= 0)
				{
					GekkoNetworkStats net = {};
					gekko_network_stats(self->m_gekko, self->m_hostGekkoHandle, &net);
					stats->network.ping = net.avg_ping > 0.5f ? static_cast<int32_t>(std::lround(net.avg_ping))
						: static_cast<int32_t>(net.last_ping);
					stats->network.kbpsSent = static_cast<int32_t>(std::lround(net.kb_sent));
				}

				return kGgpoOk;
			}

			static int __fastcall ThunkLogv(void*, void*, const char*, void*)
			{
				return kGgpoOk;
			}

			static int __fastcall ThunkSetFrameDelay(void* raw, void*, int handle, int delay)
			{
				auto* const self = static_cast<HybridSpectatorSession*>(raw);
				if (self->m_fallbackStock != nullptr)
				{
					auto* const vt = *reinterpret_cast<const GgpoSessionVTable**>(self->m_fallbackStock);
					return vt->setFrameDelay(self->m_fallbackStock, nullptr, handle, delay);
				}
				return kGgpoOk;
			}

			static int __fastcall ThunkSetDisconnectTimeout(void* raw, void*, int timeout)
			{
				auto* const self = static_cast<HybridSpectatorSession*>(raw);
				self->m_disconnectTimeout = timeout;

				if (self->m_fallbackStock != nullptr)
				{
					auto* const vt = *reinterpret_cast<const GgpoSessionVTable**>(self->m_fallbackStock);
					return vt->setDisconnectTimeout(self->m_fallbackStock, nullptr, timeout);
				}

				if (self->m_gekko != nullptr && timeout > 0)
					gekko_set_disconnect_timeout(self->m_gekko, static_cast<unsigned int>(timeout));

				return kGgpoOk;
			}

			static int __fastcall ThunkSetDisconnectNotifyStart(void* raw, void*, int timeout)
			{
				auto* const self = static_cast<HybridSpectatorSession*>(raw);
				if (self->m_fallbackStock != nullptr)
				{
					auto* const vt = *reinterpret_cast<const GgpoSessionVTable**>(self->m_fallbackStock);
					return vt->setDisconnectNotifyStart(self->m_fallbackStock, nullptr, timeout);
				}
				return kGgpoOk;
			}

			static int __fastcall ThunkSetExtraTimeout(void* raw, void*, int timeout)
			{
				auto* const self = static_cast<HybridSpectatorSession*>(raw);
				self->m_extraTimeout = timeout;

				if (self->m_fallbackStock != nullptr)
				{
					auto* const vt = *reinterpret_cast<const GgpoSessionVTable**>(self->m_fallbackStock);
					return vt->setExtraTimeout(self->m_fallbackStock, nullptr, timeout);
				}
				return kGgpoOk;
			}

			static bool __fastcall ThunkIsSynchronizing(void* raw, void*)
			{
				auto* const self = static_cast<HybridSpectatorSession*>(raw);
				if (self->m_fallbackStock != nullptr)
				{
					auto* const vt = *reinterpret_cast<const GgpoSessionVTable**>(self->m_fallbackStock);
					return vt->isSynchronizing(self->m_fallbackStock, nullptr);
				}
				return self->m_synchronizing;
			}

			static void __fastcall ThunkOnLoopPoll(void*, void*, void*)
			{
			}

			static const GgpoSessionVTable kVTable;

			void** m_outSessionSlot = nullptr;
			void* m_fallbackStock = nullptr;
			GgpoCallbacks m_callbacks = {};
			char m_gameName[32] = {};
			char m_hostIp[64] = {};
			uint32_t m_numPlayers = 2;
			uint32_t m_inputSize = kInputBytesPerPlayer;
			uint32_t m_localPort = 0;
			uint32_t m_hostPort = 0;
			uint32_t m_hostSteamLow = 0;
			uint32_t m_hostSteamHigh = 0;
			uint64_t m_hostSteamId = 0;
			uint32_t m_startedAtMs = 0;

			int m_disconnectTimeout = 8000;
			int m_extraTimeout = 0;
			GekkoSession* m_gekko = nullptr;
			int m_hostGekkoHandle = -1;
			bool m_synchronizing = true;
			bool m_disconnected = false;
			int m_processedPollEvents = 0;
		};

		const GgpoSessionVTable HybridSpectatorSession::kVTable = {
			&HybridSpectatorSession::ThunkDtor,
			&HybridSpectatorSession::ThunkDoPoll,
			&HybridSpectatorSession::ThunkAddPlayer,
			&HybridSpectatorSession::ThunkAddLocalInput,
			&HybridSpectatorSession::ThunkSyncInput,
			&HybridSpectatorSession::ThunkIncrementFrame,
			&HybridSpectatorSession::ThunkChat,
			&HybridSpectatorSession::ThunkDisconnectPlayer,
			&HybridSpectatorSession::ThunkGetNetworkStats,
			&HybridSpectatorSession::ThunkLogv,
			&HybridSpectatorSession::ThunkSetFrameDelay,
			&HybridSpectatorSession::ThunkSetDisconnectTimeout,
			&HybridSpectatorSession::ThunkSetDisconnectNotifyStart,
			&HybridSpectatorSession::ThunkSetExtraTimeout,
			&HybridSpectatorSession::ThunkIsSynchronizing,
			&HybridSpectatorSession::ThunkOnLoopPoll
		};

		int __cdecl HandleSpectatorFactory(
			void** outSession,
			GgpoCallbacks* callbacks,
			const char* game,
			uint32_t numPlayers,
			uint32_t inputSize,
			uint32_t localPort,
			const char* hostIp,
			uint32_t hostPort,
			uint32_t hostSteamLow,
			uint32_t hostSteamHigh)
		{
			const uint64_t hostSteamId = (static_cast<uint64_t>(hostSteamHigh) << 32) | hostSteamLow;
			const bool roomWatchActive = g_host != nullptr && g_host->apiVersion >= 3 &&
				g_host->isSpectatorStoreHeld != nullptr && g_host->isSpectatorStoreHeld();

			if (g_config.enabled && !roomWatchActive && outSession != nullptr && callbacks != nullptr &&
				game != nullptr && strcmp(game, "battle") == 0 && inputSize == kInputBytesPerPlayer &&
				hostSteamId != 0 && SteamTransport::Instance().Initialize())
			{
				const uint64_t lobbyId = ReadLobbyId();
				const LobbyPeerKnowledge hostKnowledge = SteamTransport::Instance().QueryLobbyPeer(lobbyId, hostSteamId);

				if (hostKnowledge == LobbyPeerKnowledge::HasGekkoNet)
				{
					auto* const session = new (std::nothrow) HybridSpectatorSession(
						outSession, *callbacks, game, numPlayers, inputSize, localPort,
						hostIp, hostPort, hostSteamLow, hostSteamHigh);

					if (session != nullptr && session->IsValid())
					{
						*outSession = session;
						return kGgpoOk;
					}

					delete session;
				}
			}

			return CallOrigSpectatorFactory(outSession, callbacks, game, numPlayers, inputSize, localPort,
				hostIp, hostPort, hostSteamLow, hostSteamHigh);
		}

		__declspec(naked) void HookedSpectatorFactory()
		{
			__asm
			{
				push dword ptr [esp + 32]
				push dword ptr [esp + 32]
				push dword ptr [esp + 32]
				push dword ptr [esp + 32]
				push dword ptr [esp + 32]
				push dword ptr [esp + 32]
				push dword ptr [esp + 32]
				push dword ptr [esp + 32]
				push edx
				push ecx
				call HandleSpectatorFactory
				add esp, 40
				ret
			}
		}

		void __fastcall HookedStartSession(void* holder, void* edx)
		{
			g_pending = {};

			if (holder != nullptr && g_config.enabled && g_host != nullptr)
			{
				uintptr_t descAddr = 0;

				if (g_host->readMemory(&descAddr, reinterpret_cast<uintptr_t>(holder), sizeof(descAddr)) && descAddr != 0)
				{
					uint32_t ggpoPath = 0;
					uint8_t offlineFlag = 1;
					int32_t localIndex = -1;
					uint32_t remoteLow = 0;
					uint32_t remoteHigh = 0;
					int32_t spectatorCount = 0;

					const bool readOk =
						g_host->readMemory(&ggpoPath, descAddr + kDescGgpo, sizeof(ggpoPath)) &&
						g_host->readMemory(&offlineFlag, descAddr + kDescOfflineFlag, sizeof(offlineFlag)) &&
						g_host->readMemory(&localIndex, descAddr + kDescLocalIndex, sizeof(localIndex)) &&
						g_host->readMemory(&remoteLow, descAddr + kDescRemoteSteamLow, sizeof(remoteLow)) &&
						g_host->readMemory(&remoteHigh, descAddr + kDescRemoteSteamHigh, sizeof(remoteHigh)) &&
						g_host->readMemory(&spectatorCount, descAddr + kDescSpectatorCount, sizeof(spectatorCount));

					const uint64_t remoteSteamId = (static_cast<uint64_t>(remoteHigh) << 32) | remoteLow;
					const uint64_t localSteamId = g_host->getLocalSteamId != nullptr ? g_host->getLocalSteamId() : 0;

					if (readOk && ggpoPath == 1 && offlineFlag == 0 && (localIndex == 0 || localIndex == 1) && remoteSteamId != 0)
					{
						const uint64_t lobbyId = ReadLobbyId();
						bool allSpectatorsHaveGekko = true;
						int validSpectators = 0;
						uint64_t specIds[kMaxSpectators] = {};

						if (localIndex == 0 && spectatorCount > 0)
						{
							const int count = (std::min)(spectatorCount, kMaxSpectators);

							for (int i = 0; i < count; ++i)
							{
								const uintptr_t entry = descAddr + kDescSpectatorEntries +
									static_cast<uintptr_t>(i) * kDescSpectatorStride;
								uint32_t sLow = 0;
								uint32_t sHigh = 0;

								if (!g_host->readMemory(&sLow, entry + kDescSpectatorSteamLow, sizeof(sLow)) ||
									!g_host->readMemory(&sHigh, entry + kDescSpectatorSteamHigh, sizeof(sHigh)))
								{
									allSpectatorsHaveGekko = false;
									break;
								}

								const uint64_t specId = (static_cast<uint64_t>(sHigh) << 32) | sLow;

								if (specId == 0 || SteamTransport::Instance().QueryLobbyPeer(lobbyId, specId) != LobbyPeerKnowledge::HasGekkoNet)
								{
									allSpectatorsHaveGekko = false;
									break;
								}

								specIds[validSpectators++] = specId;
							}
						}

						if (!allSpectatorsHaveGekko)
						{
							const WirePacket decline = NegotiationProtocol::MakeDecline(localSteamId, remoteSteamId, NextNonce());
							SteamTransport::Instance().SendNegotiation(remoteSteamId, decline);
							LogMsg(UNI2_LOG_INFO, "GekkoNet: room spectator lacks GekkoNet, using vanilla GGPO");
							ShowToast(UNI2_TOAST_INFO, "Fallback to GGPO (spectator has no GekkoNet)");
						}
						else
						{
							const LobbyPeerKnowledge knowledge = SteamTransport::Instance().QueryLobbyPeer(lobbyId, remoteSteamId);

							if (knowledge == LobbyPeerKnowledge::MissingGekkoNet)
							{
								LogMsg(UNI2_LOG_INFO, "GekkoNet: lobby data shows %llu lacks GekkoNet, using vanilla GGPO",
									static_cast<unsigned long long>(remoteSteamId));
								ShowToast(UNI2_TOAST_INFO, "Fallback to GGPO (opponent has no GekkoNet)");
							}
							else if (SteamTransport::Instance().Initialize())
							{
								g_pending.armed = true;
								g_pending.localSteamId = localSteamId;
								g_pending.remoteSteamId = remoteSteamId;
								g_pending.lobbyKnowledge = knowledge;
								g_pending.spectatorCount = validSpectators;

								for (int i = 0; i < validSpectators; ++i)
									g_pending.spectators[i] = specIds[i];
							}
						}
					}
				}
			}

			g_origStartSession(holder, edx);
			g_pending = {};
		}

		void* __fastcall HookedPeer2PeerCtor(
			void* self,
			void* edx,
			GgpoCallbacks* callbacks,
			const char* game,
			uint32_t localPort,
			uint32_t numPlayers,
			uint32_t inputSize)
		{
			if (!g_pending.armed || self == nullptr || callbacks == nullptr || inputSize != kInputBytesPerPlayer)
				return g_origPeer2PeerCtor(self, edx, callbacks, game, localPort, numPlayers, inputSize);

			const PendingContext ctx = g_pending;
			g_pending.armed = false;

			return new (self) HybridSession(*callbacks, game, localPort, numPlayers, inputSize, ctx);
		}
	}

	bool SessionBackend::Install(const Uni2AddonHost* host, const Config& config)
	{
		if (host == nullptr || host->createHook == nullptr || host->signatureAddress == nullptr)
			return false;

		g_hostCopy = *host;
		g_host = &g_hostCopy;
		g_config = config;

		const uintptr_t startSessionAddr = host->signatureAddress(kRvaStartSessionFromDescription);
		const uintptr_t ctorAddr = host->signatureAddress(kRvaPeer2PeerCtor);
		const uintptr_t spectatorAddr = host->signatureAddress(kRvaSpectatorFactory);
		const uintptr_t deleteAddr = host->signatureAddress(kRvaOperatorDeleteSized);
		const uintptr_t serializeAddr = host->signatureAddress(kRvaSerializeBattleState);

		if (startSessionAddr == 0 || ctorAddr == 0 || deleteAddr == 0)
		{
			LogMsg(UNI2_LOG_ERROR, "GekkoNet: required game signatures did not resolve (start=0x%x ctor=0x%x del=0x%x)",
				static_cast<unsigned>(startSessionAddr), static_cast<unsigned>(ctorAddr), static_cast<unsigned>(deleteAddr));
			return false;
		}

		g_fnOperatorDelete = reinterpret_cast<OperatorDeleteSizedFn>(deleteAddr);
		g_fnSerializeState = reinterpret_cast<SerializeBattleStateFn>(serializeAddr);
		g_startSessionTarget = reinterpret_cast<void*>(startSessionAddr);
		g_peer2PeerCtorTarget = reinterpret_cast<void*>(ctorAddr);
		g_spectatorFactoryTarget = reinterpret_cast<void*>(spectatorAddr);

		if (!host->createHook(g_startSessionTarget, reinterpret_cast<void*>(&HookedStartSession),
			reinterpret_cast<void**>(&g_origStartSession), "GekkoNet::StartSession"))
		{
			LogMsg(UNI2_LOG_ERROR, "GekkoNet: failed to hook StartSessionFromDescription");
			return false;
		}

		if (!host->createHook(g_peer2PeerCtorTarget, reinterpret_cast<void*>(&HookedPeer2PeerCtor),
			reinterpret_cast<void**>(&g_origPeer2PeerCtor), "GekkoNet::Peer2PeerCtor"))
		{
			host->setHookEnabled(g_startSessionTarget, false);
			LogMsg(UNI2_LOG_ERROR, "GekkoNet: failed to hook Peer2PeerBackend::ctor");
			return false;
		}

		bool spectatorHooked = false;

		if (g_spectatorFactoryTarget != nullptr)
		{
			spectatorHooked = host->createHook(g_spectatorFactoryTarget, reinterpret_cast<void*>(&HookedSpectatorFactory),
				&g_origSpectatorFactory, "GekkoNet::SpectatorFactory");
		}

		if (host->apiVersion >= 3)
		{
			if (host->registerNetSessionProvider != nullptr)
				host->registerNetSessionProvider(&SessionBackend::QueryNetSession, nullptr);

			if (host->registerConfirmedInputProvider != nullptr)
			{
				host->registerConfirmedInputProvider(
					&SessionBackend::QueryConfirmedFrame,
					&SessionBackend::ReadConfirmedInput,
					nullptr);
			}
		}

		LogMsg(UNI2_LOG_INFO, "GekkoNet: hooks installed (zero-copy state=%s, spectator=%s)",
			g_fnSerializeState != nullptr ? "on" : "fallback",
			spectatorHooked ? "on" : "off");
		return true;
	}

	void SessionBackend::UpdateConfig(const Config& config)
	{
		g_config = config;
	}

	void SessionBackend::OnFrame()
	{
		const uint64_t lobbyId = ReadLobbyId();
		SteamTransport::Instance().PublishLobbyPresence(lobbyId, g_config.enabled);
	}

	void SessionBackend::Shutdown()
	{
		if (g_host != nullptr)
		{
			if (g_host->apiVersion >= 3)
			{
				if (g_host->registerNetSessionProvider != nullptr)
					g_host->registerNetSessionProvider(nullptr, nullptr);

				if (g_host->registerConfirmedInputProvider != nullptr)
					g_host->registerConfirmedInputProvider(nullptr, nullptr, nullptr);
			}

			if (g_spectatorFactoryTarget != nullptr)
				g_host->setHookEnabled(g_spectatorFactoryTarget, false);

			if (g_peer2PeerCtorTarget != nullptr)
				g_host->setHookEnabled(g_peer2PeerCtorTarget, false);

			if (g_startSessionTarget != nullptr)
				g_host->setHookEnabled(g_startSessionTarget, false);
		}

		AcquireSRWLockExclusive(&g_sessionLock);
		g_activeSession.store(nullptr, std::memory_order_release);
		g_activeSpectator.store(nullptr, std::memory_order_release);
		ReleaseSRWLockExclusive(&g_sessionLock);
		g_host = nullptr;
	}

	bool __stdcall SessionBackend::QueryNetSession(uintptr_t sessionPtr, Uni2NetSessionStatus* outStatus, void*)
	{
		if (outStatus == nullptr || sessionPtr == 0)
			return false;

		AcquireSRWLockShared(&g_sessionLock);
		bool ok = false;

		HybridSession* const active = g_activeSession.load(std::memory_order_acquire);
		if (active != nullptr && reinterpret_cast<uintptr_t>(active) == sessionPtr)
		{
			ok = active->QueryStatus(*outStatus);
		}
		else
		{
			HybridSpectatorSession* const spec = g_activeSpectator.load(std::memory_order_acquire);
			if (spec != nullptr && reinterpret_cast<uintptr_t>(spec) == sessionPtr)
				ok = spec->QueryStatus(*outStatus);
		}

		ReleaseSRWLockShared(&g_sessionLock);
		return ok;
	}

	int __stdcall SessionBackend::QueryConfirmedFrame(uintptr_t sessionPtr, void*)
	{
		if (sessionPtr == 0)
			return -1;

		AcquireSRWLockShared(&g_sessionLock);
		int frame = -1;

		HybridSession* const active = g_activeSession.load(std::memory_order_acquire);
		if (active != nullptr && reinterpret_cast<uintptr_t>(active) == sessionPtr)
			frame = active->GetConfirmedFrame();

		ReleaseSRWLockShared(&g_sessionLock);
		return frame;
	}

	bool __stdcall SessionBackend::ReadConfirmedInput(uintptr_t sessionPtr, int frame, uint8_t* out32, void*)
	{
		if (sessionPtr == 0 || out32 == nullptr)
			return false;

		AcquireSRWLockShared(&g_sessionLock);
		bool ok = false;

		HybridSession* const active = g_activeSession.load(std::memory_order_acquire);
		if (active != nullptr && reinterpret_cast<uintptr_t>(active) == sessionPtr)
			ok = active->ReadConfirmedInput(frame, out32);

		ReleaseSRWLockShared(&g_sessionLock);
		return ok;
	}
}
