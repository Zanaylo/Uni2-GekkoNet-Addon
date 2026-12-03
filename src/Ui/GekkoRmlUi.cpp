#include "Ui/GekkoRmlUi.h"

#include "Domain/HudState.h"
#include "Infra/GameMemory.h"
#include "Infra/GameOffsets.h"
#include "Ui/HudView.h"
#include "Ui/LobbySlotTracker.h"
#include "Ui/RmlD3D9Renderer.h"
#include "Ui/RmlSystemInterface.h"
#include "Ui/SettingsView.h"

#include <RmlUi/Core.h>
#include <Windows.h>
#include <windowsx.h>
#include <d3d9.h>

#include <cstdio>
#include <memory>

namespace
{
	const GekkoAddon::Core::AddonHost* g_host = nullptr;
	GekkoAddon::Ui::GekkoRmlUi::ConfigChangedFn g_onConfigChanged = nullptr;
	GekkoAddon::Core::Config g_config = {};
	bool g_devUiTest = false;

	volatile LONG g_deviceLost = 0;
	volatile LONG g_shuttingDown = 0;

	GekkoAddon::Ui::LobbySlotTracker g_slotTracker;
	GekkoAddon::Ui::HudView g_hudView;
	GekkoAddon::Ui::SettingsView g_settingsView;

	std::unique_ptr<GekkoAddon::Ui::RmlSystemInterface> g_sysInterface;
	std::unique_ptr<GekkoAddon::Ui::RmlD3D9Renderer> g_renderer;
	Rml::Context* g_context = nullptr;
	bool g_rmlInitialized = false;
	bool g_settingsOpen = false;
	GekkoAddon::Domain::PreviewMode g_previewMode = GekkoAddon::Domain::PreviewMode::Off;
	int g_ctxWidth = 0;
	int g_ctxHeight = 0;

	void ApplyContextDimensions(int width, int height)
	{
		g_ctxWidth = width;
		g_ctxHeight = height;
		g_context->SetDimensions(Rml::Vector2i(width, height));

		const float sx = static_cast<float>(width) / GekkoAddon::Ui::HudView::kVirtualWidth;
		const float sy = static_cast<float>(height) / GekkoAddon::Ui::HudView::kVirtualHeight;
		g_context->SetDensityIndependentPixelRatio(sx < sy ? sx : sy);
	}

	int ReadRoomGekkoCount()
	{
		if (g_host == nullptr)
			return 0;

		char val[16] = {};
		if (!g_host->GetLobbyMemberData(0, "__room_gekko_count", val, sizeof(val)))
			return 0;

		int count = 0;
		sscanf_s(val, "%d", &count);
		return count < 0 ? 0 : count;
	}

	void CommitConfigChange()
	{
		g_settingsView.Refresh(g_config, g_previewMode);

		if (g_onConfigChanged != nullptr)
			g_onConfigChanged(g_config);
	}

	void HandleCloseClicked()
	{
		GekkoAddon::Ui::GekkoRmlUi::ToggleSettingsPanel();
	}

	void HandleToggleEnabled()
	{
		g_config.enabled = !g_config.enabled;
		CommitConfigChange();
	}

	void HandleToggleToast()
	{
		g_config.showToast = !g_config.showToast;
		CommitConfigChange();
	}

	void HandleSelectPreview(GekkoAddon::Domain::PreviewMode mode)
	{
		g_previewMode = mode;
		g_settingsView.Refresh(g_config, g_previewMode);
	}

