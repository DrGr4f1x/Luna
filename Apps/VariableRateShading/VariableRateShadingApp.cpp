//
// This code is licensed under the MIT License (MIT).
// THIS CODE IS PROVIDED *AS IS* WITHOUT WARRANTY OF
// ANY KIND, EITHER EXPRESS OR IMPLIED, INCLUDING ANY
// IMPLIED WARRANTIES OF FITNESS FOR A PARTICULAR
// PURPOSE, MERCHANTABILITY, OR NON-INFRINGEMENT.
//
// Author:  David Elder
//

#include "Stdafx.h"

#include "VariableRateShadingApp.h"

#include "BinaryReader.h"
#include "FileSystem.h"
#include "Graphics\CommandContext.h"
#include "Graphics\CommonStates.h"
#include "Graphics\Device.h"
#include "Graphics\DeviceCaps.h"

#include "SquidRoom.h"

using namespace Luna;
using namespace Math;
using namespace std;


VariableRateShadingApp::VariableRateShadingApp(uint32_t width, uint32_t height)
	: Application{ width, height, s_appName }
{
}


int VariableRateShadingApp::ProcessCommandLine(int argc, char* argv[])
{
	// Handle commandline arguments here
	return Application::ProcessCommandLine(argc, argv);
}


void VariableRateShadingApp::Configure()
{
	// Application config, before device creation
	Application::Configure();
}


void VariableRateShadingApp::Startup()
{
	// Application initialization, after device creation

	// Check for variable rate shading support at minimum of tier 1
	if (GetDevice()->GetDeviceCaps().tiers.shadingRate < 1)
	{
		Utility::ExitFatal("This app requires at least Variable Rate Shading Tier 1", "Not Supported");
	}
}


void VariableRateShadingApp::Shutdown()
{
	// Application cleanup on shutdown
}


void VariableRateShadingApp::Update()
{
	const float elapsedSeconds = (float)m_timer.GetElapsedSeconds();
	m_controller.Update(m_inputSystem.get(), elapsedSeconds, m_mouseMoveHandled);

	if (m_animate)
	{
		const float angleChange = 2.0f * elapsedSeconds;

		for (int i = 0; i < m_numLights; i++)
		{
			m_lightState[i].position = OrthogonalTransform::MakeYRotation(angleChange) * m_lightState[i].position;
			Vector3 eye{ m_lightState[i].position };
			Vector3 at{ 0.0f, 15.0f, 0.0f };
			Vector3 up{ 0.0f, 1.0f, 0.0f };
			switch (i)
			{
			case 4: up = Vector3{ 0.0f, 0.0f, -1.0f }; break;
			case 5: up = Vector3{ 0.0f, 0.0f, 1.0f }; break;
			}
			m_lightCameras[i].SetLookAt(eye, at, up);

			m_lightState[i].viewMatrix = m_lightCameras[i].GetViewMatrix();
			m_lightState[i].projectionMatrix = m_lightCameras[i].GetProjectionMatrix();
		}
	}

	UpdateConstantBuffers();
}


void VariableRateShadingApp::Render()
{
	auto& context = GraphicsContext::Begin("Scene");

	// Render shadows
	RenderShadows(context);
	context.TransitionResource(m_shadowDepthBuffer, ResourceState::PixelShaderResource);

	// Render refraction
	RenderRefraction(context);

	context.TransitionResource(GetColorBuffer(), ResourceState::RenderTarget);
	context.TransitionResource(GetDepthBuffer(), ResourceState::DepthWrite);
	context.ClearColor(GetColorBuffer());
	context.ClearDepthAndStencil(GetDepthBuffer());

	context.BeginRendering(GetColorBuffer(), GetDepthBuffer());

	context.SetViewportAndScissor(0u, 0u, GetWindowWidth(), GetWindowHeight());
	context.SetRootSignature(m_sceneRootSignature);
	context.SetGraphicsPipeline(m_sceneGraphicsPipeline);

	context.SetShadingRate(m_sceneShadingRate);

	context.SetIndexBuffer(m_indexBuffer);
	context.SetVertexBuffer(0, m_vertexBuffer);

	context.SetRootCBV(0, m_sceneConstantBuffer);
	context.SetDescriptorTable(2, m_shadowSrvTable);

	for (int i = 0; i < _countof(SampleAssets::s_draws); ++i)
	{
		const SampleAssets::DrawParameters& drawArgs = SampleAssets::s_draws[i];
		context.SetDescriptorTable(1, m_drawTables[i]);

		context.DrawIndexedInstanced(drawArgs.indexCount, 1, drawArgs.indexStart, drawArgs.vertexBase, 0);
	}

	context.EndRendering();

	RenderUI(context);

	context.TransitionResource(GetColorBuffer(), ResourceState::Present);

	context.Finish();
}


