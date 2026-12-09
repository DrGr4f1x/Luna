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

#include "AsyncComputeApp.h"

#include "Graphics\CommandContext.h"
#include "Graphics\CommonStates.h"
#include "Graphics\DeviceManager.h"
#include "Graphics\Queue.h"

using namespace Luna;
using namespace Math;
using namespace std;


AsyncComputeApp::AsyncComputeApp(uint32_t width, uint32_t height)
	: Application{ width, height, s_appName }
{
}


AsyncComputeApp::~AsyncComputeApp()
{
	TerminateThread();
}


int AsyncComputeApp::ProcessCommandLine(int argc, char* argv[])
{
	// Handle commandline arguments here
	return Application::ProcessCommandLine(argc, argv);
}


void AsyncComputeApp::Configure()
{
	// Application config, before device creation
	Application::Configure();
}


void AsyncComputeApp::Startup()
{
	// Application initialization, after device creation
}


void AsyncComputeApp::PreShutdown()
{
	TerminateThread();
}


void AsyncComputeApp::Shutdown()
{
	// Application cleanup on shutdown
}


void AsyncComputeApp::Update()
{
	// Application update tick
	// Set m_bIsRunning to false if your application wants to exit
}


void AsyncComputeApp::Render()
{
	ColorBufferPtr texture;
	uint64_t lastUse = 0;
	if (m_computeToRenderQueue.TryPop(texture, lastUse))
	{
		std::swap(m_currentRenderTexture, texture);
		if (texture)
		{
			m_renderToComputeQueue.Push(texture, m_lastRenderTextureUse);
		}

		m_graphicsQueue->StallForFence(lastUse);
	}

	auto& context = GraphicsContext::Begin("Scene");

	context.TransitionResource(GetColorBuffer(), ResourceState::RenderTarget);
	context.ClearColor(GetColorBuffer());

	if (m_currentRenderTexture)
	{
		context.TransitionResource(m_currentRenderTexture, ResourceState::PixelShaderResource);

		context.BeginRendering(GetColorBuffer());

		context.SetViewportAndScissor(0u, 0u, GetWindowWidth(), GetWindowHeight());

		context.BindDescriptorHeap(GetDefaultDescriptorHeap());

		context.SetRootSignature(m_graphicsRootSignature);
		context.SetGraphicsPipeline(m_graphicsPipeline);

		context.SetDescriptors(0, GetDescriptorSet(m_currentRenderTexture));

		context.Draw(3);

		context.EndRendering();
	}

	context.TransitionResource(m_currentRenderTexture, ResourceState::UnorderedAccess);
	context.TransitionResource(GetColorBuffer(), ResourceState::Present);

	m_lastRenderTextureUse = context.Finish();
}


void AsyncComputeApp::CreateDeviceDependentResources()
{
	// Create any resources that depend on the device, but not the window size
	InitRootSignatures();
	InitComputePipeline();
	InitTexturesAndDescriptorSets();

	m_graphicsQueue = m_deviceManager->GetQueue(QueueType::Graphics);
	m_computeQueue = m_deviceManager->GetQueue(QueueType::Compute);

	TerminateThread();
	m_terminate = false;
	m_asyncWorkerThread = std::thread([this]() { this->AsyncThreadProc(); });
}


void AsyncComputeApp::CreateWindowSizeDependentResources()
{
	// Create any resources that depend on window size.  May be called when the window size changes.
	if (!m_pipelinesCreated)
	{
		InitGraphicsPipeline();
		m_pipelinesCreated = true;
	}
}


void AsyncComputeApp::InitRootSignatures()
{
	RootSignatureDesc graphicsDesc
	{
		.name = "Graphics Root Signature",
		.rootParameters = {
			Table({ TextureSRV }, ShaderStage::Pixel)
		},
		.staticSamplers = {
			StaticSampler(CommonStates::SamplerLinearClamp(), ShaderStage::Pixel)
		}
	};

	m_graphicsRootSignature = CreateRootSignature(graphicsDesc);

	RootSignatureDesc computeDesc
	{
		.name = "Compute Root Signature",
		.rootParameters = {
			RootConstants(0, sizeof(uint32_t), ShaderStage::Compute),
			Table({ TextureUAV }, ShaderStage::Compute)
		}
	};

	m_computeRootSignature = CreateRootSignature(computeDesc);
}


