#pragma once

#include <RmlUi/Core/RenderInterface.h>
#include <d3d9.h>

#include <cstdint>
#include <vector>

namespace GekkoAddon::Ui
{
	class RmlD3D9Renderer final : public Rml::RenderInterface
	{
	public:
		RmlD3D9Renderer() = default;
		~RmlD3D9Renderer() override;

		void SetDevice(IDirect3DDevice9* device);
		bool BeginFrame(IDirect3DDevice9* device, int& outWidth, int& outHeight);
		void EndFrame();

		void OnDeviceLost();
		void OnDeviceReset();

		Rml::CompiledGeometryHandle CompileGeometry(
			Rml::Span<const Rml::Vertex> vertices,
			Rml::Span<const int> indices) override;

		void RenderGeometry(
			Rml::CompiledGeometryHandle geometry,
			Rml::Vector2f translation,
			Rml::TextureHandle texture) override;

		void ReleaseGeometry(Rml::CompiledGeometryHandle geometry) override;

		Rml::TextureHandle LoadTexture(Rml::Vector2i& textureDimensions, const Rml::String& source) override;
		Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> source, Rml::Vector2i sourceDimensions) override;
		void ReleaseTexture(Rml::TextureHandle texture) override;

		void EnableScissorRegion(bool enable) override;
		void SetScissorRegion(Rml::Rectanglei region) override;
		void SetTransform(const Rml::Matrix4f* transform) override;

	private:
		struct D3D9Vertex
		{
			float x;
			float y;
			float z;
			D3DCOLOR color;
			float u;
			float v;
		};

		struct CompiledGeom
		{
			std::vector<D3D9Vertex> vertices;
			std::vector<uint32_t> indices;
		};

		bool CaptureStateBlock();
		void ApplyRenderStates();
		void ApplyTransform(Rml::Vector2f translation);

		IDirect3DDevice9* m_device = nullptr;
		IDirect3DStateBlock9* m_stateBlock = nullptr;
		bool m_inFrame = false;
		bool m_openedScene = false;
		int m_viewportWidth = 1280;
		int m_viewportHeight = 720;
		bool m_hasTransform = false;
		D3DMATRIX m_transform = {};
	};
}