void VariableRateShadingApp::CreateDeviceDependentResources()
{
	m_camera.SetPerspectiveMatrix(
		DirectX::XMConvertToRadians(60.0f),
		GetWindowAspectRatio(),
		0.1f,
		512.0f);
	Vector3 cameraPosition{ 0.0f, 17.1954231f, -28.555980f };
	m_camera.SetPosition(cameraPosition);

	// Create constant buffers
	m_sceneConstantBuffer = CreateConstantBuffer("Scene Constant Buffer", 1, sizeof(SceneConstants));
	m_shadowConstantBuffer = CreateConstantBuffer("Shadow Constant Buffer", 1, sizeof(SceneConstants));
	m_glassConstantBuffer = CreateConstantBuffer("Glass Constant Buffer", 1, sizeof(GlassConstants));

	InitShadowDepthBuffer();
	InitLights();
	LoadAssets();
	InitRootSignatures();
	InitDescriptors();

	m_controller.RefreshFromCamera();
	m_controller.SetCameraMode(CameraMode::ArcBall);
	Vector3 target{ 0.0f, 8.0f, 0.0f };
	m_controller.SetOrbitTarget(target, Length(cameraPosition - target), 0.25f);
	m_controller.SlowMovement(true);
	m_controller.SlowRotation(false);
	m_controller.SetSpeedScale(0.25f);
}


void VariableRateShadingApp::CreateWindowSizeDependentResources()
{
	// Create any resources that depend on window size.  May be called when the window size changes.
	if (!m_pipelinesCreated)
	{
		InitPipelines();
		m_pipelinesCreated = true;
	}

	m_camera.SetPerspectiveMatrix(
		DirectX::XMConvertToRadians(60.0f),
		GetWindowAspectRatio(),
		0.1f,
		512.0f);

	for (int i = 0; i < m_numLights; ++i)
	{
		m_lightCameras[i].SetPerspectiveMatrix(DirectX::XMConvertToRadians(90.0f), GetWindowAspectRatio(), 0.01f, 125.0f);
	}

	InitRefractionColorBuffer();
}


void VariableRateShadingApp::RenderShadows(GraphicsContext& context)
{
	context.TransitionResource(m_shadowDepthBuffer, ResourceState::DepthWrite);
	context.ClearDepth(m_shadowDepthBuffer);

	context.BeginRendering(m_shadowDepthBuffer);

	context.SetViewportAndScissor(0u, 0u, GetWindowWidth(), GetWindowHeight());
	context.SetRootSignature(m_shadowRootSignature);
	context.SetGraphicsPipeline(m_shadowGraphicsPipeline);

	context.SetIndexBuffer(m_indexBuffer);
	context.SetVertexBuffer(0, m_vertexBuffer);

	context.SetRootCBV(0, m_shadowConstantBuffer);

	for (int i = 0; i < _countof(SampleAssets::s_draws); ++i)
	{
		const SampleAssets::DrawParameters& drawArgs = SampleAssets::s_draws[i];
		context.DrawIndexedInstanced(drawArgs.indexCount, 1, drawArgs.indexStart, drawArgs.vertexBase, 0);
	}

	context.EndRendering();
}


void VariableRateShadingApp::RenderRefraction(GraphicsContext& context)
{ 

}


void VariableRateShadingApp::InitShadowDepthBuffer()
{
	DepthBufferDesc desc
	{
		.name					= "Shadow Depth Buffer",
		.width					= GetWindowWidth(),
		.height					= GetWindowHeight(),
		.format					= Format::D32,
		.createShaderResources	= true
	};

	m_shadowDepthBuffer = CreateDepthBuffer(desc);
}


void VariableRateShadingApp::InitRefractionColorBuffer()
{
	ColorBufferDesc desc
	{
		.name		= "Refraction Color Buffer",
		.width		= GetWindowWidth(),
		.height		= GetWindowHeight(),
		.format		= GetColorFormat()
	};

	m_refractionBuffer = CreateColorBuffer(desc);
}


