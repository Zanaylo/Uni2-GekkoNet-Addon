#include "Ui/RmlD3D9Renderer.h"

#include <cstring>

namespace GekkoAddon::Ui
{
	namespace
	{
		constexpr DWORD kFvf = D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1;

		D3DMATRIX MakeIdentity()
		{
			D3DMATRIX m = {};
			m._11 = 1.0f;
			m._22 = 1.0f;
			m._33 = 1.0f;
			m._44 = 1.0f;
			return m;
		}

		D3DMATRIX MakeOrtho(float width, float height)
		{
			D3DMATRIX m = {};
			const float invW = width > 0.0f ? (2.0f / width) : 0.0f;
			const float invH = height > 0.0f ? (2.0f / height) : 0.0f;
			m._11 = invW;
			m._22 = -invH;
			m._33 = 1.0f;
			m._41 = -1.0f - 0.5f * invW;
			m._42 = 1.0f + 0.5f * invH;
			m._44 = 1.0f;
			return m;
		}
	}

	RmlD3D9Renderer::~RmlD3D9Renderer()
	{
		OnDeviceLost();
	}

	void RmlD3D9Renderer::SetDevice(IDirect3DDevice9* device)
	{
		if (m_device != device)
		{
			OnDeviceLost();
			m_device = device;
		}
	}

	void RmlD3D9Renderer::OnDeviceLost()
	{
		if (m_stateBlock != nullptr)
		{
			m_stateBlock->Release();
			m_stateBlock = nullptr;
		}
	}

	void RmlD3D9Renderer::OnDeviceReset()
	{
		// Managed textures survive Reset; state block is recreated lazily in BeginFrame.
	}

	bool RmlD3D9Renderer::BeginFrame(IDirect3DDevice9* device, int& outWidth, int& outHeight)
	{
		if (device == nullptr)
			return false;

		SetDevice(device);

		D3DVIEWPORT9 vp = {};
		if (FAILED(m_device->GetViewport(&vp)) || vp.Width == 0 || vp.Height == 0)
			return false;

		m_viewportWidth = static_cast<int>(vp.Width);
		m_viewportHeight = static_cast<int>(vp.Height);
		outWidth = m_viewportWidth;
		outHeight = m_viewportHeight;

		if (m_stateBlock == nullptr)
		{
			if (FAILED(m_device->CreateStateBlock(D3DSBT_ALL, &m_stateBlock)))
				return false;
		}
		else if (FAILED(m_stateBlock->Capture()))
		{
			return false;
		}

		m_openedScene = SUCCEEDED(m_device->BeginScene());
		if (!m_openedScene)
		{
			m_stateBlock->Apply();
			return false;
		}

		m_device->SetVertexShader(nullptr);
		m_device->SetPixelShader(nullptr);
		m_device->SetFVF(kFvf);

		m_device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
		m_device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
		m_device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
		m_device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
		m_device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
		m_device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
		m_device->SetRenderState(D3DRS_ZENABLE, FALSE);
		m_device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
		m_device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
		m_device->SetRenderState(D3DRS_LIGHTING, FALSE);
		m_device->SetRenderState(D3DRS_FOGENABLE, FALSE);
		m_device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
		m_device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
		m_device->SetRenderState(D3DRS_COLORWRITEENABLE, 0x0Fu);

		m_device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
		m_device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
		m_device->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
		m_device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
		m_device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
		m_device->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
		m_device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
		m_device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);

