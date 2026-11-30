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

#include "CommandContext12.h"

#include "Graphics\ResourceSet.h"

#include "ColorBuffer12.h"
#include "DepthBuffer12.h"
#include "DescriptorHeap12.h"
#include "DescriptorSet12.h"
#include "DeviceManager12.h"
#include "DirectXCommon.h"
#include "GpuBuffer12.h"
#include "QueryHeap12.h"
#include "Queue12.h"
#include "RootSignature12.h"
#include "PipelineState12.h"
#include "Sampler12.h"
#include "Texture12.h"

#include "RayTracing\RayTracingGeometry12.h"
#include "RayTracing\RayTracingPipeline12.h"


#if ENABLE_D3D12_DEBUG_MARKERS
#include <pix3.h>
#endif

using namespace std;


namespace Luna::DX12
{

static bool IsValidComputeResourceState(ResourceState state)
{
	switch (state)
	{
	case ResourceState::NonPixelShaderResource:
	case ResourceState::UnorderedAccess:
	case ResourceState::CopyDest:
	case ResourceState::CopySource:
		return true;

	default:
		return false;
	}
}


inline D3D12_SUBRESOURCE_DATA TextureSubResourceDataToDX12(const TextureSubresourceData& data)
{
	D3D12_SUBRESOURCE_DATA subResourceData{
		.pData			= data.data,
		.RowPitch		= (LONG_PTR)data.rowPitch,
		.SlicePitch		= (LONG_PTR)data.slicePitch
	};

	return subResourceData;
}


CommandContext12::CommandContext12(CommandListType type)
	: m_commandListType{ type }
	, m_dynamicViewDescriptorHeap{ *this, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV }
	, m_dynamicSamplerDescriptorHeap{ *this, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER }
	, m_cpuLinearAllocator{ kCpuWritable }
{
	ZeroMemory(m_currentDescriptorHeaps, sizeof(m_currentDescriptorHeaps));
}


CommandContext12::~CommandContext12()
{
	auto ReleaseCommandList = [this](IUnknown* commandList)
		{
			if (commandList != nullptr)
			{
				commandList->Release();
			}
		};

	ReleaseCommandList(m_commandList);
	ReleaseCommandList(m_commandList1);
	ReleaseCommandList(m_commandList2);
	ReleaseCommandList(m_commandList3);
	ReleaseCommandList(m_commandList4);
	ReleaseCommandList(m_commandList5);
	ReleaseCommandList(m_commandList6);
	ReleaseCommandList(m_commandList7);
	ReleaseCommandList(m_commandList8);
	ReleaseCommandList(m_commandList9);
	ReleaseCommandList(m_commandList10);
}


void CommandContext12::BeginEvent(const char* label)
{
#if ENABLE_D3D12_DEBUG_MARKERS
	::PIXBeginEvent(m_commandList, 0, label);
#endif
}


void CommandContext12::EndEvent()
{
#if ENABLE_D3D12_DEBUG_MARKERS
	::PIXEndEvent(m_commandList);
#endif
}


void CommandContext12::SetMarker(const char* label)
{
#if ENABLE_D3D12_DEBUG_MARKERS
	::PIXSetMarker(m_commandList, 0, label);
#endif
}


void CommandContext12::Reset()
{
	// We only call Reset() on previously freed contexts.  The command list persists, but we must
	// request a new allocator.
	assert(m_commandList != nullptr && m_currentAllocator == nullptr);

	IQueue* queue = GetD3D12DeviceManager()->GetQueue(m_commandListType);
	Queue* queue12 = (Queue*)queue;

	m_currentAllocator = queue12->RequestAllocator();
	m_commandList->Reset(m_currentAllocator, nullptr);

	m_graphicsRootSignature = nullptr;
	m_computeRootSignature = nullptr;

	m_graphicsRootSignatureDX12 = nullptr;
	m_computeRootSignatureDX12 = nullptr;
	m_graphicsPipelineState = nullptr;
	m_computePipelineState = nullptr;
	m_primitiveTopology = D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
	m_numBarriersToFlush = 0;

	BindDescriptorHeaps();
	ResetRenderTargets();
}


void CommandContext12::Initialize()
{
	GetD3D12DeviceManager()->CreateNewCommandList(
		m_commandListType, 
		&m_commandList, 
		&m_currentAllocator,
		&m_drawIndirectSignature,
		&m_drawIndexedIndirectSignature,
		&m_dispatchIndirectSignature);

	m_commandList->QueryInterface(IID_PPV_ARGS(&m_commandList1));
	m_commandList->QueryInterface(IID_PPV_ARGS(&m_commandList2));
	m_commandList->QueryInterface(IID_PPV_ARGS(&m_commandList3));
	m_commandList->QueryInterface(IID_PPV_ARGS(&m_commandList4));
	m_commandList->QueryInterface(IID_PPV_ARGS(&m_commandList5));
	m_commandList->QueryInterface(IID_PPV_ARGS(&m_commandList6));
	m_commandList->QueryInterface(IID_PPV_ARGS(&m_commandList7));
	m_commandList->QueryInterface(IID_PPV_ARGS(&m_commandList8));
	m_commandList->QueryInterface(IID_PPV_ARGS(&m_commandList9));
	m_commandList->QueryInterface(IID_PPV_ARGS(&m_commandList10));
}


uint64_t CommandContext12::Flush(bool bWaitForCompletion)
{
	assert(m_commandListType == CommandListType::Graphics || m_commandListType == CommandListType::Compute);

	FlushResourceBarriers();

	if (m_bHasPendingDebugEvent)
	{
		EndEvent();
		m_bHasPendingDebugEvent = false;
	}

	auto deviceManager = GetD3D12DeviceManager();

	IQueue* cmdQueue = deviceManager->GetQueue(m_commandListType);
	Queue* cmdQueue12 = (Queue*)cmdQueue;

	uint64_t fenceValue = cmdQueue12->ExecuteCommandList(m_commandList);

	if (bWaitForCompletion)
	{
		cmdQueue->WaitForFence(fenceValue);
	}

	m_commandList->Reset(m_currentAllocator, nullptr);

	if (m_graphicsRootSignatureDX12)
	{
		m_commandList->SetGraphicsRootSignature(m_graphicsRootSignatureDX12);
	}
	if (m_computeRootSignatureDX12)
	{
		m_commandList->SetComputeRootSignature(m_computeRootSignatureDX12);
	}
	if (m_commandListType == CommandListType::Graphics)
	{
		if (m_graphicsPipelineState)
		{
			m_commandList->SetPipelineState(m_graphicsPipelineState);
		}
	}
	else
	{ 
		if (m_computePipelineState)
		{
			m_commandList->SetPipelineState(m_computePipelineState);
		}
	}

	return fenceValue;
}


uint64_t CommandContext12::Finish(bool bWaitForCompletion)
{
	assert(m_commandListType == CommandListType::Graphics || m_commandListType == CommandListType::Compute);

	FlushResourceBarriers();

	// TODO
#if 0
	if (m_ID.length() > 0)
	{
		EngineProfiling::EndBlock(this);
	}
#endif

	assert(m_currentAllocator != nullptr);

	if (m_bHasPendingDebugEvent)
	{
		EndEvent();
		m_bHasPendingDebugEvent = false;
	}

	auto deviceManager = GetD3D12DeviceManager();

	IQueue* cmdQueue = deviceManager->GetQueue(m_commandListType);
	Queue* cmdQueue12 = (Queue*)cmdQueue;

	uint64_t fenceValue = cmdQueue12->ExecuteCommandList(m_commandList);
	cmdQueue12->DiscardAllocator(fenceValue, m_currentAllocator);
	m_currentAllocator = nullptr;

	m_dynamicViewDescriptorHeap.CleanupUsedHeaps(fenceValue);
	m_dynamicSamplerDescriptorHeap.CleanupUsedHeaps(fenceValue);
	m_cpuLinearAllocator.CleanupUsedPages(fenceValue);

	if (bWaitForCompletion)
	{
		deviceManager->WaitForFence(fenceValue);
	}

	return fenceValue;
}


void CommandContext12::CopyColorBuffer(IColorBuffer* dest, IColorBuffer* src)
{
	TransitionResource(dest, ResourceState::CopyDest, false);
	TransitionResource(src, ResourceState::CopySource, false);
	FlushResourceBarriers();

	ColorBuffer* dest12 = (ColorBuffer*)dest;
	ColorBuffer* src12 = (ColorBuffer*)src;

	m_commandList->CopyResource(dest12->GetResource(), src12->GetResource());
}


void CommandContext12::TransitionResource(IColorBuffer* colorBuffer, ResourceState newState, bool bFlushImmediate)
{
	ColorBuffer* colorBuffer12 = (ColorBuffer*)colorBuffer;
	assert(colorBuffer12 != nullptr);

	ResourceState oldState = colorBuffer->GetUsageState();

	if (m_commandListType == CommandListType::Compute)
	{
		assert(IsValidComputeResourceState(oldState));
		assert(IsValidComputeResourceState(newState));
	}

	ID3D12Resource* resource = colorBuffer12->GetResource();

	TransitionResource_Internal(resource, ResourceStateToDX12(oldState), ResourceStateToDX12(newState), bFlushImmediate);

	colorBuffer->SetUsageState(newState);
}


void CommandContext12::TransitionResource(IDepthBuffer* depthBuffer, ResourceState newState, bool bFlushImmediate)
{
	DepthBuffer* depthBuffer12 = (DepthBuffer*)depthBuffer;
	assert(depthBuffer12 != nullptr);

	ResourceState oldState = depthBuffer->GetUsageState();

	// TODO: Separate TransitionResource functions for graphics and compute?
	if (m_commandListType == CommandListType::Compute)
	{
		assert(IsValidComputeResourceState(oldState));
		assert(IsValidComputeResourceState(newState));
	}

	ID3D12Resource* resource = depthBuffer12->GetResource();

	TransitionResource_Internal(resource, ResourceStateToDX12(oldState), ResourceStateToDX12(newState), bFlushImmediate);

	depthBuffer->SetUsageState(newState);
}


void CommandContext12::TransitionResource(IGpuBuffer* gpuBuffer, ResourceState newState, bool bFlushImmediate)
{
	GpuBuffer* gpuBuffer12 = (GpuBuffer*)gpuBuffer;

	ResourceState oldState = gpuBuffer->GetUsageState();

	// TODO: Separate TransitionResource functions for graphics and compute?
	if (m_commandListType == CommandListType::Compute)
	{
		assert(IsValidComputeResourceState(oldState));
		assert(IsValidComputeResourceState(newState));
	}

	ID3D12Resource* resource = gpuBuffer12->GetResource();

	TransitionResource_Internal(resource, ResourceStateToDX12(oldState), ResourceStateToDX12(newState), bFlushImmediate);

	gpuBuffer->SetUsageState(newState);
}


void CommandContext12::TransitionResource(ITexture* texture, ResourceState newState, bool bFlushImmediate)
{
	Texture* texture12 = (Texture*)texture;

	ResourceState oldState = texture->GetUsageState();

	// TODO: Separate TransitionResource functions for graphics and compute?
	if (m_commandListType == CommandListType::Compute)
	{
		assert(IsValidComputeResourceState(oldState));
		assert(IsValidComputeResourceState(newState));
	}

	ID3D12Resource* resource = texture12->GetResource();

	TransitionResource_Internal(resource, ResourceStateToDX12(oldState), ResourceStateToDX12(newState), bFlushImmediate);

	texture->SetUsageState(newState);
}


void CommandContext12::InsertUAVBarrier(const IColorBuffer* colorBuffer, bool bFlushImmediate)
{
	const ColorBuffer* colorBuffer12 = (const ColorBuffer*)colorBuffer;
	assert(colorBuffer12 != nullptr);

	InsertUAVBarrier_Internal(colorBuffer12->GetResource(), bFlushImmediate);
}


void CommandContext12::InsertUAVBarrier(const IGpuBuffer* gpuBuffer, bool bFlushImmediate)
{
	const GpuBuffer* gpuBuffer12 = (const GpuBuffer*)gpuBuffer;
	assert(gpuBuffer12 != nullptr);

	InsertUAVBarrier_Internal(gpuBuffer12->GetResource(), bFlushImmediate);
}


void CommandContext12::FlushResourceBarriers()
{
	if (m_numBarriersToFlush > 0)
	{
		m_commandList->ResourceBarrier(m_numBarriersToFlush, m_resourceBarrierBuffer);
		m_numBarriersToFlush = 0;
	}
}


DynAlloc CommandContext12::ReserveUploadMemory(size_t sizeInBytes)
{
	return m_cpuLinearAllocator.Allocate(sizeInBytes);
}


void CommandContext12::ClearUAV(IGpuBuffer* gpuBuffer)
{
	FlushResourceBarriers();

	// After binding a UAV, we can get a GPU handle that is required to clear it as a UAV (because it essentially runs
	// a shader to set all of the values).
	Descriptor* uavDescriptor = (Descriptor*)gpuBuffer->GetUavDescriptor();

	D3D12_GPU_DESCRIPTOR_HANDLE GpuVisibleHandle = m_dynamicViewDescriptorHeap.UploadDirect(uavDescriptor->GetHandleCPU());
	const UINT clearColor[4] = {};
	m_commandList->ClearUnorderedAccessViewUint(GpuVisibleHandle, uavDescriptor->GetHandleCPU(), ((GpuBuffer*)gpuBuffer)->GetResource(), clearColor, 0, nullptr);
}


void CommandContext12::ClearColor(IColorBuffer* colorBuffer)
{
	FlushResourceBarriers();

	m_commandList->ClearRenderTargetView(((const Descriptor*)colorBuffer->GetRtvDescriptor())->GetHandleCPU(), colorBuffer->GetClearColor().GetPtr(), 0, nullptr);
}


void CommandContext12::ClearColor(IColorBuffer* colorBuffer, Color clearColor)
{
	FlushResourceBarriers();

	m_commandList->ClearRenderTargetView(((const Descriptor*)colorBuffer->GetRtvDescriptor())->GetHandleCPU(), clearColor.GetPtr(), 0, nullptr);
}


void CommandContext12::ClearDepth(IDepthBuffer* depthBuffer)
{
	FlushResourceBarriers();

	m_commandList->ClearDepthStencilView(((const Descriptor*)depthBuffer->GetDsvDescriptor(DepthStencilAspect::ReadWrite))->GetHandleCPU(), D3D12_CLEAR_FLAG_DEPTH, depthBuffer->GetClearDepth(), depthBuffer->GetClearStencil(), 0, nullptr);
}


void CommandContext12::ClearStencil(IDepthBuffer* depthBuffer)
{
	FlushResourceBarriers();

	m_commandList->ClearDepthStencilView(((const Descriptor*)depthBuffer->GetDsvDescriptor(DepthStencilAspect::ReadWrite))->GetHandleCPU(), D3D12_CLEAR_FLAG_STENCIL, depthBuffer->GetClearDepth(), depthBuffer->GetClearStencil(), 0, nullptr);
}


void CommandContext12::ClearDepthAndStencil(IDepthBuffer* depthBuffer)
{
	FlushResourceBarriers();

	m_commandList->ClearDepthStencilView(((const Descriptor*)depthBuffer->GetDsvDescriptor(DepthStencilAspect::ReadWrite))->GetHandleCPU(), D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, depthBuffer->GetClearDepth(), depthBuffer->GetClearStencil(), 0, nullptr);
}


void CommandContext12::BeginRendering(uint32_t width, uint32_t height)
{
	assert(!m_isRendering);
	ResetRenderTargets();

	BindRenderTargets();

	m_isRendering = true;
}


void CommandContext12::BeginRendering(const IColorBuffer* colorBuffer)
{
	assert(!m_isRendering);
	ResetRenderTargets();

	m_rtvs[0] = ((const Descriptor*)colorBuffer->GetRtvDescriptor())->GetHandleCPU();
	m_rtvFormats[0] = FormatToDxgi(colorBuffer->GetFormat()).rtvFormat;
	m_numRtvs = 1;

	BindRenderTargets();

	m_isRendering = true;
}


void CommandContext12::BeginRendering(const IColorBuffer* colorBuffer, const IDepthBuffer* depthBuffer, DepthStencilAspect depthStencilAspect)
{
	assert(!m_isRendering);
	ResetRenderTargets();

	m_rtvs[0] = ((const Descriptor*)colorBuffer->GetRtvDescriptor())->GetHandleCPU();
	m_rtvFormats[0] = FormatToDxgi(colorBuffer->GetFormat()).rtvFormat;
	m_numRtvs = 1;

	m_dsv = ((const Descriptor*)depthBuffer->GetDsvDescriptor(depthStencilAspect))->GetHandleCPU();
	m_dsvFormat = FormatToDxgi(depthBuffer->GetFormat()).rtvFormat;
	m_hasDsv = true;

	BindRenderTargets();

	m_isRendering = true;
}


void CommandContext12::BeginRendering(const IDepthBuffer* depthBuffer, DepthStencilAspect depthStencilAspect)
{
	assert(!m_isRendering);
	ResetRenderTargets();

	m_dsv = ((const Descriptor*)depthBuffer->GetDsvDescriptor(depthStencilAspect))->GetHandleCPU();
	m_dsvFormat = FormatToDxgi(depthBuffer->GetFormat()).rtvFormat;
	m_hasDsv = true;

	BindRenderTargets();

	m_isRendering = true;
}


void CommandContext12::BeginRendering(std::span<const IColorBuffer*> colorBuffers)
{
	assert(!m_isRendering);
	assert(colorBuffers.size() <= 8);

	ResetRenderTargets();

	uint32_t i = 0;
	for (const auto& colorBuffer : colorBuffers)
	{
		m_rtvs[i] = ((const Descriptor*)colorBuffer->GetRtvDescriptor())->GetHandleCPU();
		m_rtvFormats[i] = FormatToDxgi(colorBuffer->GetFormat()).rtvFormat;
		++i;
	}
	m_numRtvs = (uint32_t)colorBuffers.size();

	BindRenderTargets();

	m_isRendering = true;
}


void CommandContext12::BeginRendering(std::span<const IColorBuffer*> colorBuffers, const IDepthBuffer* depthBuffer, DepthStencilAspect depthStencilAspect)
{
	assert(!m_isRendering);
	assert(colorBuffers.size() <= 8);

	ResetRenderTargets();

	uint32_t i = 0;
	for (const auto& colorBuffer : colorBuffers)
	{
		m_rtvs[i] = ((const Descriptor*)colorBuffer->GetRtvDescriptor())->GetHandleCPU();
		m_rtvFormats[i] = FormatToDxgi(colorBuffer->GetFormat()).rtvFormat;
		++i;
	}
	m_numRtvs = (uint32_t)colorBuffers.size();

	const DepthBuffer* depthBuffer12 = (const DepthBuffer*)depthBuffer;
	assert(depthBuffer12 != nullptr);

	m_dsv = ((const Descriptor*)depthBuffer->GetDsvDescriptor(depthStencilAspect))->GetHandleCPU();
	m_dsvFormat = FormatToDxgi(depthBuffer->GetFormat()).rtvFormat;
	m_hasDsv = true;

	BindRenderTargets();

	m_isRendering = true;
}


void CommandContext12::EndRendering()
{
	assert(m_isRendering);
	m_isRendering = false;
}


void CommandContext12::BeginQuery(const IQueryHeap* queryHeap, uint32_t heapIndex)
{
	const QueryHeap* queryHeap12 = (const QueryHeap*)queryHeap;
	assert(queryHeap12 != nullptr);

	m_commandList->BeginQuery(queryHeap12->GetQueryHeap(), queryHeap12->GetQueryType(), heapIndex);
}


void CommandContext12::EndQuery(const IQueryHeap* queryHeap, uint32_t heapIndex)
{
	const QueryHeap* queryHeap12 = (const QueryHeap*)queryHeap;
	assert(queryHeap12 != nullptr);

	m_commandList->EndQuery(queryHeap12->GetQueryHeap(), queryHeap12->GetQueryType(), heapIndex);
}


void CommandContext12::ResolveQueries(const IQueryHeap* queryHeap, uint32_t startIndex, uint32_t numQueries, const IGpuBuffer* destBuffer, uint64_t destBufferOffset)
{
	const QueryHeap* queryHeap12 = (const QueryHeap*)queryHeap;
	assert(queryHeap12 != nullptr);

	const GpuBuffer* destBuffer12 = (const GpuBuffer*)destBuffer;
	assert(destBuffer12 != nullptr);

	m_commandList->ResolveQueryData(
		queryHeap12->GetQueryHeap(),
		queryHeap12->GetQueryType(),
		startIndex,
		numQueries,
		destBuffer12->GetResource(),
		destBufferOffset);
}


void CommandContext12::SetRootSignature(CommandListType type, const IRootSignature* rootSignature)
{
	assert(type == CommandListType::Graphics || type == CommandListType::Compute);

	const RootSignature* rootSignature12 = (const RootSignature*)rootSignature;
	assert(rootSignature12 != nullptr);

	ID3D12RootSignature* d3d12RootSignature = rootSignature12->GetRootSignature();

	if (type == CommandListType::Graphics)
	{
		m_computeRootSignature = nullptr;
		m_computeRootSignatureDX12 = nullptr;
		if (m_graphicsRootSignatureDX12 == d3d12RootSignature)
		{
			return;
		}

		m_graphicsRootSignature = rootSignature12;

		m_commandList->SetGraphicsRootSignature(d3d12RootSignature);
		m_graphicsRootSignatureDX12 = d3d12RootSignature;
		m_dynamicViewDescriptorHeap.ParseGraphicsRootSignature(*rootSignature12);
		m_dynamicSamplerDescriptorHeap.ParseGraphicsRootSignature(*rootSignature12);
	}
	else
	{
		m_graphicsRootSignature = nullptr;
		m_graphicsRootSignatureDX12 = nullptr;
		if (m_computeRootSignatureDX12 == d3d12RootSignature)
		{
			return;
		}

		m_computeRootSignature = rootSignature12;

		m_commandList->SetComputeRootSignature(d3d12RootSignature);
		m_computeRootSignatureDX12 = d3d12RootSignature;
		m_dynamicViewDescriptorHeap.ParseComputeRootSignature(*rootSignature12);
		m_dynamicSamplerDescriptorHeap.ParseComputeRootSignature(*rootSignature12);
	}
}


void CommandContext12::SetGraphicsPipeline(const IGraphicsPipeline* graphicsPipeline)
{
	const GraphicsPipeline* graphicsPipeline12 = (const GraphicsPipeline*)graphicsPipeline;
	assert(graphicsPipeline12 != nullptr);

	m_computePipelineState = nullptr;

	ID3D12PipelineState* graphicsPSO = graphicsPipeline12->GetPipelineState();

	if (m_graphicsPipelineState != graphicsPSO)
	{
		m_commandList->SetPipelineState(graphicsPSO);
		m_graphicsPipelineState = graphicsPSO;
	}

	SetPrimitiveTopology(graphicsPipeline->GetPrimitiveTopology());
}


void CommandContext12::SetComputePipeline(const IComputePipeline* computePipeline)
{
	const ComputePipeline* computePipeline12 = (const ComputePipeline*)computePipeline;
	assert(computePipeline12 != nullptr);

	m_graphicsPipelineState = nullptr;

	ID3D12PipelineState* computePSO = computePipeline12->GetPipelineState();

	if (m_computePipelineState != computePSO)
	{
		m_commandList->SetPipelineState(computePSO);
		m_computePipelineState = computePSO;
	}
}


void CommandContext12::SetMeshletPipeline(const IMeshletPipeline* meshletPipeline)
{
	const MeshletPipeline* meshletPipeline12 = (const MeshletPipeline*)meshletPipeline;
	assert(meshletPipeline12 != nullptr);

	m_computePipelineState = nullptr;

	ID3D12PipelineState* meshletPSO = meshletPipeline12->GetPipelineState();

	if (m_graphicsPipelineState != meshletPSO)
	{
		m_commandList->SetPipelineState(meshletPSO);
		m_graphicsPipelineState = meshletPSO;
	}
	m_commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_UNDEFINED);
}


