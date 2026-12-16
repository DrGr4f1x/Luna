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

#include "PbrBasicApp.h"

#include "Graphics\CommandContext.h"
#include "Graphics\CommonStates.h"

using namespace Luna;
using namespace Math;
using namespace std;


PbrBasicApp::PbrBasicApp(uint32_t width, uint32_t height)
	: Application{ width, height, s_appName }
{
}


int PbrBasicApp::ProcessCommandLine(int argc, char* argv[])
{
	// Handle commandline arguments here
	return Application::ProcessCommandLine(argc, argv);
}


void PbrBasicApp::Configure()
{
	// Application config, before device creation
	Application::Configure();
}


void PbrBasicApp::Startup()
{
	// Application initialization, after device creation
}


void PbrBasicApp::PreShutdown()
{
	// Application pre-shutdown.  Use this for cleanup that needs to happen while the device is still live.
	// Example: terminating worker threads and async tasks.
}


void PbrBasicApp::Shutdown()
{
	// Application cleanup on shutdown
}


void PbrBasicApp::Update()
{
	// Application update tick
	// Set m_bIsRunning to false if your application wants to exit
}


void PbrBasicApp::Render()
{
	// Application main render loop
	Application::Render();
}


void PbrBasicApp::CreateDeviceDependentResources()
{
	// Create any resources that depend on the device, but not the window size
	InitRootSignature();
}


void PbrBasicApp::CreateWindowSizeDependentResources()
{
	// Create any resources that depend on window size.  May be called when the window size changes.
	if (!m_graphicsPipeline)
	{
		InitPipeline();
	}
}


void PbrBasicApp::InitRootSignature()
{
	RootSignatureDesc desc{
		.name = "Root Signature",
		.rootParameters = {
			Table({ ConstantBuffer }, ShaderStage::Vertex | ShaderStage::Pixel),
			Table({ ConstantBuffer(1) }, ShaderStage::Pixel),
			RootConstants(2, 8, ShaderStage::Vertex | ShaderStage::Pixel)
		}
	};

	m_rootSignature = CreateRootSignature(desc);
}


void PbrBasicApp::InitPipeline()
{
	auto vertexLayout = VertexLayout<VertexComponent::PositionNormal>();

	VertexStreamDesc vertexStreamDesc{
		.inputSlot				= 0,
		.stride					= vertexLayout.GetSizeInBytes(),
		.inputClassification	= InputClassification::PerVertexData
	};

	GraphicsPipelineDesc desc{
		.name				= "Graphics PSO",
		.blendState			= CommonStates::BlendDisable(),
		.depthStencilState	= CommonStates::DepthStateReadWriteReversed(),
		.rasterizerState	= CommonStates::RasterizerTwoSided(),
		.rtvFormats			= { GetColorFormat() },
		.dsvFormat			= GetDepthFormat(),
		.topology			= PrimitiveTopology::TriangleList,
		.vertexShader		= { .shaderFile = "PbrVS" },
		.pixelShader		= { .shaderFile = "PbrPS" },
		.vertexStreams		= { vertexStreamDesc },
		.vertexElements		= vertexLayout.GetElements(),
		.rootSignature		= m_rootSignature
	};
	m_graphicsPipeline = CreateGraphicsPipeline(desc);
}