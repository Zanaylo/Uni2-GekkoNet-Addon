#include "Core/AddonHost.h"

#include <cstdarg>
#include <cstdio>

namespace GekkoAddon::Core
{
	AddonHost& AddonHost::Instance()
	{
		static AddonHost instance;
		return instance;
	}

	bool AddonHost::Bind(const Uni2AddonHost* host)
	{
		if (host == nullptr || host->apiVersion < 3u)
			return false;

		m_host = *host;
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
		if (!enabled || !m_bound || m_host.showToast == nullptr || fmt == nullptr)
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

	bool AddonHost::GetLobbyMemberData(uint64_t steamId, const char* key, char* outBuf, size_t outSize) const
	{
		if (!m_bound || m_host.getLobbyMemberData == nullptr)
			return false;

		return m_host.getLobbyMemberData(steamId, key, outBuf, outSize);
	}

	int AddonHost::GetConfigInt(const char* section, const char* key, int fallback) const
	{
		if (!m_bound || m_host.configGetInt == nullptr)
			return fallback;

		return m_host.configGetInt(section, key, fallback);
	}

	void AddonHost::SetConfigInt(const char* section, const char* key, int value) const
	{
		if (!m_bound || m_host.configSetInt == nullptr)
			return;

		m_host.configSetInt(section, key, value);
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

	void AddonHost::SetOverlayBlocksInput(bool block) const
	{
		if (!m_bound || m_host.setOverlayBlocksInput == nullptr)
			return;

		m_host.setOverlayBlocksInput(block);
	}

	void* AddonHost::GetD3D9Device() const
	{
		if (!m_bound || m_host.getD3D9Device == nullptr)
			return nullptr;

		return m_host.getD3D9Device();
	}

	int AddonHost::GetRawScene() const
	{
		if (!m_bound)
			return 0;

		if (m_host.getRawScene != nullptr)
			return m_host.getRawScene();

		return m_host.getScene != nullptr ? m_host.getScene() : 0;
	}

	bool AddonHost::IsInMatch() const
	{
		return m_bound && m_host.isInMatch != nullptr && m_host.isInMatch();
	}

	bool AddonHost::IsOnline() const
	{
		return m_bound && m_host.isOnline != nullptr && m_host.isOnline();
	}

	bool AddonHost::IsSpectatorStoreHeld() const
	{
		return m_bound && m_host.apiVersion >= 3u &&
			m_host.isSpectatorStoreHeld != nullptr && m_host.isSpectatorStoreHeld();
	}

	void AddonHost::GetNetplaySummary(
		int& outBackend,
		bool& outSynchronizing,
		int& outPeerState,
		int& outSpectators,
		bool& outInRoom,
		int& outRoomSize) const
	{
		outBackend = 0;
		outSynchronizing = false;
		outPeerState = -1;
		outSpectators = 0;
		outInRoom = false;
		outRoomSize = 0;

		if (!m_bound || m_host.getNetplaySummary == nullptr)
			return;

		m_host.getNetplaySummary(
			&outBackend,
			&outSynchronizing,
			&outPeerState,
			&outSpectators,
			&outInRoom,
			&outRoomSize);
	}

	void AddonHost::RegisterNetSessionProvider(Uni2QueryNetSessionFn cb, void* user) const
	{
		if (!m_bound || m_host.apiVersion < 3u || m_host.registerNetSessionProvider == nullptr)
			return;

		m_host.registerNetSessionProvider(cb, user);
	}

	void AddonHost::RegisterConfirmedInputProvider(
		Uni2GetConfirmedFrameFn getConfirmed,
		Uni2ReadConfirmedInputFn readInput,
		void* user) const
	{
		if (!m_bound || m_host.apiVersion < 3u || m_host.registerConfirmedInputProvider == nullptr)
			return;

		m_host.registerConfirmedInputProvider(getConfirmed, readInput, user);
	}
}