void VariableRateShadingApp::InitLights()
{
	for (int i = 0; i < m_numLights; i++)
	{
		switch (i)
		{
		case 0: m_lightState[0].direction = { 0.0, 0.0f, 1.0f, 0.0f }; break;   // +z
#if m_numLights > 1
		case 1: m_lightState[1].direction = { 1.0, 0.0f, 0.0f, 0.0f }; break;   // +x
		case 2: m_lightState[2].direction = { 0.0, 0.0f, -1.0f, 0.0f }; break;  // -z
		case 3: m_lightState[3].direction = { -1.0, 0.0f, 0.0f, 0.0f }; break;  // -x
		case 4: m_lightState[4].direction = { 0.0, 1.0f, 0.0f, 0.0f }; break;   // +y
		case 5: m_lightState[5].direction = { 0.0, -1.0f, 0.0f, 0.0f }; break;  // -y
#endif
		}
		m_lightState[i].position = { 0.0f, 15.0f, -30.0f, 1.0f };
		m_lightState[i].falloff = { 120.0f, 1.0f, 0.0f, 1.0f };
		m_lightState[i].color = { 0.7f, 0.7f, 0.7f, 1.0f };

		Vector3 eye{ m_lightState[i].position };
		Vector3 at = eye + Vector3{ m_lightState[i].direction };
		Vector3 up = { 0.0f, 1.0f, 0.0f };
		switch (i)
		{
		case 4: up = { 0.0f, 0.0f, -1.0f }; break;
		case 5: up = { 0.0f, 0.0f, 1.0f }; break;
		}

		m_lightCameras[i].SetLookAt(eye, at, up);
		m_lightCameras[i].SetPerspectiveMatrix(DirectX::XMConvertToRadians(90.0f), GetWindowAspectRatio(), 0.01f, 125.0f);
	}
}


void VariableRateShadingApp::InitRootSignatures()
{
	RootSignatureDesc shadowDesc{
		.name = "Shadow Root Signature",
		.rootParameters = {
			RootCBV(0, ShaderStage::Vertex)
		}
	};
	m_shadowRootSignature = CreateRootSignature(shadowDesc);

	RootSignatureDesc sceneDesc{
		.name				= "Scene Root Signature",
		.rootParameters		= {
			RootCBV(0, ShaderStage::Vertex | ShaderStage::Pixel),
			Table({ TextureSRV(0, 2) }, ShaderStage::Pixel),
			Table({ TextureSRV(2) }, ShaderStage::Pixel)
		},
		.staticSamplers		= { 
			StaticSampler(CommonStates::SamplerLinearClamp(), ShaderStage::Pixel), 
			StaticSampler(CommonStates::SamplerLinearWrap(), ShaderStage::Pixel) 
		}
	};
	m_sceneRootSignature = CreateRootSignature(sceneDesc);
}


void VariableRateShadingApp::InitPipelines()
{
	VertexStreamDesc vertexStreamDesc{
		.inputSlot				= 0,
		.stride					= sizeof(Vertex),
		.inputClassification	= InputClassification::PerVertexData
	};

	// Scene pipeline
	GraphicsPipelineDesc desc{
		.name					= "Scene Graphics Pipeline",
		.blendState				= CommonStates::BlendDisable(),
		.depthStencilState		= CommonStates::DepthStateReadWriteReversed(),
		.rasterizerState		= CommonStates::RasterizerDefaultCW(),
		.rtvFormats				= { GetColorFormat() },
		.dsvFormat				= GetDepthFormat(),
		.variableRateShading	= true,
		.topology				= PrimitiveTopology::TriangleList,
		.vertexShader			= { .shaderFile = "ShadowsAndSceneVS" },
		.pixelShader			= { .shaderFile = "ShadowsAndScenePS" },
		.vertexStreams			= { vertexStreamDesc },
		.vertexElements			= SampleAssets::s_standardVertexElements,
		.rootSignature			= m_sceneRootSignature
	};

	m_sceneGraphicsPipeline = CreateGraphicsPipeline(desc);

	// Refraction pipeline
	desc.name = "Refraction Graphics Pipeline";
	desc.vertexShader = { .shaderFile = "RefractionVS" };
	desc.pixelShader = { .shaderFile = "RefractionPS" };

	m_refractionGraphicsPipeline = CreateGraphicsPipeline(desc);

	// Shadow pipeline
	desc.name = "Shadow Graphics Pipeline";
	desc.variableRateShading = false;
	desc.vertexShader = { .shaderFile = "ShadowsAndSceneVS" };
	desc.pixelShader = {};
	desc.rtvFormats = {};
	desc.dsvFormat = Format::D32;
	desc.rootSignature = m_shadowRootSignature;

	m_shadowGraphicsPipeline = CreateGraphicsPipeline(desc);
}


void VariableRateShadingApp::InitDescriptors()
{
	m_shadowSrvTable = AllocateDescriptorTable(m_sceneRootSignature, 2, { m_shadowDepthBuffer });

	// One table per draw, holding its diffuse and normal textures
	for (const auto& drawArgs : SampleAssets::s_draws)
	{
		m_drawTables.push_back(AllocateDescriptorTable(m_sceneRootSignature, 1,
			{ m_textures[drawArgs.diffuseTextureIndex],
			  m_textures[drawArgs.normalTextureIndex] }));
	}
}


