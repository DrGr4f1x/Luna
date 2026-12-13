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

#include "DescriptorHeap12.h"

#include "Descriptor12.h"


namespace Luna::DX12
{

void DescriptorHeap::WriteDescriptor(uint32_t index, const IDescriptor* descriptor)
{
	assert(descriptor != nullptr);

	const Descriptor* descriptor12 = (const Descriptor*)descriptor;
	const D3D12_CPU_DESCRIPTOR_HANDLE srcHandle = descriptor12->GetHandleCPU();
	assert(srcHandle.ptr != D3D12_GPU_VIRTUAL_ADDRESS_UNKNOWN);

	m_d3d12Device->CopyDescriptorsSimple(1, GetCpuHandle(index), srcHandle, m_d3d12Type);
}

} // namespace Luna::DX12