void CommandContext12::SetRayTracingPipeline(const IRayTracingPipeline* rayTracingPipeline)
{
	RayTracingPipeline* rayTracingPipeline12 = (RayTracingPipeline*)rayTracingPipeline;

	m_commandList4->SetPipelineState1(rayTracingPipeline12->GetStateObject());
}


void CommandContext12::SetViewport(float x, float y, float w, float h, float minDepth, float maxDepth)
{ 
	D3D12_VIEWPORT viewport{
		.TopLeftX	= x,
		.TopLeftY	= y,
		.Width		= w,
		.Height		= h,
		.MinDepth	= minDepth,
		.MaxDepth	= maxDepth
	};

	m_commandList->RSSetViewports(1, &viewport);
}


void CommandContext12::SetScissor(uint32_t left, uint32_t top, uint32_t right, uint32_t bottom)
{
	auto rect = CD3DX12_RECT(left, top, right, bottom);

	assert(rect.left < rect.right && rect.top < rect.bottom);

	m_commandList->RSSetScissorRects(1, &rect);
}


void CommandContext12::SetStencilRef(uint32_t stencilRef)
{
	m_commandList->OMSetStencilRef(stencilRef);
}


void CommandContext12::SetBlendFactor(Color blendFactor)
{
	m_commandList->OMSetBlendFactor(blendFactor.GetPtr());
}


