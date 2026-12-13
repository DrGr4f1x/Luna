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

#include "DescriptorHeap.h"

#include "ColorBuffer.h"
#include "DepthBuffer.h"
#include "GpuBuffer.h"
#include "RootSignature.h"
#include "Sampler.h"
#include "Texture.h"

using namespace std;


namespace Luna
{

namespace
{

template<class... Ts>
struct Overloaded : Ts... { using Ts::operator()...; };
template<class... Ts>
Overloaded(Ts...) -> Overloaded<Ts...>;

} // anonymous namespace


void IDescriptorHeap::SetSRV(uint32_t index, const IColorBuffer* colorBuffer)
{
	assert(colorBuffer != nullptr);
	assert(GetType() == DescriptorHeapType::Resource);
	WriteDescriptor(index, colorBuffer->GetSrvDescriptor());
}


void IDescriptorHeap::SetSRV(uint32_t index, const IDepthBuffer* depthBuffer, bool depthSrv)
{
	assert(depthBuffer != nullptr);
	assert(GetType() == DescriptorHeapType::Resource);
	WriteDescriptor(index, depthBuffer->GetSrvDescriptor(depthSrv));
}


void IDescriptorHeap::SetSRV(uint32_t index, const IGpuBuffer* gpuBuffer)
{
	assert(gpuBuffer != nullptr);
	assert(GetType() == DescriptorHeapType::Resource);
	WriteDescriptor(index, gpuBuffer->GetSrvDescriptor());
}


void IDescriptorHeap::SetSRV(uint32_t index, const ITexture* texture)
{
	assert(texture != nullptr);
	assert(GetType() == DescriptorHeapType::Resource);
	WriteDescriptor(index, texture->GetDescriptor());
}


void IDescriptorHeap::SetSRV(uint32_t index, const TexturePtr& texture)
{
	SetSRV(index, texture.Get());
}


void IDescriptorHeap::SetUAV(uint32_t index, const IColorBuffer* colorBuffer, uint32_t uavIndex)
{
	assert(colorBuffer != nullptr);
	assert(GetType() == DescriptorHeapType::Resource);
	WriteDescriptor(index, colorBuffer->GetUavDescriptor(uavIndex));
}


void IDescriptorHeap::SetUAV(uint32_t index, const IGpuBuffer* gpuBuffer)
{
	assert(gpuBuffer != nullptr);
	assert(GetType() == DescriptorHeapType::Resource);
	WriteDescriptor(index, gpuBuffer->GetUavDescriptor());
}


void IDescriptorHeap::SetCBV(uint32_t index, const IGpuBuffer* gpuBuffer)
{
	assert(gpuBuffer != nullptr);
	assert(GetType() == DescriptorHeapType::Resource);
	WriteDescriptor(index, gpuBuffer->GetCbvDescriptor());
}


void IDescriptorHeap::SetSampler(uint32_t index, const ISampler* sampler)
{
	assert(sampler != nullptr);
	assert(GetType() == DescriptorHeapType::Sampler);
	WriteDescriptor(index, sampler->GetDescriptor());
}


void IDescriptorHeap::SetSRVs(uint32_t startIndex, initializer_list<SrvProvider> srvs)
{
	uint32_t index = startIndex;
	for (const auto& srv : srvs)
	{
		visit(Overloaded{
			[this, index](const ColorBufferPtr& colorBuffer) { SetSRV(index, colorBuffer.get()); },
			[this, index](const DepthBufferPtr& depthBuffer) { SetSRV(index, depthBuffer.get(), true); },
			[this, index](const StencilSrv& stencilSrv) { SetSRV(index, stencilSrv.depthBuffer.get(), false); },
			[this, index](const GpuBufferPtr& gpuBuffer) { SetSRV(index, gpuBuffer.get()); },
			[this, index](const TexturePtr& texture) { SetSRV(index, texture.Get()); }
			}, srv);
		++index;
	}
}


void IDescriptorHeap::SetSRVs(uint32_t startIndex, span<const TexturePtr> textures)
{
	uint32_t index = startIndex;
	for (const auto& texture : textures)
	{
		SetSRV(index++, texture.Get());
	}
}


void IDescriptorHeap::SetSRVs(uint32_t startIndex, span<const GpuBufferPtr> gpuBuffers)
{
	uint32_t index = startIndex;
	for (const auto& gpuBuffer : gpuBuffers)
	{
		SetSRV(index++, gpuBuffer.get());
	}
}


void IDescriptorHeap::SetUAVs(uint32_t startIndex, initializer_list<UavProvider> uavs)
{
	uint32_t index = startIndex;
	for (const auto& uav : uavs)
	{
		visit(Overloaded{
			[this, index](const ColorBufferPtr& colorBuffer) { SetUAV(index, colorBuffer.get()); },
			[this, index](const GpuBufferPtr& gpuBuffer) { SetUAV(index, gpuBuffer.get()); }
			}, uav);
		++index;
	}
}


void IDescriptorHeap::SetCBVs(uint32_t startIndex, initializer_list<GpuBufferPtr> gpuBuffers)
{
	uint32_t index = startIndex;
	for (const auto& gpuBuffer : gpuBuffers)
	{
		SetCBV(index++, gpuBuffer.get());
	}
}


void IDescriptorHeap::SetSamplers(uint32_t startIndex, initializer_list<SamplerPtr> samplers)
{
	uint32_t index = startIndex;
	for (const auto& sampler : samplers)
	{
		SetSampler(index++, sampler.get());
	}
}


uint32_t IDescriptorPile::Allocate()
{
	return AllocateIndices(1);
}


void IDescriptorPile::AllocateRange(uint32_t numDescriptors, uint32_t& start, uint32_t& end)
{
	assert(numDescriptors > 0);

	start = AllocateIndices(numDescriptors);
	end = start + numDescriptors;
}


void IDescriptorHeap::SetTable(uint32_t startIndex, const IRootSignature* rootSignature, uint32_t rootIndex, initializer_list<TableResource> resources)
{
	assert(rootSignature != nullptr);

	const RootParameter& rootParameter = rootSignature->GetRootParameter(rootIndex);
	assert_msg(rootParameter.parameterType == RootParameterType::Table, "SetTable: root parameter %u is not a descriptor table", rootIndex);

	uint32_t index = startIndex;
	auto descIt = rootParameter.cbegin();

	for (const auto& resource : resources)
	{
		assert_msg(descIt != rootParameter.cend(), "SetTable: more resources than the table has descriptors");
		if (descIt == rootParameter.cend())
		{
			break;
		}

		switch (GetDescriptorRegisterType((*descIt).type))
		{
		case DescriptorRegisterType::SRV:
			visit(Overloaded{
				[this, index](const ColorBufferPtr& colorBuffer) { SetSRV(index, colorBuffer.get()); },
				[this, index](const DepthBufferPtr& depthBuffer) { SetSRV(index, depthBuffer.get(), true); },
				[this, index](const StencilSrv& stencilSrv) { SetSRV(index, stencilSrv.depthBuffer.get(), false); },
				[this, index](const GpuBufferPtr& gpuBuffer) { SetSRV(index, gpuBuffer.get()); },
				[this, index](const TexturePtr& texture) { SetSRV(index, texture.Get()); },
				[](const SamplerPtr&) { assert_msg(false, "SetTable: a sampler can't go in an SRV range"); }
				}, resource);
			break;

		case DescriptorRegisterType::UAV:
			visit(Overloaded{
				[this, index](const ColorBufferPtr& colorBuffer) { SetUAV(index, colorBuffer.get()); },
				[this, index](const GpuBufferPtr& gpuBuffer) { SetUAV(index, gpuBuffer.get()); },
				[](const auto&) { assert_msg(false, "SetTable: only color buffers and GPU buffers can go in a UAV range"); }
				}, resource);
			break;

		case DescriptorRegisterType::CBV:
			visit(Overloaded{
				[this, index](const GpuBufferPtr& gpuBuffer) { SetCBV(index, gpuBuffer.get()); },
				[](const auto&) { assert_msg(false, "SetTable: only GPU buffers can go in a CBV range"); }
				}, resource);
			break;

		case DescriptorRegisterType::Sampler:
			visit(Overloaded{
				[this, index](const SamplerPtr& sampler) { SetSampler(index, sampler.get()); },
				[](const auto&) { assert_msg(false, "SetTable: only samplers can go in a sampler range"); }
				}, resource);
			break;

		default:
			assert(false);
			break;
		}

		++index;
		++descIt;
	}
}


uint32_t IDescriptorPile::AllocateTable(const IRootSignature* rootSignature, uint32_t rootIndex, uint32_t numVariableDescriptors)
{
	assert(rootSignature != nullptr);

	const RootParameter& rootParameter = rootSignature->GetRootParameter(rootIndex);
	assert_msg(rootParameter.parameterType == RootParameterType::Table, "AllocateTable: root parameter %u is not a descriptor table", rootIndex);
	assert_msg(rootParameter.IsSamplerTable() == (GetType() == DescriptorHeapType::Sampler), "AllocateTable: table type does not match the heap type");

	uint32_t numDescriptors = rootParameter.GetNumDescriptors();
	if (numVariableDescriptors > 0)
	{
		const auto& lastRange = rootParameter.table.back();
		assert_msg(HasFlag(lastRange.flags, DescriptorRangeFlags::VariableSizedArray), "AllocateTable: the table's last range is not a variable-sized array");
		numDescriptors = numDescriptors - lastRange.numDescriptors + numVariableDescriptors;
	}

	const uint32_t footprint = GetTableFootprint(rootSignature, rootIndex, numDescriptors);
	assert(footprint >= numDescriptors);

	const uint32_t start = AllocateIndices(footprint);
	OnTableAllocated(start, numDescriptors, footprint, rootSignature, rootIndex);

	return start;
}


void IDescriptorPile::SetReserve(uint32_t reserve)
{
	assert_msg(reserve < Count(), "Reserved descriptor range is too large");
	m_top = reserve;
}


uint32_t IDescriptorPile::AllocateIndices(uint32_t count)
{
	lock_guard lock(m_mutex);

	assert_msg(m_top + count <= Count(), "DescriptorPile is full (%u descriptors)", Count());

	const uint32_t start = m_top;
	m_top += count;
	return start;
}

} // namespace Luna