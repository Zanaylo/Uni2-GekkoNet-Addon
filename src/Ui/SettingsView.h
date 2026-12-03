#pragma once

#include "Core/Config.h"
#include "Domain/HudState.h"

#include <RmlUi/Core.h>

namespace GekkoAddon::Ui
{
	struct SettingsViewCallbacks
	{
		void (*onClose)() = nullptr;
		void (*onToggleEnabled)() = nullptr;
		void (*onToggleToast)() = nullptr;
		void (*onSelectPreview)(Domain::PreviewMode mode) = nullptr;
	};

	class SettingsView final : public Rml::EventListener
	{
	public:
		bool Bind(Rml::Context* context, bool devUiTest, const SettingsViewCallbacks& callbacks);
		void Detach();

		void Refresh(const Core::Config& config, Domain::PreviewMode previewMode);
		void SetVisible(bool visible);

		void ProcessEvent(Rml::Event& event) override;

	private:
		static constexpr int kPreviewButtonCount = 4;

		void ApplySwitch(Rml::Element* element, bool on);

		Rml::ElementDocument* m_doc = nullptr;
		Rml::Element* m_btnClose = nullptr;
		Rml::Element* m_btnEnabled = nullptr;
		Rml::Element* m_btnToast = nullptr;
		Rml::Element* m_accentBar = nullptr;
		Rml::Element* m_headerOrb = nullptr;
		Rml::Element* m_headerStatus = nullptr;
		Rml::Element* m_devSection = nullptr;
		Rml::Element* m_previewButtons[kPreviewButtonCount] = {};

		bool m_devUiTest = false;
		SettingsViewCallbacks m_callbacks = {};
	};
}