void CommandContext12::SetPrimitiveTopology(PrimitiveTopology topology)
{
	const auto newTopology = PrimitiveTopologyToDX12(topology);
	if (m_primitiveTopology != newTopology)
	{
		m_commandList->IASetPrimitiveTopology(newTopology);
		m_primitiveTopology = newTopology;
	}
}


void CommandContext12::SetDepthBias(float depthBiasConstantFactor, float depthBiasClamp, float depthBiasSlopeFactor)
{
	if (m_commandList9)
	{
		m_commandList9->RSSetDepthBias(depthBiasConstantFactor, depthBiasClamp, depthBiasSlopeFactor);
	}
}


void CommandContext12::SetShadingRate(ShadingRate shadingRate, const ShadingRateCombiner shadingRateCombiners[2])
{
	if (m_commandList5)
	{
		D3D12_SHADING_RATE_COMBINER shadingRateCombiners12[2];
		shadingRateCombiners12[0] = ShadingRateCombinerToDX12(shadingRateCombiners[0]);
		shadingRateCombiners12[1] = ShadingRateCombinerToDX12(shadingRateCombiners[1]);
		m_commandList5->RSSetShadingRate(ShadingRateToDX12(shadingRate), shadingRateCombiners12);
	}
}


void CommandContext12::BindDescriptorHeap(IDescriptorHeap* descriptorHeap)
{
	DescriptorHeap* descriptorHeap12 = (DescriptorHeap*)descriptorHeap;

	D3D12_DESCRIPTOR_HEAP_TYPE heapTypes[] = {
		D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
		D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER
	};

	ID3D12DescriptorHeap* heaps[] = {
		descriptorHeap12->GetHeap(DescriptorHeapType::Resource),
		descriptorHeap12->GetHeap(DescriptorHeapType::Sampler)
	};
	SetDescriptorHeaps(2, heapTypes, heaps);
}


