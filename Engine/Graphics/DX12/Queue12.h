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
#include "Graphics\DX12\DirectXCommon.h"
#include "Graphics\DX12\CommandAllocatorPool12.h"


namespace Luna::DX12
{

// Forward declarations
class GraphicsDevice;


class Queue : public IQueue
{
public:
	Queue(ID3D12Device* device, QueueType queueType);
	~Queue();

	ID3D12CommandQueue* GetCommandQueue() noexcept { return m_dxQueue.get(); }

	uint64_t ExecuteCommandList(ID3D12CommandList* commandList);
	ID3D12CommandAllocator* RequestAllocator();
	void DiscardAllocator(uint64_t fenceValueForReset, ID3D12CommandAllocator* allocator);

	// IQueue interface
	uint64_t IncrementFence() override;
	bool IsFenceComplete(uint64_t fenceValue) override;
	void StallForFence(uint64_t fenceValue) override;
	void StallForProducer(const IQueue* queue) override;
	void WaitForFence(uint64_t fenceValue) override;
	uint64_t GetNextFenceValue() const noexcept override { return m_nextFenceValue.load(std::memory_order_acquire); }
	uint64_t GetLastSubmittedFenceValue() const noexcept override { return m_lastSubmittedFenceValue.load(std::memory_order_acquire); }
	uint64_t GetLastCompletedFenceValue() const noexcept override { return m_lastCompletedFenceValue.load(std::memory_order_acquire); }
	
private:
	uint64_t UpdateLastCompletedFenceValue(uint64_t venceValue) noexcept;

private:
	wil::com_ptr<ID3D12CommandQueue> m_dxQueue;
	QueueType m_type{ QueueType::Graphics };

	CommandAllocatorPool m_allocatorPool;
	std::mutex m_fenceMutex;

	wil::com_ptr<ID3D12Fence> m_dxFence;
	std::atomic_uint64_t m_nextFenceValue;
	std::atomic_uint64_t m_lastCompletedFenceValue;
	std::atomic_uint64_t m_lastSubmittedFenceValue;
	Microsoft::WRL::Wrappers::Event m_fenceEvent;
};

} // namespace Luna::DX12