		m_device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
		m_device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
		m_device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
		m_device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
		m_device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);

		const D3DMATRIX identity = MakeIdentity();
		const D3DMATRIX ortho = MakeOrtho(static_cast<float>(m_viewportWidth), static_cast<float>(m_viewportHeight));
		m_device->SetTransform(D3DTS_WORLD, &identity);
		m_device->SetTransform(D3DTS_VIEW, &identity);
		m_device->SetTransform(D3DTS_PROJECTION, &ortho);

		m_hasTransform = false;
		m_transform = identity;
		m_inFrame = true;
		return true;
	}

	void RmlD3D9Renderer::EndFrame()
	{
		if (!m_inFrame)
			return;

		if (m_openedScene && m_device != nullptr)
			m_device->EndScene();

		if (m_stateBlock != nullptr)
			m_stateBlock->Apply();

		m_openedScene = false;
		m_inFrame = false;
	}

	Rml::CompiledGeometryHandle RmlD3D9Renderer::CompileGeometry(
		Rml::Span<const Rml::Vertex> vertices,
		Rml::Span<const int> indices)
	{
		if (vertices.empty() || indices.empty())
			return 0;

		auto* geom = new CompiledGeom();
		geom->vertices.resize(vertices.size());
		for (size_t i = 0; i < vertices.size(); ++i)
		{
			const Rml::Vertex& v = vertices[i];
			geom->vertices[i] = {
				v.position.x,
				v.position.y,
				0.0f,
				D3DCOLOR_ARGB(v.colour.alpha, v.colour.red, v.colour.green, v.colour.blue),
				v.tex_coord.x,
				v.tex_coord.y
			};
		}

		geom->indices.resize(indices.size());
		for (size_t i = 0; i < indices.size(); ++i)
			geom->indices[i] = static_cast<uint32_t>(indices[i]);

		return reinterpret_cast<Rml::CompiledGeometryHandle>(geom);
	}

	void RmlD3D9Renderer::ApplyTransform(Rml::Vector2f translation)
	{
		if (!m_hasTransform)
		{
			D3DMATRIX world = MakeIdentity();
			world._41 = translation.x;
			world._42 = translation.y;
			m_device->SetTransform(D3DTS_WORLD, &world);
			return;
		}

		D3DMATRIX t = MakeIdentity();
		t._41 = translation.x;
		t._42 = translation.y;

		// Row-vector multiply: world = T * m_transform
		D3DMATRIX world = {};
		for (int r = 0; r < 4; ++r)
		{
			for (int c = 0; c < 4; ++c)
			{
				world.m[r][c] =
					t.m[r][0] * m_transform.m[0][c] +
					t.m[r][1] * m_transform.m[1][c] +
					t.m[r][2] * m_transform.m[2][c] +
					t.m[r][3] * m_transform.m[3][c];
			}
		}
		m_device->SetTransform(D3DTS_WORLD, &world);
	}

	void RmlD3D9Renderer::RenderGeometry(
		Rml::CompiledGeometryHandle geometry,
		Rml::Vector2f translation,
		Rml::TextureHandle texture)
	{
		if (!m_inFrame || m_device == nullptr || geometry == 0)
			return;

		const auto* geom = reinterpret_cast<const CompiledGeom*>(geometry);
		if (geom->vertices.empty() || geom->indices.size() < 3)
			return;

		ApplyTransform(translation);

		auto* tex = reinterpret_cast<IDirect3DTexture9*>(texture);
		if (tex != nullptr)
		{
			m_device->SetTexture(0, tex);
			m_device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
			m_device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
		}
		else
		{
			m_device->SetTexture(0, nullptr);
			m_device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
			m_device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
		}

		m_device->DrawIndexedPrimitiveUP(
			D3DPT_TRIANGLELIST,
			0,
			static_cast<UINT>(geom->vertices.size()),
			static_cast<UINT>(geom->indices.size() / 3),
			geom->indices.data(),
			D3DFMT_INDEX32,
			geom->vertices.data(),
			sizeof(D3D9Vertex));
	}

	void RmlD3D9Renderer::ReleaseGeometry(Rml::CompiledGeometryHandle geometry)
	{
		delete reinterpret_cast<CompiledGeom*>(geometry);
	}

	Rml::TextureHandle RmlD3D9Renderer::LoadTexture(Rml::Vector2i&, const Rml::String&)
	{
		return 0;
	}

	Rml::TextureHandle RmlD3D9Renderer::GenerateTexture(
		Rml::Span<const Rml::byte> source,
		Rml::Vector2i source_dimensions)
	{
		if (m_device == nullptr || source_dimensions.x <= 0 || source_dimensions.y <= 0)
			return 0;

		const UINT w = static_cast<UINT>(source_dimensions.x);
		const UINT h = static_cast<UINT>(source_dimensions.y);
		if (source.size() < static_cast<size_t>(w) * static_cast<size_t>(h) * 4u)
			return 0;

		IDirect3DTexture9* tex = nullptr;
		if (FAILED(m_device->CreateTexture(w, h, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr)) || tex == nullptr)
			return 0;

		D3DLOCKED_RECT locked = {};
		if (FAILED(tex->LockRect(0, &locked, nullptr, 0)))
		{
			tex->Release();
			return 0;
		}

		const Rml::byte* src = source.data();
		auto* dstBytes = static_cast<uint8_t*>(locked.pBits);
		for (UINT y = 0; y < h; ++y)
		{
			auto* dstRow = reinterpret_cast<uint32_t*>(dstBytes + y * locked.Pitch);
			const Rml::byte* srcRow = src + static_cast<size_t>(y) * w * 4u;
			for (UINT x = 0; x < w; ++x)
			{
				const Rml::byte r = srcRow[x * 4 + 0];
				const Rml::byte g = srcRow[x * 4 + 1];
				const Rml::byte b = srcRow[x * 4 + 2];
				const Rml::byte a = srcRow[x * 4 + 3];
				dstRow[x] = D3DCOLOR_ARGB(a, r, g, b);
			}
		}

		tex->UnlockRect(0);
		return reinterpret_cast<Rml::TextureHandle>(tex);
	}

	void RmlD3D9Renderer::ReleaseTexture(Rml::TextureHandle texture)
	{
		if (texture != 0)
			reinterpret_cast<IDirect3DTexture9*>(texture)->Release();
	}

	void RmlD3D9Renderer::EnableScissorRegion(bool enable)
	{
		if (m_device != nullptr)
			m_device->SetRenderState(D3DRS_SCISSORTESTENABLE, enable ? TRUE : FALSE);
	}

	void RmlD3D9Renderer::SetScissorRegion(Rml::Rectanglei region)
	{
		if (m_device == nullptr)
			return;

		RECT rect = {};
		rect.left = region.Left();
		rect.top = region.Top();
		rect.right = region.Right();
		rect.bottom = region.Bottom();
		m_device->SetScissorRect(&rect);
	}

	void RmlD3D9Renderer::SetTransform(const Rml::Matrix4f* transform)
	{
		if (transform == nullptr)
		{
			m_hasTransform = false;
			m_transform = MakeIdentity();
			return;
		}

		m_hasTransform = true;
		// RmlUi Matrix4f is column-major; transpose into D3D9 row-major.
		const float* d = transform->data();
		for (int r = 0; r < 4; ++r)
		{
			for (int c = 0; c < 4; ++c)
				m_transform.m[r][c] = d[c * 4 + r];
		}
	}
}
