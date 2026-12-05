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

#include "Queue12.h"

#include "Graphics\DeviceManager.h"

using namespace std;
using namespace Microsoft::WRL;


namespace Luna::DX12
{

Queue::Queue(ID3D12Device* device, QueueType queueType)
	: m_type{ queueType }
	, m_allocatorPool{ device, CommandListTypeToDX12(QueueTypeToCommandListType(queueType)) }
	, m_nextFenceValue((uint64_t)queueType << 56 | 1)
	, m_lastSubmittedFenceValue{ 0 }
	, m_lastCompletedFenceValue((uint64_t)queueType << 56)
{
	auto queueDesc = D3D12_COMMAND_QUEUE_DESC{
		.Type		= CommandListTypeToDX12(QueueTypeToCommandListType(queueType)),
		.Flags		= D3D12_COMMAND_QUEUE_FLAG_NONE,
		.NodeMask	= 1
	};

	assert_succeeded(device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&m_dxQueue)));
	SetDebugName(m_dxQueue.get(), format("{} Queue", queueType));

	assert_succeeded(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_dxFence)));
	SetDebugName(m_dxFence.get(), format("{} Queue Fence", queueType));

	// We encode the queue type in the upper bits of the fence value so we can
	// determine which queue a fence is associated with.
	m_dxFence->Signal((uint64_t)m_type << 56);
	m_lastSubmittedFenceValue = (uint64_t)m_type << 56;
}


Queue::~Queue()
{
}


uint64_t Queue::ExecuteCommandList(ID3D12CommandList* commandList)
{
	lock_guard<mutex> lockGuard(m_fenceMutex);

	assert_succeeded(((ID3D12GraphicsCommandList*)commandList)->Close());

	// Kickoff the command list
	m_dxQueue->ExecuteCommandLists(1, &commandList);

	// Signal the next fence value (with the GPU)
	const uint64_t fenceValue = m_nextFenceValue.load(std::memory_order_relaxed);
	m_dxQueue->Signal(m_dxFence.get(), fenceValue);

	// And increment the fence value.
	m_lastSubmittedFenceValue.store(fenceValue, std::memory_order_release);
	m_nextFenceValue.store(fenceValue + 1, std::memory_order_release);

	return fenceValue;
}


ID3D12CommandAllocator* Queue::RequestAllocator()
{
	uint64_t completedFence = m_dxFence->GetCompletedValue();

	return m_allocatorPool.RequestAllocator(completedFence);
}


void Queue::DiscardAllocator(uint64_t fenceValueForReset, ID3D12CommandAllocator* allocator)
{
	m_allocatorPool.DiscardAllocator(fenceValueForReset, allocator);
}


uint64_t Queue::IncrementFence()
{
	lock_guard<mutex> lockGuard(m_fenceMutex);

	const uint64_t fenceValue = m_nextFenceValue.load(std::memory_order_relaxed);
	m_dxQueue->Signal(m_dxFence.get(), fenceValue);

	m_lastSubmittedFenceValue.store(fenceValue, std::memory_order_release);
	m_nextFenceValue.store(fenceValue + 1, std::memory_order_release);

	return fenceValue;
}


bool Queue::IsFenceComplete(uint64_t fenceValue)
{
	// Avoid querying the fence value by testing against the last one seen.
	uint64_t lastCompleted = m_lastCompletedFenceValue.load(std::memory_order_acquire);
	if (fenceValue > lastCompleted)

	{
		lastCompleted = UpdateLastCompletedFenceValue(m_dxFence->GetCompletedValue());
	}

	return fenceValue <= lastCompleted;
}


void Queue::StallForFence(uint64_t fenceValue)
{
	Queue* producer = (Queue*)GetDeviceManager()->GetQueue((QueueType)(fenceValue >> 56));
	m_dxQueue->Wait(producer->m_dxFence.get(), fenceValue);
}


void Queue::StallForProducer(const IQueue* producer)
{
	assert(producer->GetNextFenceValue() > 0);
	const Queue* producer12 = (const Queue*)producer;
	m_dxQueue->Wait(producer12->m_dxFence.get(), producer->GetNextFenceValue() - 1);
}


void Queue::WaitForFence(uint64_t fenceValue)
{
	if (IsFenceComplete(fenceValue))
	{
		return;
	}

	ThrowIfFailed(m_dxFence->SetEventOnCompletion(fenceValue, nullptr));

	UpdateLastCompletedFenceValue(fenceValue);
}


uint64_t Queue::UpdateLastCompletedFenceValue(uint64_t fenceValue) noexcept
{
	uint64_t lastCompleted = m_lastCompletedFenceValue.load(std::memory_order_acquire);
	while (lastCompleted < fenceValue &&
		!m_lastCompletedFenceValue.compare_exchange_weak(lastCompleted, fenceValue, std::memory_order_acq_rel))
	{}

	return std::max(lastCompleted, fenceValue);
}

} // namespace Luna::DX12