void CommandContext12::SetConstantArray(CommandListType type, uint32_t rootIndex, uint32_t numConstants, const void* constants, uint32_t offset)
{
	assert(type == CommandListType::Graphics || type == CommandListType::Compute);
	if (type == CommandListType::Graphics)
	{
		m_commandList->SetGraphicsRoot32BitConstants(rootIndex, numConstants, constants, offset);
	}
	else
	{
		m_commandList->SetComputeRoot32BitConstants(rootIndex, numConstants, constants, offset);
	}
}


void CommandContext12::SetConstant(CommandListType type, uint32_t rootIndex, uint32_t offset, DWParam val)
{
	assert(type == CommandListType::Graphics || type == CommandListType::Compute);
	if (type == CommandListType::Graphics)
	{
		m_commandList->SetGraphicsRoot32BitConstant(rootIndex, val.u_value, offset);
	}
	else
	{
		m_commandList->SetComputeRoot32BitConstant(rootIndex, val.u_value, offset);
	}
}


void CommandContext12::SetConstants(CommandListType type, uint32_t rootIndex, DWParam x)
{
	assert(type == CommandListType::Graphics || type == CommandListType::Compute);
	if (type == CommandListType::Graphics)
	{
		m_commandList->SetGraphicsRoot32BitConstant(rootIndex, x.u_value, 0);
	}
	else
	{
		m_commandList->SetComputeRoot32BitConstant(rootIndex, x.u_value, 0);
	}
}


void CommandContext12::SetConstants(CommandListType type, uint32_t rootIndex, DWParam x, DWParam y)
{
	assert(type == CommandListType::Graphics || type == CommandListType::Compute);
	if (type == CommandListType::Graphics)
	{
		m_commandList->SetGraphicsRoot32BitConstant(rootIndex, x.u_value, 0);
		m_commandList->SetGraphicsRoot32BitConstant(rootIndex, y.u_value, 1);
	}
	else
	{
		m_commandList->SetComputeRoot32BitConstant(rootIndex, x.u_value, 0);
		m_commandList->SetComputeRoot32BitConstant(rootIndex, y.u_value, 1);
	}
}


void CommandContext12::SetConstants(CommandListType type, uint32_t rootIndex, DWParam x, DWParam y, DWParam z)
{
	assert(type == CommandListType::Graphics || type == CommandListType::Compute);
	if (type == CommandListType::Graphics)
	{
		m_commandList->SetGraphicsRoot32BitConstant(rootIndex, x.u_value, 0);
		m_commandList->SetGraphicsRoot32BitConstant(rootIndex, y.u_value, 1);
		m_commandList->SetGraphicsRoot32BitConstant(rootIndex, z.u_value, 2);
	}
	else
	{
		m_commandList->SetComputeRoot32BitConstant(rootIndex, x.u_value, 0);
		m_commandList->SetComputeRoot32BitConstant(rootIndex, y.u_value, 1);
		m_commandList->SetComputeRoot32BitConstant(rootIndex, z.u_value, 2);
	}
}


void CommandContext12::SetConstants(CommandListType type, uint32_t rootIndex, DWParam x, DWParam y, DWParam z, DWParam w)
{
	assert(type == CommandListType::Graphics || type == CommandListType::Compute);
	if (type == CommandListType::Graphics)
	{
		m_commandList->SetGraphicsRoot32BitConstant(rootIndex, x.u_value, 0);
		m_commandList->SetGraphicsRoot32BitConstant(rootIndex, y.u_value, 1);
		m_commandList->SetGraphicsRoot32BitConstant(rootIndex, z.u_value, 2);
		m_commandList->SetGraphicsRoot32BitConstant(rootIndex, w.u_value, 3);
	}
	else
	{
		m_commandList->SetComputeRoot32BitConstant(rootIndex, x.u_value, 0);
		m_commandList->SetComputeRoot32BitConstant(rootIndex, y.u_value, 1);
		m_commandList->SetComputeRoot32BitConstant(rootIndex, z.u_value, 2);
		m_commandList->SetComputeRoot32BitConstant(rootIndex, w.u_value, 3);
	}
}


