#include "Ui/SettingsView.h"

#include "Ui/RmlTemplates.h"

#include <cstdio>

namespace
{
	constexpr const char* kPreviewIds[] = { "prev-0", "prev-1", "prev-2", "prev-3" };
}

namespace GekkoAddon::Ui
{
	bool SettingsView::Bind(Rml::Context* context, bool devUiTest, const SettingsViewCallbacks& callbacks)
	{
		Detach();
		m_devUiTest = devUiTest;
		m_callbacks = callbacks;

		if (context == nullptr)
			return false;

		m_doc = context->LoadDocumentFromMemory(Templates::kSettingsRml, "gekkonet_settings.rml");
		if (m_doc == nullptr)
			return false;

		m_btnClose = m_doc->GetElementById("btn-close");
		m_btnEnabled = m_doc->GetElementById("btn-enabled");
		m_btnToast = m_doc->GetElementById("btn-toast");
		m_accentBar = m_doc->GetElementById("accent-bar");
		m_headerOrb = m_doc->GetElementById("hdr-orb");
		m_headerStatus = m_doc->GetElementById("hdr-status");
		m_devSection = m_doc->GetElementById("dev-section");

		auto attachClick = [this](Rml::Element* el)
		{
			if (el != nullptr)
				el->AddEventListener(Rml::EventId::Click, this);
		};

		attachClick(m_btnClose);
		attachClick(m_btnEnabled);
		attachClick(m_btnToast);

		for (int i = 0; i < kPreviewButtonCount; ++i)
		{
			m_previewButtons[i] = m_doc->GetElementById(kPreviewIds[i]);
			attachClick(m_previewButtons[i]);
		}

		m_doc->Hide();
		return true;
	}

	void SettingsView::Detach()
	{
		auto detachClick = [this](Rml::Element* el)
		{
			if (el != nullptr)
				el->RemoveEventListener(Rml::EventId::Click, this);
		};

		detachClick(m_btnClose);
		detachClick(m_btnEnabled);
		detachClick(m_btnToast);
		for (auto*& btn : m_previewButtons)
		{
			detachClick(btn);
			btn = nullptr;
		}

		m_doc = nullptr;
		m_btnClose = nullptr;
		m_btnEnabled = nullptr;
		m_btnToast = nullptr;
		m_accentBar = nullptr;
		m_headerOrb = nullptr;
		m_headerStatus = nullptr;
		m_devSection = nullptr;
	}

	void SettingsView::ApplySwitch(Rml::Element* element, bool on)
	{
		if (element == nullptr)
			return;

		element->SetClass("on", on);
		element->SetClass("off", !on);
	}

	void SettingsView::Refresh(const Core::Config& config, Domain::PreviewMode previewMode)
	{
		if (m_doc == nullptr)
			return;

		ApplySwitch(m_btnEnabled, config.enabled);
		ApplySwitch(m_btnToast, config.showToast);

		if (m_accentBar != nullptr)
			m_accentBar->SetClass("off", !config.enabled);

		if (m_headerOrb != nullptr)
			m_headerOrb->SetClass("off", !config.enabled);

		if (m_headerStatus != nullptr)
		{
			m_headerStatus->SetInnerRML(config.enabled ? "ACTIVE" : "OFF");
			m_headerStatus->SetClass("on", config.enabled);
			m_headerStatus->SetClass("off", !config.enabled);
		}

		if (m_devSection != nullptr)
			m_devSection->SetClass("hidden", !m_devUiTest);

		if (!m_devUiTest)
			return;

		for (int i = 0; i < kPreviewButtonCount; ++i)
		{
			if (m_previewButtons[i] != nullptr)
				m_previewButtons[i]->SetClass("active", static_cast<int>(previewMode) == i);
		}
	}

	void SettingsView::SetVisible(bool visible)
	{
		if (m_doc == nullptr)
			return;

		if (visible)
		{
			m_doc->Show();
			return;
		}

		m_doc->Hide();
	}

	void SettingsView::ProcessEvent(Rml::Event& event)
	{
		Rml::Element* const target = event.GetCurrentElement();
		if (target == nullptr)
			return;

		const Rml::String& id = target->GetId();
		if (id == "btn-close")
		{
			if (m_callbacks.onClose != nullptr)
				m_callbacks.onClose();
			return;
		}

		if (id == "btn-enabled")
		{
			if (m_callbacks.onToggleEnabled != nullptr)
				m_callbacks.onToggleEnabled();
			return;
		}

		if (id == "btn-toast")
		{
			if (m_callbacks.onToggleToast != nullptr)
				m_callbacks.onToggleToast();
			return;
		}

		if (!m_devUiTest || m_callbacks.onSelectPreview == nullptr)
			return;

		for (int i = 0; i < kPreviewButtonCount; ++i)
		{
			if (id == kPreviewIds[i])
			{
				m_callbacks.onSelectPreview(static_cast<Domain::PreviewMode>(i));
				return;
			}
		}
	}
}
