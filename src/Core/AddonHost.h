#pragma once

#include <Addons/AddonApi.h>

#include <cstddef>
#include <cstdint>

namespace GekkoAddon::Core
{
	class AddonHost
	{
	public:
		bool Bind(const Uni2AddonHost* host);
		void Reset();

		bool IsBound() const { return m_bound; }
		const Uni2AddonHost* Raw() const { return m_bound ? &m_host : nullptr; }
		uint32_t ApiVersion() const { return m_bound ? m_host.apiVersion : 0u; }
		const char* ModRootDir() const { return m_bound ? m_host.modRootDir : nullptr; }

		void Log(int level, const char* fmt, ...) const;
		void ShowToast(bool enabled, int kind, const char* fmt, ...) const;

		uintptr_t RvaToAddress(uintptr_t rva) const;
		uintptr_t SignatureAddress(uintptr_t rva) const;
		bool ReadMemory(void* dst, uintptr_t address, size_t size) const;
		bool WriteMemory(uintptr_t address, const void* src, size_t size) const;

		template <typename T>
		bool ReadValue(uintptr_t address, T& out) const
		{
			return ReadMemory(&out, address, sizeof(T));
		}

		template <typename T>
		bool WriteValue(uintptr_t address, const T& value) const
		{
			return WriteMemory(address, &value, sizeof(T));
		}

		uint32_t ReadDwordRva(uintptr_t rva) const;
		void WriteDwordRva(uintptr_t rva, uint32_t value) const;

		uint64_t GetLocalSteamId() const;
		bool GetLobbyMemberData(uint64_t steamId, const char* key, char* outBuf, size_t outSize) const;
		int GetConfigInt(const char* section, const char* key, int fallback) const;
		void SetConfigInt(const char* section, const char* key, int value) const;

		bool CreateHook(void* target, void* detour, void** original, const char* label) const;
		void SetHookEnabled(void* target, bool enabled) const;
		void SetOverlayBlocksInput(bool block) const;

		void* GetD3D9Device() const;
		int GetRawScene() const;
		bool IsInMatch() const;
		bool IsOnline() const;
		bool IsSpectatorStoreHeld() const;
		void GetNetplaySummary(
			int& outBackend,
			bool& outSynchronizing,
			int& outPeerState,
			int& outSpectators,
			bool& outInRoom,
			int& outRoomSize) const;

		void RegisterNetSessionProvider(Uni2QueryNetSessionFn cb, void* user) const;
		void RegisterConfirmedInputProvider(
			Uni2GetConfirmedFrameFn getConfirmed,
			Uni2ReadConfirmedInputFn readInput,
			void* user) const;

		static AddonHost& Instance();

	private:
		Uni2AddonHost m_host = {};
		bool m_bound = false;
	};
}