void CommandContext12::SetRootCBV(CommandListType type, uint32_t rootIndex, const IGpuBuffer* gpuBuffer, size_t offsetInBytes)
{
	assert(type == CommandListType::Graphics || type == CommandListType::Compute);

	FlushResourceBarriers();

	const GpuBuffer* gpuBuffer12 = (const GpuBuffer*)gpuBuffer;
	assert(gpuBuffer12 != nullptr);

	uint64_t gpuAddress = gpuBuffer12->GetGpuAddress() + offsetInBytes;

	if (type == CommandListType::Graphics)
	{
		m_commandList->SetGraphicsRootConstantBufferView(rootIndex, gpuAddress);
	}
	else
	{
		m_commandList->SetComputeRootConstantBufferView(rootIndex, gpuAddress);
	}
}


void CommandContext12::SetRootSRV(CommandListType type, uint32_t rootIndex, const IGpuBuffer* gpuBuffer, size_t offsetInBytes)
{
	assert(type == CommandListType::Graphics || type == CommandListType::Compute);

	FlushResourceBarriers();

	const GpuBuffer* gpuBuffer12 = (const GpuBuffer*)gpuBuffer;
	assert(gpuBuffer12 != nullptr);

	uint64_t gpuAddress = gpuBuffer12->GetGpuAddress() + offsetInBytes;

	if (type == CommandListType::Graphics)
	{
		m_commandList->SetGraphicsRootShaderResourceView(rootIndex, gpuAddress);
	}
	else
	{
		m_commandList->SetComputeRootShaderResourceView(rootIndex, gpuAddress);
	}
}


void CommandContext12::SetRootUAV(CommandListType type, uint32_t rootIndex, const IGpuBuffer* gpuBuffer, size_t offsetInBytes)
{
	assert(type == CommandListType::Graphics || type == CommandListType::Compute);

	FlushResourceBarriers();

	const GpuBuffer* gpuBuffer12 = (const GpuBuffer*)gpuBuffer;
	assert(gpuBuffer12 != nullptr);

	uint64_t gpuAddress = gpuBuffer12->GetGpuAddress() + offsetInBytes;

	if (type == CommandListType::Graphics)
	{
		m_commandList->SetGraphicsRootUnorderedAccessView(rootIndex, gpuAddress);
	}
	else
	{
		m_commandList->SetComputeRootUnorderedAccessView(rootIndex, gpuAddress);
	}
}


void CommandContext12::SetDescriptors(CommandListType type, uint32_t rootIndex, IDescriptorSet* descriptorSet)
{
	FlushResourceBarriers();

	SetDescriptors_Internal(type, rootIndex, descriptorSet);
}


void CommandContext12::SetResources(CommandListType type, ResourceSet& resourceSet)
{
	FlushResourceBarriers();

	const uint32_t numDescriptorSets = resourceSet.GetNumDescriptorSets();
	for (uint32_t i = 0; i < numDescriptorSets; ++i)
	{
		// Skip null entries, which are for root constants
		if (resourceSet[i] == nullptr)
		{
			continue;
		}
		SetDescriptors_Internal(type, i, resourceSet[i].get());
	}
}


void CommandContext12::SetSRV(CommandListType type, uint32_t rootIndex, uint32_t srvRegister, const IColorBuffer* colorBuffer)
{
	ColorBuffer* colorBuffer12 = (ColorBuffer*)colorBuffer;
	assert(colorBuffer12 != nullptr);

	auto descriptor = ((const Descriptor*)colorBuffer12->GetSrvDescriptor())->GetHandleCPU();

	uint32_t offset = GetSrvDescriptorOffset(type, rootIndex, srvRegister);
	
	SetDynamicDescriptors_Internal(type, rootIndex, offset, 1, &descriptor);
}


void CommandContext12::SetSRV(CommandListType type, uint32_t rootIndex, uint32_t srvRegister, const IDepthBuffer* depthBuffer, bool depthSrv)
{
	auto descriptor = ((const Descriptor*)depthBuffer->GetSrvDescriptor(depthSrv))->GetHandleCPU();

	uint32_t offset = GetSrvDescriptorOffset(type, rootIndex, srvRegister);

	SetDynamicDescriptors_Internal(type, rootIndex, offset, 1, &descriptor);
}


void CommandContext12::SetSRV(CommandListType type, uint32_t rootIndex, uint32_t srvRegister, const IGpuBuffer* gpuBuffer)
{
	GpuBuffer* gpuBuffer12 = (GpuBuffer*)gpuBuffer;
	assert(gpuBuffer12 != nullptr);

	auto cpuHandle = ((const Descriptor*)gpuBuffer12->GetSrvDescriptor())->GetHandleCPU();

	uint32_t offset = GetSrvDescriptorOffset(type, rootIndex, srvRegister);

	SetDynamicDescriptors_Internal(type, rootIndex, offset, 1, &cpuHandle);
}


void CommandContext12::SetSRV(CommandListType type, uint32_t rootIndex, uint32_t srvRegister, const ITexture* texture)
{
	Texture* texture12 = (Texture*)texture;
	assert(texture12 != nullptr);

	auto descriptor = texture12->GetSrvDescriptor().GetHandleCPU();

	uint32_t offset = GetSrvDescriptorOffset(type, rootIndex, srvRegister);

	SetDynamicDescriptors_Internal(type, rootIndex, offset, 1, &descriptor);
}


void CommandContext12::SetUAV(CommandListType type, uint32_t rootIndex, uint32_t uavRegister, const IColorBuffer* colorBuffer)
{
	ColorBuffer* colorBuffer12 = (ColorBuffer*)colorBuffer;
	assert(colorBuffer12 != nullptr);

	// TODO: Need a UAV index parameter
	auto descriptor = ((const Descriptor*)colorBuffer12->GetUavDescriptor(0))->GetHandleCPU();

	uint32_t offset = GetUavDescriptorOffset(type, rootIndex, uavRegister);

	SetDynamicDescriptors_Internal(type, rootIndex, offset, 1, &descriptor);
}


void CommandContext12::SetUAV(CommandListType type, uint32_t rootIndex, uint32_t uavRegister, const IDepthBuffer* depthBuffer)
{
	// TODO: support this
	assert(false);
}


void CommandContext12::SetUAV(CommandListType type, uint32_t rootIndex, uint32_t uavRegister, const IGpuBuffer* gpuBuffer)
{
	GpuBuffer* gpuBuffer12 = (GpuBuffer*)gpuBuffer;
	assert(gpuBuffer12 != nullptr);

	auto cpuHandle = ((const Descriptor*)gpuBuffer12->GetUavDescriptor())->GetHandleCPU();

	uint32_t offset = GetUavDescriptorOffset(type, rootIndex, uavRegister);

	SetDynamicDescriptors_Internal(type, rootIndex, offset, 1, &cpuHandle);
}


void CommandContext12::SetCBV(CommandListType type, uint32_t rootIndex, uint32_t cbvRegister, const IGpuBuffer* gpuBuffer)
{
	GpuBuffer* gpuBuffer12 = (GpuBuffer*)gpuBuffer;
	assert(gpuBuffer12 != nullptr);

	auto cpuHandle = ((const Descriptor*)gpuBuffer12->GetCbvDescriptor())->GetHandleCPU();

	uint32_t offset = GetCbvDescriptorOffset(type, rootIndex, cbvRegister);

	SetDynamicDescriptors_Internal(type, rootIndex, offset, 1, &cpuHandle);
}


void CommandContext12::SetSampler(CommandListType type, uint32_t rootIndex, uint32_t samplerRegister, const ISampler* sampler)
{
	Sampler* sampler12 = (Sampler*)sampler;

	auto cpuHandle = ((const Descriptor*)sampler->GetDescriptor())->GetHandleCPU();

	uint32_t offset = GetSamplerDescriptorOffset(type, rootIndex, samplerRegister);

	// TODO: This is probably wrong for samplers
	SetDynamicDescriptors_Internal(type, rootIndex, offset, 1, &cpuHandle);
}