	bool EnsureRmlInitialized(IDirect3DDevice9* device, int width, int height)
	{
		if (g_rmlInitialized)
		{
			if (width != g_ctxWidth || height != g_ctxHeight)
				ApplyContextDimensions(width, height);
			return true;
		}

		g_sysInterface = std::make_unique<GekkoAddon::Ui::RmlSystemInterface>(g_host);
		g_renderer = std::make_unique<GekkoAddon::Ui::RmlD3D9Renderer>();
		g_renderer->SetDevice(device);

		Rml::SetSystemInterface(g_sysInterface.get());
		Rml::SetRenderInterface(g_renderer.get());

		if (!Rml::Initialise())
			return false;

		Rml::LoadFontFace("C:\\Windows\\Fonts\\segoeui.ttf");
		Rml::LoadFontFace("C:\\Windows\\Fonts\\segoeuib.ttf");
		Rml::LoadFontFace("C:\\Windows\\Fonts\\arial.ttf", true);

		g_context = Rml::CreateContext("gekkonet", Rml::Vector2i(width, height));
		if (g_context == nullptr)
			return false;

		ApplyContextDimensions(width, height);
		g_hudView.Bind(g_context);

		GekkoAddon::Ui::SettingsViewCallbacks callbacks = {};
		callbacks.onClose = &HandleCloseClicked;
		callbacks.onToggleEnabled = &HandleToggleEnabled;
		callbacks.onToggleToast = &HandleToggleToast;
		callbacks.onSelectPreview = &HandleSelectPreview;

		if (g_settingsView.Bind(g_context, g_devUiTest, callbacks))
			g_settingsView.Refresh(g_config, g_previewMode);

		g_rmlInitialized = true;
		return true;
	}

	GekkoAddon::Domain::HudSnapshotInput CaptureHudSnapshot()
	{
		GekkoAddon::Domain::HudSnapshotInput input = {};
		input.rawScene = g_host->GetRawScene();
		input.inMatch = g_host->IsInMatch();
		input.hostOnline = g_host->IsOnline();
		input.onlineFlag = GekkoAddon::Infra::GameMemory::ReadOnlineFlag(*g_host);
		input.addonEnabled = g_config.enabled;
		input.settingsOpen = g_settingsOpen;
		input.devUiTest = g_devUiTest;
		input.previewMode = g_previewMode;
		input.gekkoCount = ReadRoomGekkoCount();

		g_host->GetNetplaySummary(
			input.backend,
			input.synchronizing,
			input.peerState,
			input.spectators,
			input.inRoom,
			input.roomSize);

		return input;
	}

	void ScaleMouseToContext(void* hwnd, int& mx, int& my)
	{
		if (hwnd == nullptr)
			return;

		RECT cr = {};
		if (!GetClientRect(static_cast<HWND>(hwnd), &cr))
			return;

		const int cw = cr.right - cr.left;
		const int ch = cr.bottom - cr.top;
		if (cw <= 0 || ch <= 0 || (cw == g_ctxWidth && ch == g_ctxHeight))
			return;

		mx = static_cast<int>(static_cast<float>(mx) * static_cast<float>(g_ctxWidth) / static_cast<float>(cw));
		my = static_cast<int>(static_cast<float>(my) * static_cast<float>(g_ctxHeight) / static_cast<float>(ch));
	}
}

namespace GekkoAddon::Ui
{
	bool GekkoRmlUi::Install(
		const Core::AddonHost& host,
		const Core::Config& initialConfig,
		bool devUiTest,
		ConfigChangedFn onConfigChanged)
	{
		InterlockedExchange(&g_shuttingDown, 0);
		g_host = &host;
		g_config = initialConfig;
		g_devUiTest = devUiTest;
		g_onConfigChanged = onConfigChanged;
		g_slotTracker.Install(host);
		return true;
	}

	void GekkoRmlUi::Shutdown()
	{
		InterlockedExchange(&g_shuttingDown, 1);
		g_slotTracker.Shutdown();

		if (g_host != nullptr)
			g_host->SetOverlayBlocksInput(false);

		if (g_rmlInitialized)
		{
			g_settingsView.Detach();
			g_hudView.Reset();

			if (g_context != nullptr)
			{
				g_context->UnloadAllDocuments();
				g_context->Update();
				Rml::RemoveContext(g_context->GetName());
				g_context = nullptr;
			}

			Rml::Shutdown();
			Rml::SetRenderInterface(nullptr);
			Rml::SetSystemInterface(nullptr);
			g_rmlInitialized = false;
		}

		g_renderer.reset();
		g_sysInterface.reset();
		g_settingsOpen = false;
		g_previewMode = Domain::PreviewMode::Off;
		g_host = nullptr;
	}

