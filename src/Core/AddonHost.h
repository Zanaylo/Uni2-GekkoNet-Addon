#pragma once

#include <Addons/AddonApi.h>

#include <cstddef>
#include <cstdint>

namespace GekkoAddon::Core
{
	class AddonHost
	{
	public:
		static constexpr uint32_t kMinApiVersion = 3u;
		static constexpr uint32_t kGameTextApiVersion = 6u;
		static constexpr uint32_t kTimingApiVersion = 7u;
		static constexpr uint32_t kGameIdApiVersion = 8u;

		bool Bind(const Uni2AddonHost* host);
		void Reset();

		bool IsBound() const { return m_bound; }
		const Uni2AddonHost* Raw() const { return m_bound ? &m_host : nullptr; }

		void Log(int level, const char* fmt, ...) const;
		void ShowToast(bool enabled, int kind, const char* fmt, ...) const;

		uintptr_t RvaToAddress(uintptr_t rva) const;
		uintptr_t SignatureAddress(uintptr_t rva) const;
		const char* GameId() const;
		uintptr_t GameAddress(const char* name) const;
		uint64_t GetLobbyId() const;
		void NoteNetPlayer(int side, bool local, uint64_t steamId) const;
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
		int GetConfigInt(const char* section, const char* key, int fallback) const;
		bool GetConfigString(const char* section, const char* key, const char* fallback, char* outBuf,
			size_t outSize) const;
		void SetConfigString(const char* section, const char* key, const char* value) const;

		bool CreateHook(void* target, void* detour, void** original, const char* label) const;
		void SetHookEnabled(void* target, bool enabled) const;

		bool IsInMatch() const;
		bool IsStreamerMode() const;

		void RegisterNetSessionProvider(Uni2QueryNetSessionFn cb, void* user) const;
		void RegisterConfirmedInputProvider(Uni2GetConfirmedFrameFn getConfirmed, Uni2ReadConfirmedInputFn readInput,
			void* user) const;

		bool CanDrawGameText() const;
		bool DrawGameText(int align, int x, int y, const char* text, uint32_t colour, int layer, int scale) const;

		bool GetDisplayTimingInfo(double& outRefreshHz, int& outRefreshesPerFrame) const;
		void SetDisplayPhaseOffsetNs(int64_t offsetNs) const;
		int GetRoundIndex() const;

		void SetCatchUp(bool (__stdcall* cb)(void* user), void* user) const;
		void SetPresentSkip(bool (__stdcall* cb)(void* user), void* user) const;
		void SetSessionBuilder(bool (__stdcall* cb)(void* holder, void* user), void* user) const;
		bool AddMainMenuButton(const char* id, const char* label, const char* summary,
			void (__stdcall* onToggle)(void*), bool (__stdcall* isOpen)(void*), void* user) const;

		static AddonHost& Instance();

	private:
		Uni2AddonHost m_host = {};
		bool m_bound = false;
	};
}