void AsyncComputeApp::InitGraphicsPipeline()
{
	GraphicsPipelineDesc graphicsDesc{
		.name				= "Graphics PSO",
		.blendState			= CommonStates::BlendDisable(),
		.depthStencilState	= CommonStates::DepthStateDisabled(),
		.rasterizerState	= CommonStates::RasterizerTwoSided(),
		.rtvFormats			= { GetColorFormat() },
		.topology			= PrimitiveTopology::TriangleList,
		.vertexShader		= { .shaderFile = "TriangleVS" },
		.pixelShader		= { .shaderFile = "TrianglePS" },
		.rootSignature		= m_graphicsRootSignature
	};

	m_graphicsPipeline = CreateGraphicsPipeline(graphicsDesc);
}


void AsyncComputeApp::InitComputePipeline()
{
	ComputePipelineDesc computeDesc{
		.name			= "Compute PSO",
		.computeShader	= {.shaderFile = "AsyncComputeCS" },
		.rootSignature	= m_computeRootSignature
	};

	m_computePipeline = CreateComputePipeline(computeDesc);
}


void AsyncComputeApp::InitTexturesAndDescriptorSets()
{
	ColorBufferDesc textureDesc{
		.width				= 512,
		.height				= 512,
		.format				= Format::RGBA8_UNorm,
		.multiQueueAccess	= true
	};

	constexpr uint32_t numTextures = 2;
	for (uint32_t i = 0; i < numTextures; ++i)
	{
		textureDesc.name = std::format("Texture {}", i);

		auto colorBuffer = CreateColorBuffer(textureDesc);
		m_renderToComputeQueue.Push(colorBuffer, 0);

		auto srvDescriptorSet = m_graphicsRootSignature->CreateDescriptorSet(0, colorBuffer);
		m_srvDescriptorSets.insert({ colorBuffer, srvDescriptorSet });

		auto uavDescriptorSet = m_computeRootSignature->CreateDescriptorSet(1, colorBuffer);
		m_uavDescriptorSets.insert({ colorBuffer, uavDescriptorSet });

		// Transition to UAV
		auto& context = CommandContext::Begin("UAV Transition");
		context.TransitionResource(colorBuffer, ResourceState::UnorderedAccess);
		context.Finish(true);
	}
}


void AsyncComputeApp::AsyncThreadProc()
{
	uint32_t counter = 0;

	using clock = std::chrono::steady_clock;
	constexpr std::chrono::microseconds intervalMicroseconds{ 10000 }; // 100Hz

	while (!m_terminate)
	{
		clock::time_point nextTimePoint = clock::now() + intervalMicroseconds;

		ColorBufferPtr texture;
		uint64_t lastUse = 0;
		while (!m_terminate && !m_renderToComputeQueue.TryPop(texture, lastUse))
		{}

		if (m_terminate)
			break;

		auto& context = ComputeContext::Begin("Async Compute", true /* bAsync */);

		context.BindDescriptorHeap(GetDefaultDescriptorHeap());
		context.SetRootSignature(m_computeRootSignature);
		context.SetComputePipeline(m_computePipeline);

		context.SetConstants(0, counter);
		context.SetDescriptors(1, GetDescriptorSet(texture, true));

		context.Dispatch2D(512, 512);

		if (lastUse > 0)
		{
			m_computeQueue->StallForFence(lastUse);
		}

		lastUse = context.Finish();

		m_computeToRenderQueue.Push(texture, lastUse);

		++counter;
		std::this_thread::sleep_until(nextTimePoint);
	}
}


DescriptorSetPtr AsyncComputeApp::GetDescriptorSet(ColorBufferPtr& texture, bool uavSet)
{
	DescriptorSetPtr descriptorSet;

	if (uavSet)
	{
		auto res = m_uavDescriptorSets.find(texture);
		if (res != m_uavDescriptorSets.end())
		{
			descriptorSet = res->second;
		}
	}
	else
	{
		auto res = m_srvDescriptorSets.find(texture);
		if (res != m_srvDescriptorSets.end())
		{
			descriptorSet = res->second;
		}
	}

	assert(descriptorSet);
	return descriptorSet;
}


void AsyncComputeApp::TerminateThread()
{
	m_terminate = true;
	if (m_asyncWorkerThread.joinable())
	{
		m_asyncWorkerThread.join();
	}
}