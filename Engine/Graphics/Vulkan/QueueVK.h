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

#include "Graphics\Queue.h"
#include "Graphics\Vulkan\CommandBufferPoolVK.h"
#include "Graphics\Vulkan\SemaphoreVK.h"
#include "Graphics\Vulkan\VulkanCommon.h"


namespace Luna::VK
{

// Forward declarations
class GraphicsDevice;


class Queue : public IQueue
{
public:
	Queue(CVkDevice* device, VkQueue queue, QueueType queueType, uint32_t queueFamilyIndex, std::shared_ptr<std::mutex> submitMutex);

	void AddWaitSemaphore(SemaphorePtr semaphore, uint64_t value, VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
	void AddSignalSemaphore(SemaphorePtr semaphore, uint64_t value);

	VkQueue GetVkQueue() const noexcept { return m_vkQueue; }
	uint32_t GetQueueFamilyIndex() const noexcept { return m_queueFamilyIndex; }
	const std::shared_ptr<std::mutex>& GetSubmitMutex() const noexcept { return m_submitMutex; }
	SemaphorePtr GetTimelineSemaphore() const noexcept { return m_timelineSemaphore; }

	// IQueue interface
	uint64_t IncrementFence() override;
	bool IsFenceComplete(uint64_t fenceValue) override;
	void StallForFence(uint64_t fenceValue) override;
	void StallForProducer(const IQueue* queue) override;
	void WaitForFence(uint64_t fenceValue) override;

	uint64_t GetNextFenceValue() const noexcept override { return m_nextFenceValue.load(std::memory_order_acquire); }
	uint64_t GetLastCompletedFenceValue() const noexcept override { return m_lastCompletedFenceValue.load(std::memory_order_acquire); }
	uint64_t GetLastSubmittedFenceValue() const noexcept override { return m_lastSubmittedFenceValue.load(std::memory_order_acquire); }

	uint64_t ExecuteCommandList(VkCommandBuffer cmdList);
	VkResult Present(const VkPresentInfoKHR& presentInfo);
	VkCommandBuffer RequestCommandBuffer();
	void DiscardCommandBuffer(uint64_t fenceValueForReset, VkCommandBuffer commandBuffer);

private:
	wil::com_ptr<CVkCommandPool> CreateCommandPool();
	void AddSignalSemaphore_Locked(SemaphorePtr semaphore, uint64_t value);
	void ClearSemaphores();

	uint64_t UpdateLastCompletedFenceValue(uint64_t fenceValue) noexcept;

private:
	wil::com_ptr<CVkDevice> m_device;

	VkQueue m_vkQueue{};
	QueueType m_queueType{};
	uint32_t m_queueFamilyIndex{ 0 };

	CommandBufferPool m_commandBufferPool;
	std::shared_ptr<std::mutex> m_submitMutex;

	SemaphorePtr m_timelineSemaphore;
	std::atomic_uint64_t m_nextFenceValue{ 0 };
	std::atomic_uint64_t m_lastCompletedFenceValue{ 0 };
	std::atomic_uint64_t m_lastSubmittedFenceValue{ 0 };

	std::vector<SemaphorePtr> m_waitSemaphores;
	std::vector<uint64_t> m_waitSemaphoreValues;
	std::vector<VkPipelineStageFlags> m_waitDstStageMask;
	std::vector<SemaphorePtr> m_signalSemaphores;
	std::vector<uint64_t> m_signalSemaphoreValues;
};

} // namespace Luna::VK