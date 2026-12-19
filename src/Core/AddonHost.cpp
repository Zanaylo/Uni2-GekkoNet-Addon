#include "Core/AddonHost.h"

#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstring>

namespace
{
	size_t HostBytesOf(uint32_t apiVersion)
	{
		using GekkoAddon::Core::AddonHost;

		if (apiVersion >= AddonHost::kGameIdApiVersion)
			return sizeof(Uni2AddonHost);

		if (apiVersion >= AddonHost::kTimingApiVersion)
			return offsetof(Uni2AddonHost, getGameId);

		if (apiVersion >= AddonHost::kGameTextApiVersion)
			return offsetof(Uni2AddonHost, getDisplayTimingInfo);

		return offsetof(Uni2AddonHost, drawGameText);
	}
}

namespace GekkoAddon::Core
{
	AddonHost& AddonHost::Instance()
	{
		static AddonHost instance;
		return instance;
	}

	bool AddonHost::Bind(const Uni2AddonHost* host)
	{
		if (host == nullptr || host->apiVersion < kMinApiVersion)
			return false;

		m_host = {};
		std::memcpy(&m_host, host, HostBytesOf(host->apiVersion));
		m_bound = true;
		return true;
	}

	void AddonHost::Reset()
	{
		m_host = {};
		m_bound = false;
	}

	void AddonHost::Log(int level, const char* fmt, ...) const
	{
		if (!m_bound || m_host.log == nullptr || fmt == nullptr)
			return;

		char buffer[512] = {};
		va_list args;
		va_start(args, fmt);
		vsnprintf(buffer, sizeof(buffer), fmt, args);
		va_end(args);
		m_host.log(level, buffer);
	}

	void AddonHost::ShowToast(bool enabled, int kind, const char* fmt, ...) const
	{
		if (!enabled || !m_bound || m_host.showToast == nullptr || fmt == nullptr || IsStreamerMode())
			return;

		char buffer[256] = {};
		va_list args;
		va_start(args, fmt);
		vsnprintf(buffer, sizeof(buffer), fmt, args);
		va_end(args);
		m_host.showToast(kind, "GekkoNet", buffer);
	}

	uintptr_t AddonHost::RvaToAddress(uintptr_t rva) const
	{
		if (!m_bound || m_host.rvaToAddress == nullptr)
			return 0;

		return m_host.rvaToAddress(rva);
	}

	uintptr_t AddonHost::SignatureAddress(uintptr_t rva) const
	{
		if (!m_bound || m_host.signatureAddress == nullptr)
			return 0;

		return m_host.signatureAddress(rva);
	}

	const char* AddonHost::GameId() const
	{
		if (!m_bound || m_host.getGameId == nullptr)
			return UNI2_GAME_ID_UNI2;

		return m_host.getGameId();
	}

	uintptr_t AddonHost::GameAddress(const char* name) const
	{
		if (!m_bound || m_host.getGameAddress == nullptr)
			return 0;

		return m_host.getGameAddress(name);
	}

	uint64_t AddonHost::GetLobbyId() const
	{
		if (!m_bound || m_host.getLobbyId == nullptr)
			return 0;

		return m_host.getLobbyId();
	}

	void AddonHost::NoteNetPlayer(int side, bool local, uint64_t steamId) const
	{
		if (m_bound && m_host.noteNetPlayer != nullptr)
			m_host.noteNetPlayer(side, local, steamId);
	}

	bool AddonHost::ReadMemory(void* dst, uintptr_t address, size_t size) const
	{
		if (!m_bound || m_host.readMemory == nullptr || address == 0)
			return false;

		return m_host.readMemory(dst, address, size);
	}

	bool AddonHost::WriteMemory(uintptr_t address, const void* src, size_t size) const
	{
		if (!m_bound || m_host.writeMemory == nullptr || address == 0)
			return false;

		return m_host.writeMemory(address, src, size);
	}

	uint32_t AddonHost::ReadDwordRva(uintptr_t rva) const
	{
		uint32_t value = 0;
		ReadValue(RvaToAddress(rva), value);
		return value;
	}

	void AddonHost::WriteDwordRva(uintptr_t rva, uint32_t value) const
	{
		WriteValue(RvaToAddress(rva), value);
	}

	uint64_t AddonHost::GetLocalSteamId() const
	{
		if (!m_bound || m_host.getLocalSteamId == nullptr)
			return 0;

		return m_host.getLocalSteamId();
	}

	int AddonHost::GetConfigInt(const char* section, const char* key, int fallback) const
	{
		if (!m_bound || m_host.configGetInt == nullptr)
			return fallback;

		return m_host.configGetInt(section, key, fallback);
	}