	void GekkoRmlUi::SyncConfig(const Core::Config& cfg)
	{
		g_config = cfg;
		g_settingsView.Refresh(g_config, g_previewMode);
	}

	void GekkoRmlUi::ToggleSettingsPanel()
	{
		g_settingsOpen = !g_settingsOpen;
		if (g_settingsOpen)
			g_settingsView.Refresh(g_config, g_previewMode);

		g_settingsView.SetVisible(g_settingsOpen);

		if (g_host != nullptr)
			g_host->SetOverlayBlocksInput(g_settingsOpen);
	}

	bool GekkoRmlUi::IsSettingsPanelOpen()
	{
		return g_settingsOpen;
	}

	void GekkoRmlUi::OnD3D9Render()
	{
		if (InterlockedCompareExchange(&g_shuttingDown, 0, 0) != 0)
			return;

		if (g_host == nullptr || InterlockedCompareExchange(&g_deviceLost, 0, 0) != 0)
			return;

		auto* const device = static_cast<IDirect3DDevice9*>(g_host->GetD3D9Device());
		if (device == nullptr)
			return;

		const uint32_t nowFrame = g_slotTracker.AdvanceRenderFrame();

		D3DVIEWPORT9 vp = {};
		if (FAILED(device->GetViewport(&vp)) || vp.Width == 0 || vp.Height == 0)
			return;

		const int width = static_cast<int>(vp.Width);
		const int height = static_cast<int>(vp.Height);

		try
		{
			if (!EnsureRmlInitialized(device, width, height))
				return;

			const Domain::HudViewModel vm = Domain::HudPresenter::Build(CaptureHudSnapshot());
			DrawnLobbySlot slots[Infra::GameOffsets::kLobbySlotCount] = {};
			if (vm.showLobbyLayer)
				g_slotTracker.Snapshot(slots);

			if (!g_hudView.Update(*g_host, vm, slots, width, height, nowFrame))
				return;

			g_context->Update();

			int frameW = 0;
			int frameH = 0;
			if (!g_renderer->BeginFrame(device, frameW, frameH))
				return;

			g_context->Render();
			g_renderer->EndFrame();
		}
		catch (...)
		{
			if (g_renderer != nullptr)
				g_renderer->EndFrame();
		}
	}

	bool GekkoRmlUi::OnWndProc(void* hwnd, uint32_t msg, uintptr_t wParam, intptr_t lParam)
	{
		if (InterlockedCompareExchange(&g_shuttingDown, 0, 0) != 0)
			return false;

		if (!g_settingsOpen || !g_rmlInitialized || g_context == nullptr)
			return false;

		switch (msg)
		{
		case WM_MOUSEMOVE:
		{
			int mx = GET_X_LPARAM(lParam);
			int my = GET_Y_LPARAM(lParam);
			ScaleMouseToContext(hwnd, mx, my);
			g_context->ProcessMouseMove(mx, my, 0);
			return true;
		}
		case WM_LBUTTONDOWN:
			g_context->ProcessMouseButtonDown(0, 0);
			return true;
		case WM_LBUTTONUP:
			g_context->ProcessMouseButtonUp(0, 0);
			return true;
		case WM_KEYDOWN:
			if (wParam == VK_ESCAPE)
				ToggleSettingsPanel();
			return true;
		default:
			return false;
		}
	}

	void GekkoRmlUi::OnDeviceLost()
	{
		InterlockedExchange(&g_deviceLost, 1);
		if (g_renderer != nullptr)
			g_renderer->OnDeviceLost();
	}

	void GekkoRmlUi::OnDeviceReset()
	{
		if (g_renderer != nullptr)
			g_renderer->OnDeviceReset();

		InterlockedExchange(&g_deviceLost, 0);
	}
}