void CommandContext12::SetIndexBuffer(const IGpuBuffer* gpuBuffer)
{
	const GpuBuffer* gpuBuffer12 = (const GpuBuffer*)gpuBuffer;
	assert(gpuBuffer12 != nullptr);

	const bool is16Bit = gpuBuffer->GetElementSize() == sizeof(uint16_t);
	D3D12_INDEX_BUFFER_VIEW ibv{
		.BufferLocation		= gpuBuffer12->GetGpuAddress(),
		.SizeInBytes		= (uint32_t)gpuBuffer->GetBufferSize(),
		.Format				= is16Bit ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT,
	};
	m_commandList->IASetIndexBuffer(&ibv);
}


void CommandContext12::SetVertexBuffer(uint32_t slot, const IGpuBuffer* gpuBuffer)
{
	const GpuBuffer* gpuBuffer12 = (const GpuBuffer*)gpuBuffer;
	assert(gpuBuffer12 != nullptr);

	D3D12_VERTEX_BUFFER_VIEW vbv{
		.BufferLocation		= gpuBuffer12->GetGpuAddress(),
		.SizeInBytes		= (uint32_t)gpuBuffer->GetBufferSize(),
		.StrideInBytes		= (uint32_t)gpuBuffer->GetElementSize()
	};
	m_commandList->IASetVertexBuffers(slot, 1, &vbv);
}


void CommandContext12::SetDynamicVertexBuffer(uint32_t slot, size_t numVertices, size_t vertexStride, DynAlloc dynAlloc)
{
	const size_t bufferSize = numVertices * vertexStride;

	D3D12_VERTEX_BUFFER_VIEW vbv{
		.BufferLocation		= dynAlloc.gpuAddress,
		.SizeInBytes		= (uint32_t)bufferSize,
		.StrideInBytes		= (uint32_t)vertexStride
	};
	m_commandList->IASetVertexBuffers(slot, 1, &vbv);
}


void CommandContext12::SetDynamicVertexBuffer(uint32_t slot, size_t numVertices, size_t vertexStride, const void* data)
{
	assert(data != nullptr && Math::IsAligned(data, 16));

	const size_t bufferSize = Math::AlignUp(numVertices * vertexStride, 16);

	DynAlloc dynAlloc = ReserveUploadMemory(bufferSize);

	SIMDMemCopy(dynAlloc.dataPtr, data, bufferSize >> 4);

	D3D12_VERTEX_BUFFER_VIEW vbv{
		.BufferLocation		= dynAlloc.gpuAddress,
		.SizeInBytes		= (uint32_t)bufferSize,
		.StrideInBytes		= (uint32_t)vertexStride
	};
	m_commandList->IASetVertexBuffers(slot, 1, &vbv);
}


void CommandContext12::SetDynamicIndexBuffer(uint32_t indexCount, bool indexSize16Bit, DynAlloc dynAlloc)
{
	const size_t elementSize = indexSize16Bit ? sizeof(uint16_t) : sizeof(uint32_t);

	D3D12_INDEX_BUFFER_VIEW ibv{
		.BufferLocation		= dynAlloc.gpuAddress,
		.SizeInBytes		= (uint32_t)(indexCount * elementSize),
		.Format				= indexSize16Bit ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT
	};
	m_commandList->IASetIndexBuffer(&ibv);
}


void CommandContext12::SetDynamicIndexBuffer(uint32_t indexCount, bool indexSize16Bit, const void* data)
{
	assert(data != nullptr && Math::IsAligned(data, 16));

	const size_t elementSize = indexSize16Bit ? sizeof(uint16_t) : sizeof(uint32_t);
	const size_t bufferSize = Math::AlignUp(indexCount * elementSize, 16);

	DynAlloc dynAlloc = ReserveUploadMemory(bufferSize);

	SIMDMemCopy(dynAlloc.dataPtr, data, bufferSize >> 4);

	D3D12_INDEX_BUFFER_VIEW ibv{
		.BufferLocation		= dynAlloc.gpuAddress,
		.SizeInBytes		= (uint32_t)(indexCount * elementSize),
		.Format				= indexSize16Bit ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT
	};
	m_commandList->IASetIndexBuffer(&ibv);
}


void CommandContext12::DrawInstanced(uint32_t vertexCountPerInstance, uint32_t instanceCount,
	uint32_t startVertexLocation, uint32_t startInstanceLocation)
{
	FlushResourceBarriers();
	m_dynamicViewDescriptorHeap.CommitGraphicsRootDescriptorTables(m_commandList);
	m_dynamicSamplerDescriptorHeap.CommitGraphicsRootDescriptorTables(m_commandList);
	m_commandList->DrawInstanced(vertexCountPerInstance, instanceCount, startVertexLocation, startInstanceLocation);
}


void CommandContext12::DrawIndexedInstanced(uint32_t indexCountPerInstance, uint32_t instanceCount, uint32_t startIndexLocation,
	int32_t baseVertexLocation, uint32_t startInstanceLocation)
{
	FlushResourceBarriers();
	m_dynamicViewDescriptorHeap.CommitGraphicsRootDescriptorTables(m_commandList);
	m_dynamicSamplerDescriptorHeap.CommitGraphicsRootDescriptorTables(m_commandList);
	m_commandList->DrawIndexedInstanced(indexCountPerInstance, instanceCount, startIndexLocation, baseVertexLocation, startInstanceLocation);
}


void CommandContext12::DrawIndirect(const IGpuBuffer* argumentBuffer, uint64_t argumentBufferOffset)
{
	assert(argumentBuffer->GetResourceType() == ResourceType::IndirectArgsBuffer);
	assert(argumentBuffer->GetElementSize() == sizeof(D3D12_DRAW_ARGUMENTS));

	const GpuBuffer* argumentBuffer12 = (const GpuBuffer*)argumentBuffer;
	assert(argumentBuffer12 != nullptr);

	FlushResourceBarriers();
	m_dynamicViewDescriptorHeap.CommitGraphicsRootDescriptorTables(m_commandList);
	m_dynamicSamplerDescriptorHeap.CommitGraphicsRootDescriptorTables(m_commandList);
	m_commandList->ExecuteIndirect(m_drawIndirectSignature, 1, argumentBuffer12->GetResource(), argumentBufferOffset, nullptr, 0);
}


void CommandContext12::DrawIndexedIndirect(const IGpuBuffer* argumentBuffer, uint64_t argumentBufferOffset)
{
	assert(argumentBuffer->GetResourceType() == ResourceType::IndirectArgsBuffer);
	assert(argumentBuffer->GetElementSize() == sizeof(D3D12_DRAW_INDEXED_ARGUMENTS));

	const GpuBuffer* argumentBuffer12 = (const GpuBuffer*)argumentBuffer;
	assert(argumentBuffer12 != nullptr);

	FlushResourceBarriers();
	m_dynamicViewDescriptorHeap.CommitGraphicsRootDescriptorTables(m_commandList);
	m_dynamicSamplerDescriptorHeap.CommitGraphicsRootDescriptorTables(m_commandList);
	m_commandList->ExecuteIndirect(m_drawIndexedIndirectSignature, 1, argumentBuffer12->GetResource(), argumentBufferOffset, nullptr, 0);
}


void CommandContext12::DispatchMesh(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ)
{
	assert(m_commandList6 != nullptr);
	m_commandList6->DispatchMesh(groupCountX, groupCountY, groupCountZ);
}