	bool AddonHost::GetConfigString(const char* section, const char* key, const char* fallback, char* outBuf,
		size_t outSize) const
	{
		if (!m_bound || m_host.configGetString == nullptr || outBuf == nullptr || outSize == 0)
			return false;

		return m_host.configGetString(section, key, fallback, outBuf, outSize);
	}

	void AddonHost::SetConfigString(const char* section, const char* key, const char* value) const
	{
		if (!m_bound || m_host.configSetString == nullptr || section == nullptr || key == nullptr)
			return;

		m_host.configSetString(section, key, value != nullptr ? value : "");
	}

	bool AddonHost::CreateHook(void* target, void* detour, void** original, const char* label) const
	{
		if (!m_bound || m_host.createHook == nullptr || target == nullptr)
			return false;

		return m_host.createHook(target, detour, original, label);
	}

	void AddonHost::SetHookEnabled(void* target, bool enabled) const
	{
		if (!m_bound || m_host.setHookEnabled == nullptr || target == nullptr)
			return;

		m_host.setHookEnabled(target, enabled);
	}

	bool AddonHost::IsInMatch() const
	{
		return m_bound && m_host.isInMatch != nullptr && m_host.isInMatch();
	}

	bool AddonHost::IsStreamerMode() const
	{
		return m_bound && GetConfigInt("Overlay", "StreamerMode", 0) != 0;
	}

	void AddonHost::RegisterNetSessionProvider(Uni2QueryNetSessionFn cb, void* user) const
	{
		if (!m_bound || m_host.registerNetSessionProvider == nullptr)
			return;

		m_host.registerNetSessionProvider(cb, user);
	}

	void AddonHost::RegisterConfirmedInputProvider(Uni2GetConfirmedFrameFn getConfirmed,
		Uni2ReadConfirmedInputFn readInput, void* user) const
	{
		if (!m_bound || m_host.registerConfirmedInputProvider == nullptr)
			return;

		m_host.registerConfirmedInputProvider(getConfirmed, readInput, user);
	}

	bool AddonHost::CanDrawGameText() const
	{
		return m_bound && m_host.apiVersion >= kGameTextApiVersion && m_host.drawGameText != nullptr;
	}

	bool AddonHost::DrawGameText(int align, int x, int y, const char* text, uint32_t colour, int layer,
		int scale) const
	{
		if (!CanDrawGameText())
			return false;

		return m_host.drawGameText(align, x, y, text, colour, layer, UNI2_GAME_FONT_CURRENT, scale);
	}

	bool AddonHost::GetDisplayTimingInfo(double& outRefreshHz, int& outRefreshesPerFrame) const
	{
		if (!m_bound || m_host.apiVersion < kTimingApiVersion || m_host.getDisplayTimingInfo == nullptr)
			return false;

		return m_host.getDisplayTimingInfo(&outRefreshHz, &outRefreshesPerFrame);
	}

	void AddonHost::SetDisplayPhaseOffsetNs(int64_t offsetNs) const
	{
		if (!m_bound || m_host.apiVersion < kTimingApiVersion || m_host.setDisplayPhaseOffsetNs == nullptr)
			return;

		m_host.setDisplayPhaseOffsetNs(offsetNs);
	}

	int AddonHost::GetRoundIndex() const
	{
		if (!m_bound || m_host.apiVersion < kTimingApiVersion || m_host.getRoundIndex == nullptr)
			return 0;

		return m_host.getRoundIndex();
	}

	void AddonHost::SetCatchUp(bool (__stdcall* cb)(void* user), void* user) const
	{
		if (!m_bound || m_host.setCatchUp == nullptr)
			return;

		m_host.setCatchUp(cb, user);
	}

	void AddonHost::SetPresentSkip(bool (__stdcall* cb)(void* user), void* user) const
	{
		if (!m_bound || m_host.setPresentSkip == nullptr)
			return;

		m_host.setPresentSkip(cb, user);
	}

	void AddonHost::SetSessionBuilder(bool (__stdcall* cb)(void* holder, void* user), void* user) const
	{
		if (!m_bound || m_host.setSessionBuilder == nullptr)
			return;

		m_host.setSessionBuilder(cb, user);
	}

	bool AddonHost::AddMainMenuButton(const char* id, const char* label, const char* summary,
		void (__stdcall* onToggle)(void*), bool (__stdcall* isOpen)(void*), void* user) const
	{
		if (!m_bound || m_host.addMainMenuButton == nullptr)
			return false;

		return m_host.addMainMenuButton(id, label, summary, onToggle, isOpen, user);
	}
}