void VariableRateShadingApp::LoadAssets()
{
	using namespace SampleAssets;

	string filepath = m_fileSystem->GetFullPath(s_dataFileName);

	size_t dataSize = 0;
	unique_ptr<std::byte[]> data;
	BinaryReader::ReadEntireFile(filepath, data, &dataSize);

	// Create vertex and index buffers
	size_t numVertices = s_vertexDataSize / s_standardVertexStride;
	m_vertexBuffer = CreateVertexBuffer("Vertex Buffer", numVertices, s_standardVertexStride, data.get() + s_vertexDataOffset);

	// Compute scene bounding box
	Vertex* currentVertex = (Vertex*)(data.get() + s_vertexDataOffset);
	constexpr float maxF = numeric_limits<float>::max();
	Vector3 minExtents{ maxF, maxF, maxF };
	Vector3 maxExtents{ -maxF, -maxF, -maxF };
	for (uint32_t i = 0; i < numVertices; ++i)
	{
		Vector3 pos{ currentVertex->pos[0], currentVertex->pos[1], currentVertex->pos[2] };
		minExtents = Math::Min(minExtents, pos);
		maxExtents = Math::Max(maxExtents, pos);
		++currentVertex;
	}
	m_sceneBoundingBox = Math::BoundingBoxFromMinMax(minExtents, maxExtents);

	// Create index buffer
	GpuBufferDesc indexBufferDesc{
		.name			= "Index Buffer",
		.resourceType	= ResourceType::IndexBuffer,
		.memoryAccess	= MemoryAccess::GpuRead,
		.elementCount	= s_indexDataSize / sizeof(uint32_t),
		.elementSize	= sizeof(uint32_t),
		.initialData	= data.get() + s_indexDataOffset
	};
	m_indexBuffer = CreateGpuBuffer(indexBufferDesc);

	// Create textures
	uint32_t i = 0;
	auto device = GetDevice();
	for (const auto& textureData : s_textures)
	{
		string texName = format("SquidRoom_Texture_{}.dds", i++);

		TextureDesc desc{
			.name		= texName,
			.width		= textureData.width,
			.height		= textureData.height,
			.depth		= 1,
			.numMips	= 1,
			.format		= textureData.format,
			.dataSize	= textureData.data->size,
			.data		= data.get() + textureData.data->offset
		};

		TexturePtr texture = device->CreateTexture2D(desc);

		m_textures.push_back(texture);
	}
}


void VariableRateShadingApp::UpdateConstantBuffers()
{
	// Scale down the world a bit.
	const float worldScale = GetWorldScale();
	Math::Matrix4 worldScaleMatrix = Math::Matrix4::MakeScale(worldScale);
	m_sceneConstants.modelMatrix = worldScaleMatrix;
	m_shadowConstants.modelMatrix = worldScaleMatrix;

	auto width = GetWindowWidth();
	auto height = GetWindowHeight();

	m_sceneConstants.viewport = Math::Vector4{ (float)width, (float)height, 0.0f, 0.0f };

	// The scene pass is drawn from the main camera
	m_sceneConstants.viewMatrix = m_camera.GetViewMatrix();
	m_sceneConstants.projectionMatrix = m_camera.GetProjectionMatrix();

	// The shadow pass is drawn from the first light
	m_shadowConstants.viewMatrix = m_lightCameras[0].GetViewMatrix();
	m_shadowConstants.projectionMatrix = m_lightCameras[0].GetProjectionMatrix();

	for (int i = 0; i < m_numLights; ++i)
	{
		memcpy(&m_sceneConstants.lights[i], &m_lightState[i], sizeof(LightState));
		memcpy(&m_shadowConstants.lights[i], &m_lightState[i], sizeof(LightState));
	}

	// The shadow pass won't sample the shadow map, but rather write to it.
	m_shadowConstants.sampleShadowMap = FALSE;

	// The scene pass samples the shadow map.
	m_sceneConstants.sampleShadowMap = TRUE;

	m_shadowConstants.ambientColor = m_sceneConstants.ambientColor = { 0.1f, 0.2f, 0.3f, 1.0f };

	// Glass constants
	const float glassZ = SampleAssets::Glass::zPosition * GetWorldScale();

	// Set the clip plane for the scene constant buffer
	Vector3 cameraPos = m_camera.GetPosition();
	const float sign = (glassZ > cameraPos.GetZ()) ? 1.0f : -1.0f;
	m_sceneConstants.clipPlane = Vector4(0.0f, 0.0f, sign, -sign * glassZ);

	// Update the constant buffers
	m_sceneConstantBuffer->Update(sizeof(SceneConstants), &m_sceneConstants);
	m_shadowConstantBuffer->Update(sizeof(SceneConstants), &m_shadowConstants);
	m_glassConstantBuffer->Update(sizeof(GlassConstants), &m_glassConstants);
}