void CommandContext12::DispatchRays(ShaderBindingTable* shaderBindingTable, uint32_t width, uint32_t height, uint32_t depth)
{
	FlushResourceBarriers();

	SBTBuffer rayGenBuffer = shaderBindingTable->GetRayGenBuffer();
	SBTBuffer missBuffer = shaderBindingTable->GetMissBuffer();
	SBTBuffer hitGroupBuffer = shaderBindingTable->GetHitGroupBuffer();
	SBTBuffer callableBuffer = shaderBindingTable->GetCallableBuffer();

	D3D12_DISPATCH_RAYS_DESC dispatchDesc{};
	dispatchDesc.HitGroupTable.StartAddress = hitGroupBuffer.bufferAddress;
	dispatchDesc.HitGroupTable.SizeInBytes = hitGroupBuffer.size;
	dispatchDesc.HitGroupTable.StrideInBytes = hitGroupBuffer.stride;
	dispatchDesc.MissShaderTable.StartAddress = missBuffer.bufferAddress;
	dispatchDesc.MissShaderTable.SizeInBytes = missBuffer.size;
	dispatchDesc.MissShaderTable.StrideInBytes = missBuffer.stride;
	dispatchDesc.RayGenerationShaderRecord.StartAddress = rayGenBuffer.bufferAddress;
	dispatchDesc.RayGenerationShaderRecord.SizeInBytes = rayGenBuffer.size;
	dispatchDesc.CallableShaderTable.StartAddress = callableBuffer.bufferAddress;
	dispatchDesc.CallableShaderTable.SizeInBytes = callableBuffer.size;
	dispatchDesc.CallableShaderTable.StrideInBytes = callableBuffer.stride;
	dispatchDesc.Width = width;
	dispatchDesc.Height = height;
	dispatchDesc.Depth = 1;
	
	m_commandList4->DispatchRays(&dispatchDesc);
}


void CommandContext12::Resolve(const IColorBuffer* srcBuffer, const IColorBuffer* destBuffer, Format format)
{
	const ColorBuffer* srcBuffer12 = (const ColorBuffer*)srcBuffer;
	assert(srcBuffer12 != nullptr);

	const ColorBuffer* destBuffer12 = (const ColorBuffer*)destBuffer;
	assert(destBuffer12 != nullptr);

	FlushResourceBarriers();
	DXGI_FORMAT dxgiFormat = FormatToDxgi(format).rtvFormat;
	m_commandList->ResolveSubresource(destBuffer12->GetResource(), 0, srcBuffer12->GetResource(), 0, dxgiFormat);
}


void CommandContext12::Dispatch(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ)
{
	FlushResourceBarriers();
	m_dynamicViewDescriptorHeap.CommitComputeRootDescriptorTables(m_commandList);
	m_dynamicSamplerDescriptorHeap.CommitComputeRootDescriptorTables(m_commandList);
	m_commandList->Dispatch(groupCountX, groupCountY, groupCountZ);
}


void CommandContext12::Dispatch1D(uint32_t threadCountX, uint32_t groupSizeX)
{ 
	Dispatch(Math::DivideByMultiple(threadCountX, groupSizeX), 1, 1);
}


void CommandContext12::Dispatch2D(uint32_t threadCountX, uint32_t threadCountY, uint32_t groupSizeX, uint32_t groupSizeY)
{
	Dispatch(
		Math::DivideByMultiple(threadCountX, groupSizeX),
		Math::DivideByMultiple(threadCountY, groupSizeY), 1);
}


void CommandContext12::Dispatch3D(uint32_t threadCountX, uint32_t threadCountY, uint32_t threadCountZ, uint32_t groupSizeX, uint32_t groupSizeY, uint32_t groupSizeZ)
{
	Dispatch(
		Math::DivideByMultiple(threadCountX, groupSizeX),
		Math::DivideByMultiple(threadCountY, groupSizeY),
		Math::DivideByMultiple(threadCountZ, groupSizeZ));
}


void CommandContext12::DispatchIndirect(const IGpuBuffer* argumentBuffer, uint64_t argumentBufferOffset)
{
	assert(argumentBuffer->GetResourceType() == ResourceType::IndirectArgsBuffer);
	assert(argumentBuffer->GetElementSize() == sizeof(D3D12_DISPATCH_ARGUMENTS));

	const GpuBuffer* argumentBuffer12 = (const GpuBuffer*)argumentBuffer;
	assert(argumentBuffer12 != nullptr);

	FlushResourceBarriers();
	m_dynamicViewDescriptorHeap.CommitComputeRootDescriptorTables(m_commandList);
	m_dynamicSamplerDescriptorHeap.CommitComputeRootDescriptorTables(m_commandList);
	m_commandList->ExecuteIndirect(m_dispatchIndirectSignature, 1, argumentBuffer12->GetResource(), argumentBufferOffset, nullptr, 0);
}


void CommandContext12::SetDescriptorHeap(D3D12_DESCRIPTOR_HEAP_TYPE type, ID3D12DescriptorHeap* heapPtr)
{
	if (m_currentDescriptorHeaps[type] != heapPtr)
	{
		m_currentDescriptorHeaps[type] = heapPtr;
		BindDescriptorHeaps();
	}
}


void CommandContext12::SetDescriptorHeaps(uint32_t heapCount, D3D12_DESCRIPTOR_HEAP_TYPE types[], ID3D12DescriptorHeap* heapPtrs[])
{
	bool anyChanged = false;
	for (uint32_t i = 0; i < heapCount; ++i)
	{
		if (m_currentDescriptorHeaps[types[i]] != heapPtrs[i])
		{
			m_currentDescriptorHeaps[types[i]] = heapPtrs[i];
			anyChanged = true;
		}
	}

	if (anyChanged)
	{
		BindDescriptorHeaps();
	}
}


