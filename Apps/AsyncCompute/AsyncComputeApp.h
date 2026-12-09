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

namespace Luna
{

class IQueue;

} // namespace Luna


class TextureQueue
{
public:
	void Push(Luna::ColorBufferPtr& texture, uint64_t lastUse)
	{
		std::lock_guard guard(m_mutex);
		m_textureQueue.push({ texture, lastUse });
	}

	bool TryPop(Luna::ColorBufferPtr& outTexture, uint64_t& outLastUse)
	{
		std::lock_guard guard(m_mutex);

		if (m_textureQueue.empty())
		{
			return false;
		}

		auto& [texture, lastUse] = m_textureQueue.front();
		outTexture = texture;
		outLastUse = lastUse;

		m_textureQueue.pop();

		return true;
	}

private:
	std::queue<std::pair<Luna::ColorBufferPtr, uint64_t>> m_textureQueue;
	std::mutex m_mutex;
};


class AsyncComputeApp : public Luna::Application
{
public:
	AsyncComputeApp(uint32_t width, uint32_t height);
	~AsyncComputeApp();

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

	void InitRootSignatures();
	void InitGraphicsPipeline();
	void InitComputePipeline();
	void InitTexturesAndDescriptorSets();

	void AsyncThreadProc();
	void TerminateThread();

	Luna::DescriptorSetPtr GetDescriptorSet(Luna::ColorBufferPtr& texture, bool uavSet = false);

protected:

	// Root signatures, pipelines
	Luna::RootSignaturePtr m_graphicsRootSignature;
	Luna::RootSignaturePtr m_computeRootSignature;
	Luna::GraphicsPipelinePtr m_graphicsPipeline;
	Luna::ComputePipelinePtr m_computePipeline;
	bool m_pipelinesCreated{ false };

	// Texture queues
	TextureQueue m_renderToComputeQueue;
	TextureQueue m_computeToRenderQueue;
	Luna::ColorBufferPtr m_currentRenderTexture;
	uint64_t m_lastRenderTextureUse{ 0 };

	// Descriptor sets
	std::unordered_map<Luna::ColorBufferPtr, Luna::DescriptorSetPtr> m_srvDescriptorSets;
	std::unordered_map<Luna::ColorBufferPtr, Luna::DescriptorSetPtr> m_uavDescriptorSets;

	// Async compute thread
	std::thread m_asyncWorkerThread;
	std::atomic_bool m_terminate{ false };

	// Command queues
	Luna::IQueue* m_graphicsQueue{ nullptr };
	Luna::IQueue* m_computeQueue{ nullptr };
};