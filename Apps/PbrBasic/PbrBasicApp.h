//
// This code is licensed under the MIT License (MIT).
// THIS CODE IS PROVIDED *AS IS* WITHOUT WARRANTY OF
// ANY KIND, EITHER EXPRESS OR IMPLIED, INCLUDING ANY
// IMPLIED WARRANTIES OF FITNESS FOR A PARTICULAR
// PURPOSE, MERCHANTABILITY, OR NON-INFRINGEMENT.
//
// Author:  David Elder
//

#pragma once

#include "Application.h"


class PbrBasicApp : public Luna::Application
{
public:
	PbrBasicApp(uint32_t width, uint32_t height);

	int ProcessCommandLine(int argc, char* argv[]) final;

	void Configure() final;
	void Startup() final;
	void PreShutdown() final;
	void Shutdown() final;

	void Update() final;
	void Render() final;

protected:
	void CreateDeviceDependentResources() final;
	void CreateWindowSizeDependentResources() final;

	void InitRootSignature();
	void InitPipeline();

protected:
	struct SceneConstants
	{
		Math::Matrix4 projectionMatrix{ Math::kIdentity };
		Math::Matrix4 viewMatrix{ Math::kIdentity };
		Math::Matrix4 modelMatrix{ Math::kIdentity };
		Math::Vector3 cameraPosition{ Math::kZero };
	};
	SceneConstants m_sceneConstants;

	struct Lights
	{
		Math::Vector4 lights[4];
	};
	Lights m_lights;

	// Constant buffers
	Luna::GpuBufferPtr m_sceneConstantBuffer;
	Luna::GpuBufferPtr m_lightConstantBuffer;

	// Root signature, graphics PSO
	Luna::RootSignaturePtr m_rootSignature;
	Luna::GraphicsPipelinePtr m_graphicsPipeline;

	// Materials
	struct Material
	{
		struct
		{
			float roughness;
			float metallic;
			float r, g, b;
		} params{};
		std::string name;
		Material() {}
		Material(const std::string& name, Luna::Color color, float r, float m)
		{
			this->name = name;
			params.roughness = r;
			params.metallic = m;
			params.r = color.R();
			params.g = color.G();
			params.b = color.B();
		}
	};
};