void CommandContext12::TransitionResource_Internal(ID3D12Resource* resource, D3D12_RESOURCE_STATES oldState, D3D12_RESOURCE_STATES newState, bool bFlushImmediate)
{
	if (oldState != newState)
	{
		assert_msg(m_numBarriersToFlush < 16, "Exceeded arbitrary limit on buffered barriers");
		D3D12_RESOURCE_BARRIER& barrierDesc = m_resourceBarrierBuffer[m_numBarriersToFlush++];

		barrierDesc.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
		barrierDesc.Transition.pResource = resource;
		barrierDesc.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
		barrierDesc.Transition.StateBefore = oldState;
		barrierDesc.Transition.StateAfter = newState;
		barrierDesc.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
	}
	else if (newState == D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
	{
		InsertUAVBarrier_Internal(resource, bFlushImmediate);
	}

	if (bFlushImmediate || m_numBarriersToFlush == 16)
	{
		FlushResourceBarriers();
	}
}


void CommandContext12::InsertUAVBarrier_Internal(ID3D12Resource* resource, bool bFlushImmediate)
{
	assert_msg(m_numBarriersToFlush < 16, "Exceeded arbitrary limit on buffered barriers");
	D3D12_RESOURCE_BARRIER& barrierDesc = m_resourceBarrierBuffer[m_numBarriersToFlush++];

	barrierDesc.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
	barrierDesc.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
	barrierDesc.UAV.pResource = resource;

	if (bFlushImmediate)
	{
		FlushResourceBarriers();
	}
}


void CommandContext12::InitializeBuffer_Internal(IGpuBuffer* destBuffer, const void* bufferData, size_t numBytes, size_t offset)
{ 
	GpuBuffer* destBuffer12 = (GpuBuffer*)destBuffer;
	assert(destBuffer12 != nullptr);

	// copy data to the intermediate upload heap and then schedule a copy from the upload heap to the destination buffer
	DynAlloc mem = ReserveUploadMemory(numBytes);
	if (Math::IsAligned(mem.dataPtr, 16) && Math::IsAligned(bufferData, 16))
	{
		SIMDMemCopy(mem.dataPtr, bufferData, Math::DivideByMultiple(numBytes, 16));
	}
	else
	{
		memcpy(mem.dataPtr, bufferData, numBytes);
	}
	ID3D12Resource* stagingBuffer = reinterpret_cast<ID3D12Resource*>(mem.resource);

	// Schedule a GPU data copy from the staging buffer to the destination buffer
	TransitionResource(destBuffer, ResourceState::CopyDest, true);
	m_commandList->CopyBufferRegion(destBuffer12->GetResource(), offset, stagingBuffer, 0, numBytes);
	TransitionResource(destBuffer, ResourceState::GenericRead, true);
}


void CommandContext12::InitializeTexture_Internal(ITexture* destTexture, const TextureInitializer& texInit)
{
	Texture* texture12 = (Texture*)destTexture;
	assert(texture12 != nullptr);

	// Copy subresource info from Luna struct to D3D12 struct
	const uint32_t numSubresources = (uint32_t)texInit.subResourceData.size();
	std::vector<D3D12_SUBRESOURCE_DATA> subresources{ numSubresources };
	for (uint32_t i = 0; i < numSubresources; ++i)
	{
		subresources[i] = TextureSubResourceDataToDX12(texInit.subResourceData[i]);
	}

	// Copy data to the intermediate upload heap and then schedule a copy from the upload heap to the destination texture
	uint64_t uploadBufferSize = GetRequiredIntermediateSize(texture12->GetResource(), 0, numSubresources);
	DynAlloc mem = ReserveUploadMemory(uploadBufferSize);
	ID3D12Resource* stagingBuffer = reinterpret_cast<ID3D12Resource*>(mem.resource);

	UpdateSubresources(m_commandList, texture12->GetResource(), stagingBuffer, 0, 0, numSubresources, subresources.data());
	TransitionResource(destTexture, ResourceState::GenericRead, true);
}


void CommandContext12::BuildAccelerationStructure_Internal(const RayTracingBuildInfoBase* buildInfo)
{
	const RayTracingBuildInfo* buildInfo12 = (const RayTracingBuildInfo*)buildInfo;

	D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC buildDesc = {};
	{
		buildDesc.Inputs = buildInfo12->inputs;
		buildDesc.ScratchAccelerationStructureData = buildInfo->scratchBuffer->GetGpuAddress();
		buildDesc.DestAccelerationStructureData = buildInfo->destBuffer->GetGpuAddress();
	}

	m_commandList4->BuildRaytracingAccelerationStructure(&buildDesc, 0, nullptr);
}


void CommandContext12::SetDescriptors_Internal(CommandListType type, uint32_t rootIndex, IDescriptorSet* descriptorSet)
{
	assert(type == CommandListType::Graphics || type == CommandListType::Compute);

	DescriptorSet* descriptorSet12 = (DescriptorSet*)descriptorSet;

	if (!descriptorSet12->HasBindableDescriptors())
	{
		return;
	}

	auto gpuDescriptor = descriptorSet12->GetGpuDescriptorHandle();
	if (gpuDescriptor.ptr != D3D12_GPU_VIRTUAL_ADDRESS_UNKNOWN)
	{
		if (type == CommandListType::Graphics)
		{
			m_commandList->SetGraphicsRootDescriptorTable(rootIndex, gpuDescriptor);
		}
		else
		{
			m_commandList->SetComputeRootDescriptorTable(rootIndex, gpuDescriptor);
		}
	}
	else if (descriptorSet12->GetGpuAddress() != D3D12_GPU_VIRTUAL_ADDRESS_UNKNOWN)
	{
		const D3D12_GPU_VIRTUAL_ADDRESS gpuFinalAddress = descriptorSet12->GetGpuAddressWithOffset();
		if (type == CommandListType::Graphics)
		{
			m_commandList->SetGraphicsRootConstantBufferView(rootIndex, gpuFinalAddress);
		}
		else
		{
			m_commandList->SetComputeRootConstantBufferView(rootIndex, gpuFinalAddress);
		}
	}
}


void CommandContext12::SetDynamicDescriptors_Internal(CommandListType type, uint32_t rootIndex, uint32_t offset, uint32_t numDescriptors, const D3D12_CPU_DESCRIPTOR_HANDLE handles[])
{
	if (type == CommandListType::Graphics)
	{
		m_dynamicViewDescriptorHeap.SetGraphicsDescriptorHandles(rootIndex, offset, numDescriptors, handles);
	}
	else
	{
		m_dynamicViewDescriptorHeap.SetComputeDescriptorHandles(rootIndex, offset, numDescriptors, handles);
	}
}


uint32_t CommandContext12::GetSrvDescriptorOffset(CommandListType type, uint32_t rootIndex, uint32_t descriptorRegister)
{
	if (type == CommandListType::Graphics)
	{
		assert(m_graphicsRootSignature);
		return m_graphicsRootSignature->GetSrvDescriptorOffset(rootIndex, descriptorRegister);
	}
	else
	{
		assert(m_computeRootSignature);
		return m_computeRootSignature->GetSrvDescriptorOffset(rootIndex, descriptorRegister);
	}
}


uint32_t CommandContext12::GetUavDescriptorOffset(CommandListType type, uint32_t rootIndex, uint32_t descriptorRegister)
{
	if (type == CommandListType::Graphics)
	{
		assert(m_graphicsRootSignature);
		return m_graphicsRootSignature->GetUavDescriptorOffset(rootIndex, descriptorRegister);
	}
	else
	{
		assert(m_computeRootSignature);
		return m_computeRootSignature->GetUavDescriptorOffset(rootIndex, descriptorRegister);
	}
}


uint32_t CommandContext12::GetCbvDescriptorOffset(CommandListType type, uint32_t rootIndex, uint32_t descriptorRegister)
{
	if (type == CommandListType::Graphics)
	{
		assert(m_graphicsRootSignature);
		return m_graphicsRootSignature->GetCbvDescriptorOffset(rootIndex, descriptorRegister);
	}
	else
	{
		assert(m_computeRootSignature);
		return m_computeRootSignature->GetCbvDescriptorOffset(rootIndex, descriptorRegister);
	}
}


uint32_t CommandContext12::GetSamplerDescriptorOffset(CommandListType type, uint32_t rootIndex, uint32_t descriptorRegister)
{
	if (type == CommandListType::Graphics)
	{
		assert(m_graphicsRootSignature);
		return m_graphicsRootSignature->GetSamplerDescriptorOffset(rootIndex, descriptorRegister);
	}
	else
	{
		assert(m_computeRootSignature);
		return m_computeRootSignature->GetSamplerDescriptorOffset(rootIndex, descriptorRegister);
	}
}


void CommandContext12::BindDescriptorHeaps()
{
	uint32_t nonNullHeaps = 0;
	ID3D12DescriptorHeap* heapsToBind[D3D12_DESCRIPTOR_HEAP_TYPE_NUM_TYPES];
	for (uint32_t i = 0; i < D3D12_DESCRIPTOR_HEAP_TYPE_NUM_TYPES; ++i)
	{
		auto heapIter = m_currentDescriptorHeaps[i];
		if (heapIter != nullptr)
		{
			heapsToBind[nonNullHeaps++] = heapIter;
		}
	}

	if (nonNullHeaps > 0)
	{
		m_commandList->SetDescriptorHeaps(nonNullHeaps, heapsToBind);
	}
}


void CommandContext12::BindRenderTargets()
{
	m_commandList->OMSetRenderTargets(
		m_numRtvs, 
		m_numRtvs > 0 ? m_rtvs.data() : nullptr, 
		false, 
		m_hasDsv ? &m_dsv : nullptr);
}


void CommandContext12::ResetRenderTargets()
{
	for (uint32_t i = 0; i < 8; ++i)
	{
		m_rtvs[i] = D3D12_CPU_DESCRIPTOR_HANDLE{};
		m_rtvFormats[i] = DXGI_FORMAT_UNKNOWN;
	}
	m_numRtvs = 0;
	m_dsv = D3D12_CPU_DESCRIPTOR_HANDLE{};
	m_dsvFormat = DXGI_FORMAT_UNKNOWN;
	m_hasDsv = false;
}

} // namespace Luna::DX12