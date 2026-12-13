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

#include "Graphics\DescriptorHeap.h"

#include "Graphics\DX12\DirectXCommon.h"


namespace Luna::DX12
{

class Device;


// A shader-visible CBV_SRV_UAV or SAMPLER heap.  Implements both IDescriptorHeap and IDescriptorPile;
// Device::CreateDescriptorHeap hands it out as the former.
class DescriptorHeap : public IDescriptorPile
{
	friend class Device;

public:
	DescriptorHeapType GetType() const noexcept override { return m_type; }
	uint32_t Count() const noexcept override { return m_numDescriptors; }

	ID3D12DescriptorHeap* GetHeap() const noexcept { return m_heap.get(); }
	uint32_t GetIncrement() const noexcept { return m_increment; }

	D3D12_CPU_DESCRIPTOR_HANDLE GetCpuHandle(uint32_t index) const noexcept
	{
		assert(index < m_numDescriptors);
		return D3D12_CPU_DESCRIPTOR_HANDLE{ .ptr = m_firstCpuHandle.ptr + (SIZE_T)index * m_increment };
	}

	D3D12_GPU_DESCRIPTOR_HANDLE GetGpuHandle(uint32_t index) const noexcept
	{
		assert(index < m_numDescriptors);
		return D3D12_GPU_DESCRIPTOR_HANDLE{ .ptr = m_firstGpuHandle.ptr + (UINT64)index * m_increment };
	}

protected:
	void WriteDescriptor(uint32_t index, const IDescriptor* descriptor) override;

private:
	ID3D12Device* m_d3d12Device{ nullptr };
	wil::com_ptr<ID3D12DescriptorHeap> m_heap;
	DescriptorHeapType m_type{ DescriptorHeapType::Resource };
	D3D12_DESCRIPTOR_HEAP_TYPE m_d3d12Type{ D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV };
	uint32_t m_numDescriptors{ 0 };
	uint32_t m_increment{ 0 };
	D3D12_CPU_DESCRIPTOR_HANDLE m_firstCpuHandle{};
	D3D12_GPU_DESCRIPTOR_HANDLE m_firstGpuHandle{};
};

} // namespace Luna::DX12