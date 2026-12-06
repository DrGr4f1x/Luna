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

#include "CommandContextVK.h"

#include "Graphics\PipelineState.h"
#include "Graphics\ResourceSet.h"

#include "ColorBufferVK.h"
#include "DepthBufferVK.h"
#include "DescriptorHeapVK.h"
#include "DescriptorSetVK.h"
#include "DeviceManagerVK.h"
#include "DeviceVK.h"
#include "GpuBufferVK.h"
#include "QueryHeapVK.h"
#include "QueueVK.h"
#include "PipelineStateVK.h"
#include "RootSignatureVK.h"
#include "TextureVK.h"
#include "VulkanUtil.h"

#include "RayTracing\RayTracingGeometryVK.h"
#include "RayTracing\RayTracingPipelineVK.h"


#if ENABLE_VULKAN_DEBUG_MARKERS
#include <pix3.h>
#endif

using namespace std;


namespace Luna::VK
{

static bool Compare(const VkBindHeapInfoEXT& A, const VkBindHeapInfoEXT& B)
{
	return 
		A.heapRange.address == B.heapRange.address &&
		A.heapRange.size == B.heapRange.size &&
		A.reservedRangeOffset == B.reservedRangeOffset &&
		A.reservedRangeSize == B.reservedRangeSize;
}


VkClearValue GetColorClearValue(Color color)
{
	VkClearValue clearValue{};
	clearValue.color.float32[0] = color[0];
	clearValue.color.float32[1] = color[1];
	clearValue.color.float32[2] = color[2];
	clearValue.color.float32[3] = color[3];
	return clearValue;
}


VkClearValue GetDepthStencilClearValue(float depth, uint32_t stencil)
{
	VkClearValue clearValue{};
	clearValue.depthStencil.depth = depth;
	clearValue.depthStencil.stencil = stencil;
	return clearValue;
}


VkRenderingAttachmentInfo GetRenderingAttachmentInfo(const ColorBuffer& renderTarget)
{
	VkImageView imageView = renderTarget.GetRtvImageView();

	VkRenderingAttachmentInfo info{
		.sType			= VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
		.imageView		= imageView,
		.imageLayout	= VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		.resolveMode	= VK_RESOLVE_MODE_NONE,
		.loadOp			= VK_ATTACHMENT_LOAD_OP_LOAD,
		.storeOp		= VK_ATTACHMENT_STORE_OP_STORE,
		.clearValue		= GetColorClearValue(renderTarget.GetClearColor())
	};

	return info;
}


VkRenderingAttachmentInfo GetRenderingAttachmentInfo(const DepthBuffer& depthTarget, DepthStencilAspect depthStencilAspect)
{
	VkImageView imageView = depthTarget.GetDsvImageView(depthStencilAspect);

	VkImageLayout imageLayout{ VK_IMAGE_LAYOUT_UNDEFINED };
	switch (depthStencilAspect)
	{
	case DepthStencilAspect::ReadWrite:
		imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
		break;

	case DepthStencilAspect::ReadOnly:
		imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
		break;

	case DepthStencilAspect::DepthReadOnly:
		imageLayout = VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_STENCIL_ATTACHMENT_OPTIMAL;
		break;

	case DepthStencilAspect::StencilReadOnly:
		imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_STENCIL_READ_ONLY_OPTIMAL;
		break;
	}

	VkRenderingAttachmentInfo info{
		.sType			= VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
		.imageView		= imageView,
		.imageLayout	= imageLayout,
		.resolveMode	= VK_RESOLVE_MODE_NONE,
		.loadOp			= VK_ATTACHMENT_LOAD_OP_LOAD,
		.storeOp		= VK_ATTACHMENT_STORE_OP_STORE,
		.clearValue		= GetDepthStencilClearValue(depthTarget.GetClearDepth(), depthTarget.GetClearStencil())
	};

	return info;
}


VkBufferImageCopy TextureSubResourceDataToVulkan(const TextureSubresourceData& data, VkImageAspectFlags aspectMask)
{
	VkBufferImageCopy bufferImageCopy{
		.bufferOffset = data.bufferOffset,
		.imageSubresource = {
			.aspectMask			= aspectMask,
			.mipLevel			= data.mipLevel,
			.baseArrayLayer		= data.baseArrayLayer,
			.layerCount			= data.layerCount },
		.imageExtent = {
			.width = data.width,
			.height = data.height,
			.depth = data.depth }
	};

	return bufferImageCopy;
}


CommandContextVK::CommandContextVK(CVkDevice* device, CommandListType type)
	: m_device{ device }
	, m_commandListType{ type }
	, m_dynamicResourceDescriptorBuffer{ *this, DescriptorHeapType::Resource }
	, m_dynamicSamplerDescriptorBuffer{ *this, DescriptorHeapType::Sampler }
	, m_dynamicDescriptorHeap{ *this }
{
	m_useDescriptorHeaps = GetVulkanDevice()->UseDescriptorHeap();
	m_useDeviceAddressCommands = GetVulkanDevice()->UseDeviceAddressCommands();

	ZeroMemory(m_currentDescriptorBuffers, sizeof(m_currentDescriptorBuffers));
	ZeroMemory(m_currentDescriptorHeaps, sizeof(m_currentDescriptorHeaps));

	m_maxPushDataSize = uint32_t(GetVulkanDevice()->GetDeviceCaps().descriptorHeap.maxPushDataSize);

	m_pushData = make_unique<std::byte[]>(m_maxPushDataSize);
	ZeroMemory(m_pushData.get(), m_maxPushDataSize);
	m_pushDataCurrentSize = 0;
	m_pushDataDirty = false;

	ZeroMemory(m_currentDescriptorHeapBindings, sizeof(m_currentDescriptorHeapBindings));
	m_currentDescriptorHeapBindings[0].sType = VK_STRUCTURE_TYPE_BIND_HEAP_INFO_EXT;
	m_currentDescriptorHeapBindings[1].sType = VK_STRUCTURE_TYPE_BIND_HEAP_INFO_EXT;
}


void CommandContextVK::BeginEvent(const char* label)
{
#if ENABLE_VULKAN_DEBUG_MARKERS
	VkDebugUtilsLabelEXT labelInfo{ VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT };
	labelInfo.color[0] = 0.0f;
	labelInfo.color[1] = 0.0f;
	labelInfo.color[2] = 0.0f;
	labelInfo.color[3] = 0.0f;
	labelInfo.pLabelName = label;
	vkCmdBeginDebugUtilsLabelEXT(m_commandBuffer, &labelInfo);

	PIXBeginEvent(0, label);
#endif
}


void CommandContextVK::EndEvent()
{
#if ENABLE_VULKAN_DEBUG_MARKERS
	vkCmdEndDebugUtilsLabelEXT(m_commandBuffer);

	PIXEndEvent();
#endif
}


void CommandContextVK::SetMarker(const char* label)
{
#if ENABLE_VULKAN_DEBUG_MARKERS
	VkDebugUtilsLabelEXT labelInfo{ VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT };
	labelInfo.color[0] = 0.0f;
	labelInfo.color[1] = 0.0f;
	labelInfo.color[2] = 0.0f;
	labelInfo.color[3] = 0.0f;
	labelInfo.pLabelName = label;
	vkCmdInsertDebugUtilsLabelEXT(m_commandBuffer, &labelInfo);

	PIXSetMarker(0, label);
#endif
}


// TODO - Move this logic into CommandManager::AllocateContext
void CommandContextVK::Reset()
{
	assert(m_commandBuffer == VK_NULL_HANDLE);

	auto queue = GetVulkanDeviceManager()->GetQueue(m_commandListType);
	Queue* queueVK = (Queue*)queue;

	m_commandBuffer = queueVK->RequestCommandBuffer();

	m_graphicsPipelineLayout = VK_NULL_HANDLE;
	m_computePipelineLayout = VK_NULL_HANDLE;
	m_graphicsPipeline = VK_NULL_HANDLE;
	m_computePipeline = VK_NULL_HANDLE;
	m_primitiveTopology = VK_PRIMITIVE_TOPOLOGY_MAX_ENUM;

	m_graphicsRootSignature = nullptr;
	m_computeRootSignature = nullptr;
	m_isGraphicsRootSignatureParsed = false;
	m_isComputeRootSignatureParsed = false;

	m_renderingArea.offset.x = -1;
	m_renderingArea.offset.y = -1;
	m_renderingArea.extent.width = 0;
	m_renderingArea.extent.height = 0;

	ZeroMemory(m_currentDescriptorBuffers, sizeof(m_currentDescriptorBuffers));
	ZeroMemory(m_currentDescriptorHeaps, sizeof(m_currentDescriptorHeaps));

	ZeroMemory(m_pushData.get(), m_maxPushDataSize);
	m_pushDataCurrentSize = 0;
	m_pushDataDirty = false;

	ZeroMemory(m_currentDescriptorHeapBindings, sizeof(m_currentDescriptorHeapBindings));
	m_currentDescriptorHeapBindings[0].sType = VK_STRUCTURE_TYPE_BIND_HEAP_INFO_EXT;
	m_currentDescriptorHeapBindings[1].sType = VK_STRUCTURE_TYPE_BIND_HEAP_INFO_EXT;
}


// TODO - Move this logic into CommandManager::AllocateContext
void CommandContextVK::Initialize()
{
	assert(m_commandBuffer == VK_NULL_HANDLE);

	auto queue = GetVulkanDeviceManager()->GetQueue(m_commandListType);
	Queue* queueVK = (Queue*)queue;

	m_commandBuffer = queueVK->RequestCommandBuffer();
}


void CommandContextVK::BeginFrame()
{
	VkCommandBufferBeginInfo beginInfo{ .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	vkBeginCommandBuffer(m_commandBuffer, &beginInfo);
}


uint64_t CommandContextVK::Flush(bool bWaitForCompletion)
{
	assert(m_commandListType == CommandListType::Graphics || m_commandListType == CommandListType::Compute);

	// A dynamic rendering block can't span command buffers
	assert(!m_isRendering);

	FlushResourceBarriers();

	// TODO
#if 0
	if (m_ID.length() > 0)
	{
		EngineProfiling::EndBlock(this);
	}
#endif

	// Close the context's debug event in this command buffer; it's reopened in the new one below
	EndEvent();

	vkEndCommandBuffer(m_commandBuffer);

	auto deviceManager = GetVulkanDeviceManager();

	auto queue = deviceManager->GetQueue(m_commandListType);
	Queue* queueVK = (Queue*)queue;

	uint64_t fenceValue = queueVK->ExecuteCommandList(m_commandBuffer);

	// The submitted command buffer may still be executing, so it can't be reset and re-recorded.
	// Hand it back to the pool (it's recycled once fenceValue completes) and start a fresh one.
	queueVK->DiscardCommandBuffer(fenceValue, m_commandBuffer);
	m_commandBuffer = VK_NULL_HANDLE;

	if (bWaitForCompletion)
	{
		queue->WaitForFence(fenceValue);
	}

	m_commandBuffer = queueVK->RequestCommandBuffer();

	VkCommandBufferBeginInfo beginInfo{ .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	vkBeginCommandBuffer(m_commandBuffer, &beginInfo);

	// A new command buffer has no state.  Restore descriptor buffers/heaps, root signature,
	// pipeline, and topology.  The root signature is re-applied through SetRootSignature so static
	// samplers are rebound.  Dynamic descriptors (SetSRV, etc.) are re-bound before the next draw or
	// dispatch.  Other root arguments (descriptor sets, constants, root views), viewports, and scissors
	// are NOT restored on the descriptor buffer path and must be set again.
			BindDescriptorHeaps();
		BindDescriptorBuffers();

	const IRootSignature* graphicsRootSignature = m_graphicsRootSignature;
	const IRootSignature* computeRootSignature = m_computeRootSignature;
	const bool isGraphicsRootSignatureParsed = m_isGraphicsRootSignatureParsed;
	const bool isComputeRootSignatureParsed = m_isComputeRootSignatureParsed;
	m_graphicsRootSignature = nullptr;
	m_computeRootSignature = nullptr;
	if (graphicsRootSignature)
	{
		SetRootSignature(CommandListType::Graphics, graphicsRootSignature);
		m_isGraphicsRootSignatureParsed = isGraphicsRootSignatureParsed;
	}
	else if (computeRootSignature)
	{
		SetRootSignature(CommandListType::Compute, computeRootSignature);
		m_isComputeRootSignatureParsed = isComputeRootSignatureParsed;
	}

	if (m_useDescriptorHeaps)
	{
		// Push data (root constants, root views, and descriptor table indices, including dynamic
		// descriptor tables) is CPU-side state, so just push all of it again.  The dynamic descriptor
		// pages stay valid until Finish.
		m_pushDataDirty = m_pushDataCurrentSize > 0;
	}
	else
	{
		// The dynamic descriptor sets' offsets were bound in the old command buffer
		m_dynamicResourceDescriptorBuffer.UnbindAllValid();
		m_dynamicSamplerDescriptorBuffer.UnbindAllValid();
	}

	if (m_graphicsPipeline != VK_NULL_HANDLE)
	{
		vkCmdBindPipeline(m_commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, m_graphicsPipeline);

	}
	if (m_computePipeline != VK_NULL_HANDLE)
	{


		vkCmdBindPipeline(m_commandBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, m_computePipeline);
	}

	if (m_primitiveTopology != VK_PRIMITIVE_TOPOLOGY_MAX_ENUM)
	{
		vkCmdSetPrimitiveTopology(m_commandBuffer, m_primitiveTopology);
	}

	BeginEvent(m_id.c_str());

	return fenceValue;
}

uint64_t CommandContextVK::Finish(bool bWaitForCompletion)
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

#if ENABLE_VULKAN_DEBUG_MARKERS
	if (m_hasPendingDebugEvent)
	{
		EndEvent();
		m_hasPendingDebugEvent = false;
	}
#endif

	vkEndCommandBuffer(m_commandBuffer);

	auto deviceManager = GetVulkanDeviceManager();

	auto queue = deviceManager->GetQueue(m_commandListType);
	Queue* queueVK = (Queue*)queue;

	uint64_t fenceValue = queueVK->ExecuteCommandList(m_commandBuffer);
	queueVK->DiscardCommandBuffer(fenceValue, m_commandBuffer);
	m_commandBuffer = VK_NULL_HANDLE;

	// Recycle dynamic allocations
	m_dynamicResourceDescriptorBuffer.CleanupUsedBuffers(fenceValue);
	m_dynamicSamplerDescriptorBuffer.CleanupUsedBuffers(fenceValue);
	m_dynamicDescriptorHeap.CleanupUsedPages(fenceValue);

	m_cpuLinearAllocator.CleanupUsedPages(fenceValue);

	if (bWaitForCompletion)
	{
		queue->WaitForFence(fenceValue);
	}

	return fenceValue;
}


void CommandContextVK::CopyColorBuffer(IColorBuffer* dest, IColorBuffer* src)
{
	TransitionResource(dest, ResourceState::CopyDest, false);
	TransitionResource(src, ResourceState::CopySource, false);
	FlushResourceBarriers();

	ColorBuffer* destVK = (ColorBuffer*)dest;
	ColorBuffer* srcVK = (ColorBuffer*)src;

	VkImageCopy2 copyRegion{
		.sType = VK_STRUCTURE_TYPE_IMAGE_COPY_2,
		.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
		.srcOffset = { 0, 0, 0 },
		.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
		.dstOffset = { 0, 0, 0 },
		.extent = { (uint32_t)dest->GetWidth(), dest->GetHeight(), 1}
	};
	
	VkCopyImageInfo2 info{
		.sType = VK_STRUCTURE_TYPE_COPY_IMAGE_INFO_2,
		.srcImage = srcVK->GetImage(),
		.srcImageLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
		.dstImage = destVK->GetImage(),
		.dstImageLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		.regionCount = 1,
		.pRegions = &copyRegion
	};

	vkCmdCopyImage2(m_commandBuffer, &info);
}


void CommandContextVK::TransitionResource(IColorBuffer* colorBuffer, ResourceState newState, bool bFlushImmediate)
{
	BeginEvent("TransitionResource");

	ColorBuffer* colorBufferVK = (ColorBuffer*)colorBuffer;
	assert(colorBufferVK != nullptr);

	TextureBarrier barrier{
		.image				= colorBufferVK->GetImage(),
		.format				= FormatToVulkan(colorBuffer->GetFormat()),
		.imageAspect		= GetImageAspect(colorBuffer->GetFormat()),
		.beforeState		= colorBuffer->GetUsageState(),
		.afterState			= newState,
		.numMips			= colorBuffer->GetNumMips(),
		.mipLevel			= 0,
		.arraySizeOrDepth	= colorBuffer->GetArraySize(),
		.arraySlice			= 0,
		.bWholeTexture		= true
	};

	m_textureBarriers.push_back(barrier);

	colorBuffer->SetUsageState(newState);

	if (bFlushImmediate || GetPendingBarrierCount() >= 16)
	{
		FlushResourceBarriers();
	}

	EndEvent();
}


void CommandContextVK::TransitionResource(IDepthBuffer* depthBuffer, ResourceState newState, bool bFlushImmediate)
{
	BeginEvent("TransitionResource");

	DepthBuffer* depthBufferVK = (DepthBuffer*)depthBuffer;
	assert(depthBufferVK != nullptr);

	TextureBarrier barrier{
		.image				= depthBufferVK->GetImage(),
		.format				= FormatToVulkan(depthBuffer->GetFormat()),
		.imageAspect		= GetImageAspect(depthBuffer->GetFormat()),
		.beforeState		= depthBuffer->GetUsageState(),
		.afterState			= newState,
		.numMips			= depthBuffer->GetNumMips(),
		.mipLevel			= 0,
		.arraySizeOrDepth	= depthBuffer->GetArraySize(),
		.arraySlice			= 0,
		.bWholeTexture		= true
	};

	m_textureBarriers.push_back(barrier);

	depthBuffer->SetUsageState(newState);

	if (bFlushImmediate || GetPendingBarrierCount() >= 16)
	{
		FlushResourceBarriers();
	}

	EndEvent();
}


void CommandContextVK::TransitionResource(IGpuBuffer* gpuBuffer, ResourceState newState, bool bFlushImmediate)
{
	BeginEvent("TransitionResource");

	GpuBuffer* gpuBufferVK = (GpuBuffer*)gpuBuffer;
	assert(gpuBufferVK != nullptr);

	BufferBarrier barrier{
		.buffer			= gpuBufferVK->GetBuffer(),
		.beforeState	= gpuBuffer->GetUsageState(),
		.afterState		= newState,
		.size			= gpuBuffer->GetBufferSize()
	};

	m_bufferBarriers.push_back(barrier);

	gpuBuffer->SetUsageState(newState);

	if (bFlushImmediate || GetPendingBarrierCount() >= 16)
	{
		FlushResourceBarriers();
	}

	EndEvent();
}


void CommandContextVK::TransitionResource(ITexture* texture, ResourceState newState, bool bFlushImmediate)
{
	BeginEvent("TransitionResource");

	Texture* textureVK = (Texture*)texture;
	assert(textureVK != nullptr);

	const bool isVolume = texture->GetResourceType() == ResourceType::Texture3D;
	const uint32_t arraySizeOrDepth = isVolume ? 1 : (texture->GetArraySize() * texture->GetNumFaces());

	TextureBarrier barrier{
		.image				= textureVK->GetImage(),
		.format				= FormatToVulkan(texture->GetFormat()),
		.imageAspect		= GetImageAspect(texture->GetFormat()),
		.beforeState		= texture->GetUsageState(),
		.afterState			= newState,
		.numMips			= texture->GetNumMips(),
		.mipLevel			= 0,
		.arraySizeOrDepth	= arraySizeOrDepth,
		.arraySlice			= 0,
		.bWholeTexture		= true
	};

	m_textureBarriers.push_back(barrier);

	texture->SetUsageState(newState);

	if (bFlushImmediate || GetPendingBarrierCount() >= 16)
	{
		FlushResourceBarriers();
	}

	EndEvent();
}


void CommandContextVK::InsertUAVBarrier(const IColorBuffer* colorBuffer, bool bFlushImmediate)
{
	const ColorBuffer* colorBufferVK = (const ColorBuffer*)colorBuffer;
	assert(colorBufferVK != nullptr);

	TextureBarrier barrier{
		.image				= colorBufferVK->GetImage(),
		.format				= FormatToVulkan(colorBuffer->GetFormat()),
		.imageAspect		= GetImageAspect(colorBuffer->GetFormat()),
		.beforeState		= colorBuffer->GetUsageState(),
		.afterState			= colorBuffer->GetUsageState(),
		.numMips			= colorBuffer->GetNumMips(),
		.mipLevel			= 0,
		.arraySizeOrDepth	= colorBuffer->GetArraySize(),
		.arraySlice			= 0,
		.bWholeTexture		= true,
		.bUAVBarrier		= true
	};

	m_textureBarriers.push_back(barrier);

	if (bFlushImmediate || GetPendingBarrierCount() >= 16)
	{
		FlushResourceBarriers();
	}
}


void CommandContextVK::InsertUAVBarrier(const IGpuBuffer* gpuBuffer, bool bFlushImmediate)
{
	const GpuBuffer* gpuBufferVK = (const GpuBuffer*)gpuBuffer;
	assert(gpuBufferVK != nullptr);

	BufferBarrier barrier{
		.buffer			= gpuBufferVK->GetBuffer(),
		.beforeState	= gpuBuffer->GetUsageState(),
		.afterState		= gpuBuffer->GetUsageState(),
		.size			= gpuBuffer->GetBufferSize(),
		.bUAVBarrier	= true
	};

	m_bufferBarriers.push_back(barrier);

	if (bFlushImmediate || GetPendingBarrierCount() >= 16)
	{
		FlushResourceBarriers();
	}
}


void CommandContextVK::FlushResourceBarriers()
{
	for (const auto& barrier : m_textureBarriers)
	{
		// TODO: use named initializers
		VkImageSubresourceRange subresourceRange{};
		subresourceRange.aspectMask = barrier.imageAspect;
		subresourceRange.baseArrayLayer = barrier.arraySlice;
		subresourceRange.baseMipLevel = barrier.mipLevel;
		subresourceRange.layerCount = barrier.bWholeTexture ? VK_REMAINING_ARRAY_LAYERS : barrier.arraySizeOrDepth;
		subresourceRange.levelCount = barrier.bWholeTexture ? VK_REMAINING_MIP_LEVELS : barrier.numMips;

		// TODO: use named initializers
		VkImageMemoryBarrier2 vkBarrier{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
		vkBarrier.srcAccessMask = barrier.bUAVBarrier ? VK_ACCESS_2_SHADER_WRITE_BIT : GetAccessMask(barrier.beforeState);
		vkBarrier.dstAccessMask = barrier.bUAVBarrier ? VK_ACCESS_2_SHADER_READ_BIT : GetAccessMask(barrier.afterState);
		vkBarrier.srcStageMask = GetPipelineStage(barrier.beforeState);
		vkBarrier.dstStageMask = GetPipelineStage(barrier.afterState);

		// Only apply this hack on graphics queue
		if (m_commandListType == CommandListType::Graphics)
		{
			if (barrier.beforeState == ResourceState::Undefined)
			{
				// The first transition of a swapchain image must chain with the image-acquire semaphore
				// wait, which BeginFrame places at COLOR_ATTACHMENT_OUTPUT.  An empty srcStageMask would
				// let the layout transition run before the presentation engine releases the image.
				vkBarrier.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
			}
		}
		vkBarrier.oldLayout = GetImageLayout(barrier.beforeState);
		vkBarrier.newLayout = GetImageLayout(barrier.afterState);
		vkBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		vkBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		vkBarrier.image = barrier.image;
		vkBarrier.subresourceRange = subresourceRange;

		m_imageMemoryBarriers.push_back(vkBarrier);
	}	

	for (const auto& barrier : m_bufferBarriers)
	{
		// TODO: use named initializers
		VkBufferMemoryBarrier2 vkBarrier{ VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2 };
		vkBarrier.srcAccessMask = barrier.bUAVBarrier ? VK_ACCESS_2_SHADER_WRITE_BIT : GetAccessMask(barrier.beforeState);
		vkBarrier.dstAccessMask = barrier.bUAVBarrier ? VK_ACCESS_2_SHADER_READ_BIT : GetAccessMask(barrier.afterState);
		vkBarrier.srcStageMask = GetPipelineStage(barrier.beforeState);
		vkBarrier.dstStageMask = GetPipelineStage(barrier.afterState);
		vkBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		vkBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		vkBarrier.buffer = barrier.buffer;
		vkBarrier.offset = 0;
		vkBarrier.size = barrier.size;

		m_bufferMemoryBarriers.push_back(vkBarrier);
	}

	if (!m_imageMemoryBarriers.empty() || !m_bufferMemoryBarriers.empty())
	{
		VkDependencyInfo dependencyInfo{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
		dependencyInfo.imageMemoryBarrierCount = (uint32_t)m_imageMemoryBarriers.size();
		dependencyInfo.pImageMemoryBarriers = m_imageMemoryBarriers.data();
		dependencyInfo.bufferMemoryBarrierCount = (uint32_t)m_bufferMemoryBarriers.size();
		dependencyInfo.pBufferMemoryBarriers = m_bufferMemoryBarriers.data();

		vkCmdPipelineBarrier2(m_commandBuffer, &dependencyInfo);

		m_imageMemoryBarriers.clear();
		m_bufferMemoryBarriers.clear();
	}

	m_textureBarriers.clear();
	m_bufferBarriers.clear();
}


DynAlloc CommandContextVK::ReserveUploadMemory(size_t sizeInBytes)
{
	return m_cpuLinearAllocator.Allocate(sizeInBytes);
}


void CommandContextVK::ClearUAV(IGpuBuffer* gpuBuffer)
{
	GpuBuffer* gpuBufferVK = (GpuBuffer*)gpuBuffer;
	assert(gpuBufferVK != nullptr);

	uint32_t data = 0;
	vkCmdFillBuffer(m_commandBuffer, gpuBufferVK->GetBuffer(), 0, VK_WHOLE_SIZE, data);
}


void CommandContextVK::ClearColor(IColorBuffer* colorBuffer)
{
	ClearColor(colorBuffer, colorBuffer->GetClearColor());
}


void CommandContextVK::ClearColor(IColorBuffer* colorBuffer, Color clearColor)
{
	ResourceState oldState = colorBuffer->GetUsageState();

	TransitionResource(colorBuffer, ResourceState::CopyDest, true);

	VkClearColorValue colVal;
	colVal.float32[0] = clearColor.R();
	colVal.float32[1] = clearColor.G();
	colVal.float32[2] = clearColor.B();
	colVal.float32[3] = clearColor.A();

	VkImageSubresourceRange range{
		.aspectMask			= VK_IMAGE_ASPECT_COLOR_BIT,
		.baseMipLevel		= 0,
		.levelCount			= colorBuffer->GetNumMips(),
		.baseArrayLayer		= 0,
		.layerCount			= colorBuffer->GetArraySize()
	};

	ColorBuffer* colorBufferVK = (ColorBuffer*)colorBuffer;
	assert(colorBufferVK != nullptr);

	vkCmdClearColorImage(m_commandBuffer, colorBufferVK->GetImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &colVal, 1, &range);

	TransitionResource(colorBuffer, oldState, true);
}


void CommandContextVK::ClearDepth(IDepthBuffer* depthBuffer)
{
	ClearDepthAndStencil_Internal(depthBuffer, VK_IMAGE_ASPECT_DEPTH_BIT);
}


void CommandContextVK::ClearStencil(IDepthBuffer* depthBuffer)
{
	ClearDepthAndStencil_Internal(depthBuffer, VK_IMAGE_ASPECT_STENCIL_BIT);
}


void CommandContextVK::ClearDepthAndStencil(IDepthBuffer* depthBuffer)
{
	ClearDepthAndStencil_Internal(depthBuffer, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
}


void CommandContextVK::ClearDepthAndStencil_Internal(IDepthBuffer* depthBuffer, VkImageAspectFlags flags)
{
	ResourceState oldState = depthBuffer->GetUsageState();

	TransitionResource(depthBuffer, ResourceState::CopyDest, true);

	VkClearDepthStencilValue depthVal{
		.depth		= depthBuffer->GetClearDepth(),
		.stencil	= depthBuffer->GetClearStencil()
	};

	VkImageSubresourceRange range{
		.aspectMask			= flags,
		.baseMipLevel		= 0,
		.levelCount			= depthBuffer->GetNumMips(),
		.baseArrayLayer		= 0,
		.layerCount			= depthBuffer->GetArraySize()
	};

	DepthBuffer* depthBufferVK = (DepthBuffer*)depthBuffer;
	assert(depthBufferVK != nullptr);

	vkCmdClearDepthStencilImage(m_commandBuffer, depthBufferVK->GetImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &depthVal, 1, &range);

	TransitionResource(depthBuffer, oldState, true);
}


void CommandContextVK::BeginRendering(uint32_t width, uint32_t height)
{
	ResetRenderTargets();

	SetRenderingArea(width, height);

	BeginRenderingBlock();
}


void CommandContextVK::BeginRendering(const IColorBuffer* colorBuffer)
{
	ResetRenderTargets();

	const ColorBuffer* colorBufferVK = (const ColorBuffer*)colorBuffer;
	assert(colorBufferVK != nullptr);

	m_rtvs[0] = GetRenderingAttachmentInfo(*colorBufferVK);
	m_numRtvs = 1;
	m_rtvFormats[0] = FormatToVulkan(colorBuffer->GetFormat());

	SetRenderingArea(*colorBufferVK);

	BeginRenderingBlock();
}


void CommandContextVK::BeginRendering(const IColorBuffer* colorBuffer, const IDepthBuffer* depthBuffer, DepthStencilAspect depthStencilAspect)
{
	ResetRenderTargets();

	const ColorBuffer* colorBufferVK = (const ColorBuffer*)colorBuffer;
	assert(colorBufferVK != nullptr);

	const DepthBuffer* depthBufferVK = (const DepthBuffer*)depthBuffer;
	assert(depthBufferVK != nullptr);

	m_rtvs[0] = GetRenderingAttachmentInfo(*colorBufferVK);
	m_numRtvs = 1;
	m_rtvFormats[0] = FormatToVulkan(colorBuffer->GetFormat());

	m_dsv = GetRenderingAttachmentInfo(*depthBufferVK, depthStencilAspect);
	m_hasDsv = true;
	m_dsvFormat = FormatToVulkan(depthBuffer->GetFormat());

	SetRenderingArea(*colorBufferVK);
	SetRenderingArea(*depthBufferVK);

	BeginRenderingBlock();
}


void CommandContextVK::BeginRendering(const IDepthBuffer* depthBuffer, DepthStencilAspect depthStencilAspect)
{
	ResetRenderTargets();

	const DepthBuffer* depthBufferVK = (const DepthBuffer*)depthBuffer;
	assert(depthBufferVK != nullptr);

	m_dsv = GetRenderingAttachmentInfo(*depthBufferVK, depthStencilAspect);
	m_hasDsv = true;
	m_dsvFormat = FormatToVulkan(depthBuffer->GetFormat());

	SetRenderingArea(*depthBufferVK);

	BeginRenderingBlock();
}


void CommandContextVK::BeginRendering(std::span<const IColorBuffer*> colorBuffers)
{
	ResetRenderTargets();
	assert(colorBuffers.size() <= 8);

	uint32_t i = 0;
	for (const IColorBuffer* colorBuffer : colorBuffers)
	{
		const ColorBuffer* colorBufferVK = (const ColorBuffer*)colorBuffer;
		assert(colorBufferVK != nullptr);

		m_rtvs[i] = GetRenderingAttachmentInfo(*colorBufferVK);
		m_rtvFormats[i] = FormatToVulkan(colorBuffer->GetFormat());

		SetRenderingArea(*colorBufferVK);

		++i;
	}
	m_numRtvs = (uint32_t)colorBuffers.size();

	BeginRenderingBlock();
}


void CommandContextVK::BeginRendering(std::span<const IColorBuffer*> colorBuffers, const IDepthBuffer* depthBuffer, DepthStencilAspect depthStencilAspect)
{
	ResetRenderTargets();
	assert(colorBuffers.size() <= 8);

	uint32_t i = 0;
	for (const IColorBuffer* colorBuffer : colorBuffers)
	{
		const ColorBuffer* colorBufferVK = (const ColorBuffer*)colorBuffer;
		assert(colorBufferVK != nullptr);

		m_rtvs[i] = GetRenderingAttachmentInfo(*colorBufferVK);
		m_rtvFormats[i] = FormatToVulkan(colorBuffer->GetFormat());

		SetRenderingArea(*colorBufferVK);

		++i;
	}
	m_numRtvs = (uint32_t)colorBuffers.size();

	const DepthBuffer* depthBufferVK = (const DepthBuffer*)depthBuffer;
	assert(depthBufferVK != nullptr);

	m_dsv = GetRenderingAttachmentInfo(*depthBufferVK, depthStencilAspect);
	m_hasDsv = true;
	m_dsvFormat = FormatToVulkan(depthBuffer->GetFormat());

	SetRenderingArea(*depthBufferVK);

	BeginRenderingBlock();
}


void CommandContextVK::EndRendering()
{
	assert(m_isRendering);

	vkCmdEndRendering(m_commandBuffer);

	m_isRendering = false;
}


void CommandContextVK::BeginQuery(const IQueryHeap* queryHeap, uint32_t heapIndex)
{
	const QueryHeap* queryHeapVK = (const QueryHeap*)queryHeap;
	assert(queryHeapVK != nullptr);

	vkCmdBeginQuery(m_commandBuffer, queryHeapVK->GetQueryPool(), heapIndex, VK_FLAGS_NONE);
}


void CommandContextVK::EndQuery(const IQueryHeap* queryHeap, uint32_t heapIndex)
{
	const QueryHeap* queryHeapVK = (const QueryHeap*)queryHeap;
	assert(queryHeapVK != nullptr);

	vkCmdEndQuery(m_commandBuffer, queryHeapVK->GetQueryPool(), heapIndex);
}


void CommandContextVK::ResolveQueries(const IQueryHeap* queryHeap, uint32_t startIndex, uint32_t numQueries, const IGpuBuffer* destBuffer, uint64_t destBufferOffset)
{
	const QueryHeap* queryHeapVK = (const QueryHeap*)queryHeap;
	assert(queryHeapVK != nullptr);

	const GpuBuffer* destBufferVK = (const GpuBuffer*)destBuffer;
	assert(destBufferVK != nullptr);

	assert(!m_isRendering);

	size_t stride = sizeof(uint64_t);
	if (queryHeap->GetType() == QueryHeapType::PipelineStats)
	{
		stride = sizeof(PipelineStatistics);
	}

	vkCmdCopyQueryPoolResults(
		m_commandBuffer,
		queryHeapVK->GetQueryPool(),
		startIndex,
		numQueries,
		destBufferVK->GetBuffer(),
		destBufferOffset,
		stride,
		VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
}


void CommandContextVK::ResetQueries(const IQueryHeap* queryHeap, uint32_t startIndex, uint32_t numQueries)
{
	const QueryHeap* queryHeapVK = (const QueryHeap*)queryHeap;
	assert(queryHeapVK != nullptr);

	assert(!m_isRendering);

	vkCmdResetQueryPool(m_commandBuffer, queryHeapVK->GetQueryPool(), startIndex, numQueries);
}


void CommandContextVK::SetRootSignature(CommandListType type, const IRootSignature* rootSignature)
{
	assert(type == CommandListType::Graphics || type == CommandListType::Compute);

	const auto* rootSignatureVK = (const IRootSignatureVK*)rootSignature;
	assert(rootSignatureVK != nullptr);

	VkPipelineLayout pipelineLayout = m_useDescriptorHeaps ? VK_NULL_HANDLE : rootSignatureVK->GetPipelineLayout();

	if (type == CommandListType::Graphics)
	{
		m_computePipelineLayout = VK_NULL_HANDLE;
		m_computeRootSignature = nullptr;
		m_isComputeRootSignatureParsed = false;

		m_graphicsPipelineLayout = pipelineLayout;

		if (m_graphicsRootSignature != rootSignature)
		{
			m_graphicsRootSignature = rootSignature;
			m_isGraphicsRootSignatureParsed = false;
		}

		// Bind static samplers, if needed
		if (rootSignatureVK->GetDescriptorManagement() == DescriptorManagement::Buffer)
		{
			const auto bufferRootSignature = (BufferRootSignature*)rootSignatureVK;

			if (bufferRootSignature->HasStaticSamplers())
			{
				vkCmdBindDescriptorBufferEmbeddedSamplersEXT(
					m_commandBuffer,
					VK_PIPELINE_BIND_POINT_GRAPHICS,
					m_graphicsPipelineLayout,
					bufferRootSignature->GetStaticSamplerDescriptorSetIndex());
			}
		}
	}
	else
	{
		m_graphicsPipelineLayout = VK_NULL_HANDLE;
		m_graphicsRootSignature = nullptr;
		m_isGraphicsRootSignatureParsed = false;

		m_computePipelineLayout = pipelineLayout;

		if (m_computeRootSignature != rootSignature)
		{
			m_computeRootSignature = rootSignature;
			m_isComputeRootSignatureParsed = false;
		}

		// Bind static samplers, if needed
		if (rootSignatureVK->GetDescriptorManagement() == DescriptorManagement::Buffer)
		{
			const auto bufferRootSignature = (BufferRootSignature*)rootSignatureVK;

			if (bufferRootSignature->HasStaticSamplers())
			{
				vkCmdBindDescriptorBufferEmbeddedSamplersEXT(
					m_commandBuffer,
					VK_PIPELINE_BIND_POINT_COMPUTE,
					m_computePipelineLayout,
					bufferRootSignature->GetStaticSamplerDescriptorSetIndex());
			}
			}
	}

	const uint32_t numRootParameters = rootSignature->GetNumRootParameters();
	for (uint32_t i = 0; i < numRootParameters; ++i)
	{
		const auto& rootParameter = rootSignature->GetRootParameter(i);
		// TODO: Store this in the RootSignatureManager so we don't have to do this conversion every frame.
		m_shaderStages[i] = ShaderStageToVulkan(rootParameter.shaderVisibility);
	}

	// Push data
	if (rootSignatureVK->GetDescriptorManagement() == DescriptorManagement::Heap)
	{
		const auto heapRootSignature = (HeapRootSignature*)rootSignatureVK;

		m_pushDataCurrentSize = heapRootSignature->GetPushDataSize();
		m_pushDataDirty = false;
	}
}


void CommandContextVK::SetGraphicsPipeline(const IGraphicsPipeline* graphicsPipeline)
{
	m_computePipelineLayout = VK_NULL_HANDLE;

	const GraphicsPipeline* graphicsPipelineVK = (const GraphicsPipeline*)graphicsPipeline;
	assert(graphicsPipelineVK != nullptr);

	VkPipeline vkPipeline = graphicsPipelineVK->GetPipelineState();

	if (vkPipeline != m_graphicsPipeline)
	{
		m_graphicsPipeline = vkPipeline;
		vkCmdBindPipeline(m_commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, vkPipeline);
	}

	SetPrimitiveTopology(graphicsPipeline->GetPrimitiveTopology());

	m_isRayTracingPipelineBound = false;
}


void CommandContextVK::SetComputePipeline(const IComputePipeline* computePipeline)
{
	m_graphicsPipelineLayout = VK_NULL_HANDLE;

	const ComputePipeline* computePipelineVK = (const ComputePipeline*)computePipeline;
	assert(computePipelineVK != nullptr);

	VkPipeline vkPipeline = computePipelineVK->GetPipelineState();

	if (vkPipeline != m_computePipeline)
	{
		m_computePipeline = vkPipeline;
		vkCmdBindPipeline(m_commandBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, vkPipeline);
	}

	m_isRayTracingPipelineBound = false;
}


void CommandContextVK::SetMeshletPipeline(const IMeshletPipeline* meshletPipeline)
{
	m_computePipelineLayout = VK_NULL_HANDLE;

	const MeshletPipeline* meshletPipelineVK = (const MeshletPipeline*)meshletPipeline;
	assert(meshletPipelineVK != nullptr);

	VkPipeline vkPipeline = meshletPipelineVK->GetPipelineState();

	if (vkPipeline != m_graphicsPipeline)
	{
		m_graphicsPipeline = vkPipeline;
		vkCmdBindPipeline(m_commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, vkPipeline);
	}

	m_isRayTracingPipelineBound = false;
}


void CommandContextVK::SetRayTracingPipeline(const IRayTracingPipeline* rayTracingPipeline)
{
	RayTracingPipeline* rayTracingPipelineVK = (RayTracingPipeline*)rayTracingPipeline;

	vkCmdBindPipeline(m_commandBuffer, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, rayTracingPipelineVK->GetPipeline());

	m_isRayTracingPipelineBound = true;
}


void CommandContextVK::SetViewport(float x, float y, float w, float h, float minDepth, float maxDepth)
{
	VkViewport viewport{
		.x			= x,
		.y			= h,
		.width		= w,
		.height		= -h,
		.minDepth	= minDepth,
		.maxDepth	= maxDepth
	};
	
	vkCmdSetViewport(m_commandBuffer, 0, 1, &viewport);
}


void CommandContextVK::SetScissor(uint32_t left, uint32_t top, uint32_t right, uint32_t bottom)
{
	VkRect2D scissor{};
	scissor.extent.width = right - left;
	scissor.extent.height = bottom - top;
	scissor.offset.x = static_cast<int32_t>(left);
	scissor.offset.y = static_cast<int32_t>(top);
	vkCmdSetScissor(m_commandBuffer, 0, 1, &scissor);
}


void CommandContextVK::SetStencilRef(uint32_t stencilRef)
{
	vkCmdSetStencilReference(m_commandBuffer, VK_STENCIL_FRONT_AND_BACK, stencilRef);
}


void CommandContextVK::SetBlendFactor(Color blendFactor)
{
	vkCmdSetBlendConstants(m_commandBuffer, blendFactor.GetPtr());
}


void CommandContextVK::SetPrimitiveTopology(PrimitiveTopology topology)
{
	const auto vkTopology = PrimitiveTopologyToVulkan(topology);
	if (m_primitiveTopology != vkTopology)
	{
		vkCmdSetPrimitiveTopology(m_commandBuffer, vkTopology);
		m_primitiveTopology = vkTopology;
	}
}


void CommandContextVK::SetDepthBias(float depthBiasConstantFactor, float depthBiasClamp, float depthBiasSlopeFactor)
{
	vkCmdSetDepthBias(m_commandBuffer, depthBiasConstantFactor, depthBiasClamp, depthBiasSlopeFactor);
}


void CommandContextVK::SetShadingRate(ShadingRate shadingRate, const ShadingRateCombiner shadingRateCombiners[2])
{
	const VkExtent2D shadingRateVK = ShadingRateToVulkan(shadingRate);
	VkFragmentShadingRateCombinerOpKHR shadingRateCombinersVK[2];
	shadingRateCombinersVK[0] = ShadingRateCombinerToVulkan(shadingRateCombiners[0]);
	shadingRateCombinersVK[1] = ShadingRateCombinerToVulkan(shadingRateCombiners[1]);
	vkCmdSetFragmentShadingRateKHR(m_commandBuffer, &shadingRateVK, shadingRateCombinersVK);
}


void CommandContextVK::BindDescriptorHeap(IDescriptorHeap* descriptorHeap)
{
	IDescriptorHeapVK* descriptorHeapVK = (IDescriptorHeapVK*)descriptorHeap;
	const auto descriptorManagement = descriptorHeapVK->GetDescriptorManagement();

	if (descriptorManagement == DescriptorManagement::Heap)
	{
		DescriptorHeapType types[] = { DescriptorHeapType::Resource, DescriptorHeapType::Sampler };
		VkBindHeapInfoEXT bindInfos[] = {
			descriptorHeapVK->GetBindInfo(types[0]),
			descriptorHeapVK->GetBindInfo(types[1])
		};

		SetDescriptorHeaps(types, bindInfos);
	}
	else
	{
		DescriptorHeapType types[] = { DescriptorHeapType::Resource, DescriptorHeapType::Sampler };
		VkBuffer buffers[] = { 
			descriptorHeapVK->GetBuffer(types[0]),
			descriptorHeapVK->GetBuffer(types[1])
		};

		SetDescriptorBuffers(types, buffers);
	}
}


void CommandContextVK::SetConstantArray(CommandListType type, uint32_t rootIndex, uint32_t numConstants, const void* constants, uint32_t offset)
{
	const uint32_t offsetInBytes = offset * sizeof(DWORD);
	const uint32_t sizeInBytes = numConstants * sizeof(DWORD);

	SetPushDataOrPushConstants(type, rootIndex, offsetInBytes, constants, sizeInBytes);
}


void CommandContextVK::SetConstant(CommandListType type, uint32_t rootIndex, uint32_t offset, DWParam val)
{
	uint32_t v = val.u_value;
	const uint32_t offsetInBytes = offset * sizeof(uint32_t);
	const uint32_t sizeInBytes = sizeof(uint32_t);

	SetPushDataOrPushConstants(type, rootIndex, offsetInBytes, &v, sizeInBytes);
}


void CommandContextVK::SetConstants(CommandListType type, uint32_t rootIndex, DWParam x)
{
	uint32_t v = x.u_value;
	const uint32_t offsetInBytes = 0;
	const uint32_t sizeInBytes = sizeof(uint32_t);

	SetPushDataOrPushConstants(type, rootIndex, offsetInBytes, &v, sizeInBytes);
}


void CommandContextVK::SetConstants(CommandListType type, uint32_t rootIndex, DWParam x, DWParam y)
{
	uint32_t val[] = { x.u_value, y.u_value };
	const uint32_t offsetInBytes = 0;
	const uint32_t sizeInBytes = 2 * sizeof(uint32_t);

	SetPushDataOrPushConstants(type, rootIndex, offsetInBytes, &val, sizeInBytes);
}


void CommandContextVK::SetConstants(CommandListType type, uint32_t rootIndex, DWParam x, DWParam y, DWParam z)
{
	uint32_t val[] = { x.u_value, y.u_value, z.u_value };
	const uint32_t offsetInBytes = 0;
	const uint32_t sizeInBytes = 3 * sizeof(uint32_t);

	SetPushDataOrPushConstants(type, rootIndex, offsetInBytes, &val, sizeInBytes);
}


void CommandContextVK::SetConstants(CommandListType type, uint32_t rootIndex, DWParam x, DWParam y, DWParam z, DWParam w)
{
	uint32_t val[] = { x.u_value, y.u_value, z.u_value, w.u_value };
	const uint32_t offsetInBytes = 0;
	const uint32_t sizeInBytes = 4 * sizeof(uint32_t);

	SetPushDataOrPushConstants(type, rootIndex, offsetInBytes, &val, sizeInBytes);
}


void CommandContextVK::SetRootCBV(CommandListType type, uint32_t rootIndex, const IGpuBuffer* gpuBuffer, size_t offsetInBytes)
{
	const auto* gpuBufferVK = (const GpuBuffer*)gpuBuffer;
	assert(gpuBufferVK != nullptr);

	const auto* rootSignature = GetRootSignature(type);
	const auto* rootSignatureVK = (IRootSignatureVK*)rootSignature;

	FlushResourceBarriers();

	if (m_useDescriptorHeaps)
	{
		assert(rootSignatureVK->GetDescriptorManagement() == DescriptorManagement::Heap);
		const auto* heapRootSignature = (HeapRootSignature*)rootSignatureVK;

		SetRootBufferForDescriptorHeap(heapRootSignature, rootIndex, gpuBufferVK, offsetInBytes);
	}
	else
	{
		assert(rootSignatureVK->GetDescriptorManagement() == DescriptorManagement::Buffer);
		const auto* bufferRootSignature = (BufferRootSignature*)rootSignatureVK;

		SetRootBufferForDescriptorBuffer(type, bufferRootSignature, rootIndex, gpuBufferVK, offsetInBytes);
	}
}


void CommandContextVK::SetRootSRV(CommandListType type, uint32_t rootIndex, const IGpuBuffer* gpuBuffer, size_t offsetInBytes)
{
	const GpuBuffer* gpuBufferVK = (const GpuBuffer*)gpuBuffer;
	assert(gpuBufferVK != nullptr);

	const auto* rootSignature = GetRootSignature(type);
	const auto* rootSignatureVK = (IRootSignatureVK*)rootSignature;

	FlushResourceBarriers();

	if (m_useDescriptorHeaps)
	{
		assert(rootSignatureVK->GetDescriptorManagement() == DescriptorManagement::Heap);
		const auto* heapRootSignature = (HeapRootSignature*)rootSignatureVK;

		SetRootBufferForDescriptorHeap(heapRootSignature, rootIndex, gpuBufferVK, offsetInBytes);
	}
	else
	{
		assert(rootSignatureVK->GetDescriptorManagement() == DescriptorManagement::Buffer);
		const auto* bufferRootSignature = (BufferRootSignature*)rootSignatureVK;

		SetRootBufferForDescriptorBuffer(type, bufferRootSignature, rootIndex, gpuBufferVK, offsetInBytes);
	}
}


void CommandContextVK::SetRootUAV(CommandListType type, uint32_t rootIndex, const IGpuBuffer* gpuBuffer, size_t offsetInBytes)
{
	const GpuBuffer* gpuBufferVK = (const GpuBuffer*)gpuBuffer;
	assert(gpuBufferVK != nullptr);

	const auto* rootSignature = GetRootSignature(type);
	const auto* rootSignatureVK = (IRootSignatureVK*)rootSignature;

	FlushResourceBarriers();

	if (m_useDescriptorHeaps)
	{
		assert(rootSignatureVK->GetDescriptorManagement() == DescriptorManagement::Heap);
		const auto* heapRootSignature = (HeapRootSignature*)rootSignatureVK;

		SetRootBufferForDescriptorHeap(heapRootSignature, rootIndex, gpuBufferVK, offsetInBytes);
	}
	else
	{
		assert(rootSignatureVK->GetDescriptorManagement() == DescriptorManagement::Buffer);
		const auto* bufferRootSignature = (BufferRootSignature*)rootSignatureVK;

		SetRootBufferForDescriptorBuffer(type, bufferRootSignature, rootIndex, gpuBufferVK, offsetInBytes);
	}
}


void CommandContextVK::SetDescriptors(CommandListType type, uint32_t rootIndex, IDescriptorSet* descriptorSet)
{
	SetDescriptors_Internal(type, rootIndex, descriptorSet);
}


void CommandContextVK::SetResources(CommandListType type, ResourceSet& resourceSet)
{
	BeginEvent("SetResources");

	const uint32_t numDescriptorSets = resourceSet.GetNumDescriptorSets();
	for (uint32_t i = 0; i < numDescriptorSets; ++i)
	{
		// Skip null entries, which are for root constants or buffers
		if (resourceSet[i] == nullptr)
		{
			continue;
		}

		SetDescriptors_Internal(type, i, resourceSet[i].get());
	}

	EndEvent();
}


void CommandContextVK::SetSRV(CommandListType type, uint32_t rootIndex, uint32_t srvRegister, const IColorBuffer* colorBuffer)
{
	SetDynamicDescriptor(type, rootIndex, DescriptorRegisterType::SRV, srvRegister, colorBuffer->GetSrvDescriptor());
}


void CommandContextVK::SetSRV(CommandListType type, uint32_t rootIndex, uint32_t srvRegister, const IDepthBuffer* depthBuffer, bool depthSrv)
{
	SetDynamicDescriptor(type, rootIndex, DescriptorRegisterType::SRV, srvRegister, depthBuffer->GetSrvDescriptor(depthSrv));
}


void CommandContextVK::SetSRV(CommandListType type, uint32_t rootIndex, uint32_t srvRegister, const IGpuBuffer* gpuBuffer)
{
	SetDynamicDescriptor(type, rootIndex, DescriptorRegisterType::SRV, srvRegister, gpuBuffer->GetSrvDescriptor());
}


void CommandContextVK::SetSRV(CommandListType type, uint32_t rootIndex, uint32_t srvRegister, const ITexture* texture)
{
	SetDynamicDescriptor(type, rootIndex, DescriptorRegisterType::SRV, srvRegister, texture->GetDescriptor());
}


void CommandContextVK::SetUAV(CommandListType type, uint32_t rootIndex, uint32_t uavRegister, const IColorBuffer* colorBuffer)
{
	SetDynamicDescriptor(type, rootIndex, DescriptorRegisterType::UAV, uavRegister, colorBuffer->GetUavDescriptor());
}


void CommandContextVK::SetUAV(CommandListType type, uint32_t rootIndex, uint32_t uavRegister, const IDepthBuffer* depthBuffer)
{
	assert_msg(false, "Depth UAVs not yet supported");
}


void CommandContextVK::SetUAV(CommandListType type, uint32_t rootIndex, uint32_t uavRegister, const IGpuBuffer* gpuBuffer)
{
	SetDynamicDescriptor(type, rootIndex, DescriptorRegisterType::UAV, uavRegister, gpuBuffer->GetUavDescriptor());
}


void CommandContextVK::SetCBV(CommandListType type, uint32_t rootIndex, uint32_t cbvRegister, const IGpuBuffer* gpuBuffer)
{
	SetDynamicDescriptor(type, rootIndex, DescriptorRegisterType::CBV, cbvRegister, gpuBuffer->GetCbvDescriptor());
}


void CommandContextVK::SetSampler(CommandListType type, uint32_t rootIndex, uint32_t samplerRegister, const ISampler* sampler)
{
	SetDynamicDescriptor(type, rootIndex, DescriptorRegisterType::Sampler, samplerRegister, sampler->GetDescriptor());
}


void CommandContextVK::SetIndexBuffer(const IGpuBuffer* gpuBuffer)
{
	const bool is16Bit = gpuBuffer->GetElementSize() == sizeof(uint16_t);
	const VkIndexType indexType = is16Bit ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;

	if (m_useDeviceAddressCommands)
	{
		const GpuBuffer* gpuBufferVK = (const GpuBuffer*)gpuBuffer;

		VkAddressCommandFlagsKHR flags = VK_ADDRESS_COMMAND_FULLY_BOUND_BIT_KHR;
		if (gpuBufferVK->IsStorageBuffer())
		{
			flags |= VK_ADDRESS_COMMAND_STORAGE_BUFFER_USAGE_BIT_KHR;
		}

		VkBindIndexBuffer3InfoKHR info{
			.sType			= VK_STRUCTURE_TYPE_BIND_INDEX_BUFFER_3_INFO_KHR,
			.pNext			= nullptr,
			.addressRange	= { .address = gpuBuffer->GetGpuAddress(), .size = gpuBuffer->GetBufferSize() },
			.addressFlags	= flags,
			.indexType		= indexType
		};

		vkCmdBindIndexBuffer3KHR(m_commandBuffer, &info);
	}
	else
	{
		const GpuBuffer* gpuBufferVK = (const GpuBuffer*)gpuBuffer;
		assert(gpuBufferVK != nullptr);

		vkCmdBindIndexBuffer(m_commandBuffer, gpuBufferVK->GetBuffer(), 0, indexType);
	}
}


void CommandContextVK::SetVertexBuffer(uint32_t slot, const IGpuBuffer* gpuBuffer)
{
	if (m_useDeviceAddressCommands)
	{
		const GpuBuffer* gpuBufferVK = (const GpuBuffer*)gpuBuffer;

		VkAddressCommandFlagsKHR flags = VK_ADDRESS_COMMAND_FULLY_BOUND_BIT_KHR;
		if (gpuBufferVK->IsStorageBuffer())
		{
			flags |= VK_ADDRESS_COMMAND_STORAGE_BUFFER_USAGE_BIT_KHR;
		}

		VkBindVertexBuffer3InfoKHR info{
			.sType			= VK_STRUCTURE_TYPE_BIND_VERTEX_BUFFER_3_INFO_KHR,
			.pNext			= nullptr,
			.setStride		= VK_FALSE,
			.addressRange	= { .address = gpuBuffer->GetGpuAddress(), .size = gpuBuffer->GetBufferSize() },
			.addressFlags	= flags
		};

		vkCmdBindVertexBuffers3KHR(m_commandBuffer, slot, 1, &info);
	}
	else
	{
		const GpuBuffer* gpuBufferVK = (const GpuBuffer*)gpuBuffer;
		assert(gpuBufferVK != nullptr);

		VkDeviceSize offsets[1] = { 0 };
		VkBuffer buffers[1] = { gpuBufferVK->GetBuffer() };
		vkCmdBindVertexBuffers(m_commandBuffer, slot, 1, buffers, offsets);
	}
}


void CommandContextVK::SetDynamicVertexBuffer(uint32_t slot, size_t numVertices, size_t vertexStride, DynAlloc dynAlloc)
{
	VkDeviceSize offsets[1] = { dynAlloc.offset };
	VkBuffer buffers[1] = { reinterpret_cast<VkBuffer>(dynAlloc.resource) };
	vkCmdBindVertexBuffers(m_commandBuffer, slot, 1, buffers, offsets);
}


void CommandContextVK::SetDynamicVertexBuffer(uint32_t slot, size_t numVertices, size_t vertexStride, const void* data)
{
	const size_t sizeInBytes = numVertices * vertexStride;

	DynAlloc dynAlloc = ReserveUploadMemory(sizeInBytes);

	memcpy(dynAlloc.dataPtr, data, sizeInBytes);

	VkDeviceSize offsets[1] = { 0 };
	VkBuffer buffers[1] = { reinterpret_cast<VkBuffer>(dynAlloc.gpuAddress) };
	vkCmdBindVertexBuffers(m_commandBuffer, slot, 1, buffers, offsets);
}


void CommandContextVK::SetDynamicIndexBuffer(uint32_t indexCount, bool indexSize16Bit, DynAlloc dynAlloc)
{
	const VkIndexType indexType = indexSize16Bit ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
	VkDeviceSize offset{ dynAlloc.offset };
	vkCmdBindIndexBuffer(m_commandBuffer, reinterpret_cast<VkBuffer>(dynAlloc.resource), offset, indexType);
}


void CommandContextVK::SetDynamicIndexBuffer(uint32_t indexCount, bool indexSize16Bit, const void* data)
{
	const size_t elementSize = indexSize16Bit ? sizeof(uint16_t) : sizeof(uint32_t);
	const size_t sizeInBytes = indexCount * elementSize;

	DynAlloc dynAlloc = ReserveUploadMemory(sizeInBytes);

	memcpy(dynAlloc.dataPtr, data, sizeInBytes);

	const VkIndexType indexType = indexSize16Bit ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
	VkDeviceSize offset{ 0 };
	vkCmdBindIndexBuffer(m_commandBuffer, reinterpret_cast<VkBuffer>(dynAlloc.gpuAddress), offset, indexType);
}


void CommandContextVK::DrawInstanced(uint32_t vertexCountPerInstance, uint32_t instanceCount,
	uint32_t startVertexLocation, uint32_t startInstanceLocation)
{
	PreDraw();

	vkCmdDraw(m_commandBuffer, vertexCountPerInstance, instanceCount, startVertexLocation, startInstanceLocation);
}


void CommandContextVK::DrawIndexedInstanced(uint32_t indexCountPerInstance, uint32_t instanceCount, uint32_t startIndexLocation,
	int32_t baseVertexLocation, uint32_t startInstanceLocation)
{
	PreDraw();

	vkCmdDrawIndexed(m_commandBuffer, indexCountPerInstance, instanceCount, startIndexLocation, baseVertexLocation, startInstanceLocation);
}


void CommandContextVK::DrawIndirect(const IGpuBuffer* argumentBuffer, uint64_t argumentBufferOffset)
{
	assert(argumentBuffer->GetResourceType() == ResourceType::IndirectArgsBuffer);
	assert(argumentBuffer->GetElementSize() == sizeof(VkDrawIndirectCommand));

	const GpuBuffer* argumentBufferVK = (const GpuBuffer*)argumentBuffer;
	assert(argumentBufferVK != nullptr);

	PreDraw();

	// TODO: support multi-draw indirect	
	vkCmdDrawIndexedIndirect(
		m_commandBuffer, 
		argumentBufferVK->GetBuffer(), 
		argumentBufferOffset, 
		1, 
		(uint32_t)argumentBuffer->GetElementSize());
}


void CommandContextVK::DrawIndexedIndirect(const IGpuBuffer* argumentBuffer, uint64_t argumentBufferOffset)
{
	assert(argumentBuffer->GetResourceType() == ResourceType::IndirectArgsBuffer);
	assert(argumentBuffer->GetElementSize() == sizeof(VkDrawIndexedIndirectCommand));

	const GpuBuffer* argumentBufferVK = (const GpuBuffer*)argumentBuffer;
	assert(argumentBufferVK != nullptr);

	PreDraw();

	// TODO: support multi-draw indirect
	vkCmdDrawIndexedIndirect(
		m_commandBuffer,
		argumentBufferVK->GetBuffer(),
		argumentBufferOffset,
		1,
		(uint32_t)argumentBuffer->GetElementSize());
}


void CommandContextVK::DispatchMesh(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ)
{
	PreDraw();

	vkCmdDrawMeshTasksEXT(m_commandBuffer, groupCountX, groupCountY, groupCountZ);
}


void CommandContextVK::DispatchRays(ShaderBindingTable* shaderBindingTable, uint32_t width, uint32_t height, uint32_t depth)
{
	PreDispatch();

	SBTBuffer rayGenBuffer = shaderBindingTable->GetRayGenBuffer();
	SBTBuffer missBuffer = shaderBindingTable->GetMissBuffer();
	SBTBuffer hitGroupBuffer = shaderBindingTable->GetHitGroupBuffer();
	SBTBuffer callableBuffer = shaderBindingTable->GetCallableBuffer();

	VkStridedDeviceAddressRegionKHR raygenShaderSbtEntry{ rayGenBuffer.bufferAddress, rayGenBuffer.stride, rayGenBuffer.size };
	VkStridedDeviceAddressRegionKHR missShaderSbtEntry{ missBuffer.bufferAddress, missBuffer.stride, missBuffer.size };
	VkStridedDeviceAddressRegionKHR hitShaderSbtEntry{ hitGroupBuffer.bufferAddress, hitGroupBuffer.stride, hitGroupBuffer.size };
	VkStridedDeviceAddressRegionKHR callableShaderSbtEntry{ callableBuffer.bufferAddress, callableBuffer.stride, callableBuffer.size };

	vkCmdTraceRaysKHR(
		m_commandBuffer,
		&raygenShaderSbtEntry,
		&missShaderSbtEntry,
		&hitShaderSbtEntry,
		&callableShaderSbtEntry,
		width,
		height,
		1);
}


void CommandContextVK::Resolve(const IColorBuffer* srcBuffer, const IColorBuffer* destBuffer, Format format)
{
	const ColorBuffer* srcBufferVK = (const ColorBuffer*)srcBuffer;
	assert(srcBufferVK != nullptr);

	const ColorBuffer* destBufferVK = (const ColorBuffer*)destBuffer;
	assert(destBufferVK != nullptr);

	FlushResourceBarriers();

	VkImageResolve2 resolve{
		.sType			= VK_STRUCTURE_TYPE_IMAGE_RESOLVE_2,
		.pNext			= nullptr,
		.srcSubresource = {
			.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
			.mipLevel = 0,
			.baseArrayLayer = 0,
			.layerCount = srcBuffer->GetArraySize()
			},
		.srcOffset		= { .x = 0, .y = 0, .z = 0 },
		.dstSubresource = {
			.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
			.mipLevel = 0,
			.baseArrayLayer = 0,
			.layerCount = destBuffer->GetArraySize()
			},
		.dstOffset		= { .x = 0, .y = 0, .z = 0 },
		.extent			= { .width = (uint32_t)destBuffer->GetWidth(), .height = destBuffer->GetHeight(), .depth = 1 }
	};

	VkResolveImageInfo2 info{
		.sType				= VK_STRUCTURE_TYPE_RESOLVE_IMAGE_INFO_2,
		.pNext				= nullptr,
		.srcImage			= srcBufferVK->GetImage(),
		.srcImageLayout		= VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
		.dstImage			= destBufferVK->GetImage(),
		.dstImageLayout		= VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		.regionCount		= 1,
		.pRegions			= &resolve
	};

	vkCmdResolveImage2(m_commandBuffer, &info);
}


void CommandContextVK::Dispatch(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ)
{
	PreDispatch();
	
	vkCmdDispatch(m_commandBuffer, groupCountX, groupCountY, groupCountZ);
}


void CommandContextVK::Dispatch1D(uint32_t threadCountX, uint32_t groupSizeX)
{
	Dispatch(Math::DivideByMultiple(threadCountX, groupSizeX), 1, 1);
}


void CommandContextVK::Dispatch2D(uint32_t threadCountX, uint32_t threadCountY, uint32_t groupSizeX, uint32_t groupSizeY)
{
	Dispatch(
		Math::DivideByMultiple(threadCountX, groupSizeX),
		Math::DivideByMultiple(threadCountY, groupSizeY), 1);
}


void CommandContextVK::Dispatch3D(uint32_t threadCountX, uint32_t threadCountY, uint32_t threadCountZ, uint32_t groupSizeX, uint32_t groupSizeY, uint32_t groupSizeZ)
{
	Dispatch(
		Math::DivideByMultiple(threadCountX, groupSizeX),
		Math::DivideByMultiple(threadCountY, groupSizeY),
		Math::DivideByMultiple(threadCountZ, groupSizeZ));
}


void CommandContextVK::DispatchIndirect(const IGpuBuffer* argumentBuffer, uint64_t argumentBufferOffset)
{
	assert(argumentBuffer->GetResourceType() == ResourceType::IndirectArgsBuffer);
	assert(argumentBuffer->GetElementSize() == sizeof(VkDispatchIndirectCommand));

	const GpuBuffer* argumentBufferVK = (const GpuBuffer*)argumentBuffer;
	assert(argumentBufferVK != nullptr);

	PreDispatch();

	vkCmdDispatchIndirect(m_commandBuffer, argumentBufferVK->GetBuffer(), argumentBufferOffset);
}


static bool UseSeparateDynamicDescriptorBufferSlots()
{
	// The dynamic descriptor buffers get their own binding slots (2 and 3) if the device can bind two
	// resource and two sampler descriptor buffers at once.  Otherwise they share slots 0 and 1 with the
	// application's descriptor buffers, and binding one displaces the other.
	static const bool separateSlots = []()
	{
			const auto& caps = GetVulkanDevice()->GetDeviceCaps().descriptorBuffer;
			return caps.maxResourceDescriptorBufferBindings >= 2 &&
				caps.maxSamplerDescriptorBufferBindings >= 2 &&
				caps.maxDescriptorBufferBindings >= 4;
		}();

	return separateSlots;
}


uint32_t CommandContextVK::GetDynamicDescriptorBufferSlot(DescriptorHeapType bufferType)
{
	const uint32_t firstSlot = UseSeparateDynamicDescriptorBufferSlots() ? 2 : 0;
	return firstSlot + (uint32_t)bufferType;
}


void CommandContextVK::SetDynamicDescriptorBuffer(uint32_t slot, VkBuffer descriptorBuffer)
{
	assert(slot < MaxDescriptorBufferSlots);

	if (m_currentDescriptorBuffers[slot] != descriptorBuffer)
	{
		m_currentDescriptorBuffers[slot] = descriptorBuffer;
		BindDescriptorBuffers();
	}
}


void CommandContextVK::SetDescriptorBuffers(std::span<DescriptorHeapType> bufferTypes, std::span<VkBuffer> buffers)
{
	bool anyChanged = false;

	assert(bufferTypes.size() == buffers.size());

	for (size_t i = 0; i < buffers.size(); ++i)
	{
		// The application's descriptor buffers use slots 0 (resource) and 1 (sampler)
		const uint32_t slot = (uint32_t)bufferTypes[i];

		if (m_currentDescriptorBuffers[slot] != buffers[i])
		{
			m_currentDescriptorBuffers[slot] = buffers[i];
			anyChanged = true;
		}
	}

	if (anyChanged)
	{
		BindDescriptorBuffers();

		// If the dynamic descriptor buffers share slots with the application's, their sets now point
		// into the wrong buffer
		if (!UseSeparateDynamicDescriptorBufferSlots())
		{
			m_dynamicResourceDescriptorBuffer.UnbindAllValid();
			m_dynamicSamplerDescriptorBuffer.UnbindAllValid();
		}
	}
}


void CommandContextVK::SetDescriptorHeap(DescriptorHeapType type, VkBindHeapInfoEXT bindInfo)
{
	const uint32_t index = (uint32_t)type;

	if (!Compare(m_currentDescriptorHeapBindings[index], bindInfo))
	{
		m_currentDescriptorHeapBindings[index] = bindInfo;
		BindDescriptorHeaps(type == DescriptorHeapType::Resource, type == DescriptorHeapType::Sampler);
	}
}


void CommandContextVK::SetDescriptorHeaps(std::span<DescriptorHeapType> types, std::span<VkBindHeapInfoEXT> bindInfos)
{
	bool changed[2] = { false, false };

	assert(types.size() == bindInfos.size());

	for (size_t i = 0; i < bindInfos.size(); ++i)
	{
		const uint32_t index = (uint32_t)types[i];

		if (!Compare(m_currentDescriptorHeapBindings[index], bindInfos[i]))
		{
			m_currentDescriptorHeapBindings[index] = bindInfos[i];
			changed[index] = true;
		}
	}

	// Only rebind heaps that changed; binding a heap can be expensive on some implementations
	if (changed[0] || changed[1])
	{
		BindDescriptorHeaps(changed[0], changed[1]);
	}
}


bool CommandContextVK::IsDescriptorHeapBound(const IDescriptorHeapVK* descriptorHeap) const
{
	return Compare(m_currentDescriptorHeapBindings[0], descriptorHeap->GetBindInfo(DescriptorHeapType::Resource)) &&
		Compare(m_currentDescriptorHeapBindings[1], descriptorHeap->GetBindInfo(DescriptorHeapType::Sampler));
}


void CommandContextVK::InitializeBuffer_Internal(IGpuBuffer* destBuffer, const void* bufferData, size_t numBytes, size_t offset)
{
	DynAlloc dynAlloc = ReserveUploadMemory(numBytes);

	if (Math::IsAligned(dynAlloc.dataPtr, 16) && Math::IsAligned(bufferData, 16))
	{
		SIMDMemCopy(dynAlloc.dataPtr, bufferData, Math::DivideByMultiple(numBytes, 16));
	}
	else
	{
		memcpy(dynAlloc.dataPtr, bufferData, numBytes);
	}

	// Copy from the upload buffer to the destination buffer
	TransitionResource(destBuffer, ResourceState::CopyDest, true);

	GpuBuffer* destBufferVK = (GpuBuffer*)destBuffer;
	assert(destBufferVK != nullptr);

	VkBufferCopy2 copyRegion{ 
		.sType		= VK_STRUCTURE_TYPE_BUFFER_COPY_2,
		.pNext		= nullptr,
		.srcOffset	= 0,
		.dstOffset	= 0,
		.size		= numBytes 
	};
	
	VkCopyBufferInfo2 info{
		.sType			= VK_STRUCTURE_TYPE_COPY_BUFFER_INFO_2,
		.pNext			= nullptr,
		.srcBuffer		= reinterpret_cast<VkBuffer>(dynAlloc.resource),
		.dstBuffer		= destBufferVK->GetBuffer(),
		.regionCount	= 1,
		.pRegions		= &copyRegion
	};

	vkCmdCopyBuffer2(m_commandBuffer, &info);

	TransitionResource(destBuffer, ResourceState::GenericRead, true);
}


void CommandContextVK::InitializeTexture_Internal(ITexture* destTexture, const TextureInitializer& texInit)
{
	const bool isTexture3D = texInit.dimension == TextureDimension::Texture3D;
	const uint32_t effectiveArraySize = isTexture3D ? 1 : texInit.arraySizeOrDepth;
	const uint32_t numSubResources = effectiveArraySize * texInit.numMips;
	vector<VkBufferImageCopy> bufferCopyRegions(numSubResources);
	
	for (uint32_t i = 0; i < numSubResources; ++i)
	{
		bufferCopyRegions[i] = TextureSubResourceDataToVulkan(texInit.subResourceData[i], VK_IMAGE_ASPECT_COLOR_BIT);
	}

	DynAlloc dynAlloc = ReserveUploadMemory(texInit.totalBytes);
	if (Math::IsAligned(dynAlloc.dataPtr, 16) && Math::IsAligned(texInit.baseData, 16))
	{
		SIMDMemCopy(dynAlloc.dataPtr, texInit.baseData, Math::DivideByMultiple(texInit.totalBytes, 16));
	}
	else
	{
		memcpy(dynAlloc.dataPtr, texInit.baseData, texInit.totalBytes);
	}

	Texture* textureVK = (Texture*)destTexture;
	assert(textureVK != nullptr);

	// Copy from the upload buffer to the destination texture
	TransitionResource(destTexture, ResourceState::CopyDest, true);

	vkCmdCopyBufferToImage(
		m_commandBuffer,
		reinterpret_cast<VkBuffer>(dynAlloc.resource),
		textureVK->GetImage(),
		VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		numSubResources,
		bufferCopyRegions.data());

	TransitionResource(destTexture, ResourceState::PixelShaderResource, true);
}


void CommandContextVK::BuildAccelerationStructure_Internal(const RayTracingBuildInfoBase* buildInfo)
{
	const RayTracingBuildInfo* buildInfoVK = (const RayTracingBuildInfo*)buildInfo;

	vkCmdBuildAccelerationStructuresKHR(
		m_commandBuffer,
		1,
		&buildInfoVK->buildGeometryInfo,
		buildInfoVK->rangeInfos.data());
}


void CommandContextVK::SetDescriptors_Internal(CommandListType type, uint32_t rootIndex, IDescriptorSet* descriptorSet)
{
	assert(type == CommandListType::Graphics || type == CommandListType::Compute);

	auto descriptorSetVK = (IDescriptorSetVK*)descriptorSet;
	assert(descriptorSetVK != nullptr);

	if (descriptorSetVK->GetDescriptorManagement() == DescriptorManagement::Heap)
	{
		auto heapDescriptorSet = (HeapDescriptorSet*)descriptorSetVK;

		const auto& pushData = heapDescriptorSet->GetPushData();
		for (const auto data : pushData)
		{
			assert(data.offset != ~0u);
			assert(data.value != ~0u);
			SetPushData(data.offset, &data.value, sizeof(data.value));
		}
	}
	else
	{
		auto bufferDescriptorSet = (BufferDescriptorSet*)descriptorSetVK;

		// The application's descriptor buffers are bound at slots 0 (resource) and 1 (sampler)
		uint32_t bufferIndex = bufferDescriptorSet->IsSamplerSet() ? 1 : 0;
		VkDeviceSize offset = bufferDescriptorSet->GetDescriptorBufferOffset();

		vkCmdSetDescriptorBufferOffsetsEXT(
			m_commandBuffer,
			m_isRayTracingPipelineBound ? VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR : GetBindPoint(type),
			GetPipelineLayout(type),
			rootIndex,
			1,
			&bufferIndex,
			&offset
		);
	}
}


void CommandContextVK::BindDescriptorBuffers()
{
	// vkCmdBindDescriptorBuffersEXT binds pBindingInfos[i] to slot i, so bind every slot up to the last
	// one in use, filling empty slots below it with a placeholder buffer of the right usage.
	uint32_t numSlots = 0;
	for (uint32_t slot = 0; slot < MaxDescriptorBufferSlots; ++slot)
	{
		if (m_currentDescriptorBuffers[slot] != VK_NULL_HANDLE)
		{
			numSlots = slot + 1;
		}
	}

	if (numSlots == 0)
	{
		return;
	}

	auto device = GetVulkanDevice();

	VkDescriptorBufferBindingInfoEXT bindingInfos[MaxDescriptorBufferSlots];
	for (uint32_t slot = 0; slot < numSlots; ++slot)
	{
		// Even slots hold resource descriptors, odd slots hold sampler descriptors
		const DescriptorHeapType type = (slot & 1) ? DescriptorHeapType::Sampler : DescriptorHeapType::Resource;

		VkBuffer buffer = m_currentDescriptorBuffers[slot];
		if (buffer == VK_NULL_HANDLE)
		{
			buffer = device->GetPlaceholderDescriptorBuffer(type);
		}

		bindingInfos[slot] = VkDescriptorBufferBindingInfoEXT{
			.sType		= VK_STRUCTURE_TYPE_DESCRIPTOR_BUFFER_BINDING_INFO_EXT,
			.pNext		= nullptr,
			.address	= GetBufferDeviceAddress(m_device->Get(), buffer),
			.usage		= (VkBufferUsageFlags)((type == DescriptorHeapType::Resource) ?
				VK_BUFFER_USAGE_RESOURCE_DESCRIPTOR_BUFFER_BIT_EXT :
				VK_BUFFER_USAGE_SAMPLER_DESCRIPTOR_BUFFER_BIT_EXT)
		};
	}

	vkCmdBindDescriptorBuffersEXT(m_commandBuffer, numSlots, bindingInfos);
}


void CommandContextVK::BindDescriptorHeaps(bool bindResourceHeap, bool bindSamplerHeap)
{
	if (bindResourceHeap && m_currentDescriptorHeapBindings[0].heapRange.address != 0)
	{
		vkCmdBindResourceHeapEXT(m_commandBuffer, &m_currentDescriptorHeapBindings[0]);
	}

	if (bindSamplerHeap && m_currentDescriptorHeapBindings[1].heapRange.address != 0)
	{
		vkCmdBindSamplerHeapEXT(m_commandBuffer, &m_currentDescriptorHeapBindings[1]);
	}
}


void CommandContextVK::UpdateAndBindDynamicDescriptors(bool graphicsPipe)
{
	if (m_useDescriptorHeaps)
	{
		m_dynamicDescriptorHeap.CommitStagedTables(graphicsPipe);
	}
	else
	{
		m_dynamicResourceDescriptorBuffer.UpdateAndBindDescriptorSets(m_commandBuffer, graphicsPipe);
		m_dynamicSamplerDescriptorBuffer.UpdateAndBindDescriptorSets(m_commandBuffer, graphicsPipe);
	}
}


void CommandContextVK::SetDynamicDescriptor(CommandListType type, uint32_t rootIndex, DescriptorRegisterType registerType, uint32_t shaderRegister, const IDescriptor* descriptor)
{
	assert(type == CommandListType::Graphics || type == CommandListType::Compute);
	assert(descriptor != nullptr);

	ParseRootSignature(type);

	const bool graphicsPipe = type == CommandListType::Graphics;
	const Descriptor* descriptorVK = (const Descriptor*)descriptor;

	if (m_useDescriptorHeaps)
	{
		m_dynamicDescriptorHeap.SetDescriptor(graphicsPipe, rootIndex, registerType, shaderRegister, descriptorVK);
	}
	else
	{
		uint32_t binding = shaderRegister;
		switch (registerType)
		{
		case DescriptorRegisterType::SRV:		binding += GetRegisterShiftSRV(); break;
		case DescriptorRegisterType::UAV:		binding += GetRegisterShiftUAV(); break;
		case DescriptorRegisterType::CBV:		binding += GetRegisterShiftCBV(); break;
		case DescriptorRegisterType::Sampler:	binding += GetRegisterShiftSampler(); break;
		}

		auto& dynamicDescriptorBuffer = (registerType == DescriptorRegisterType::Sampler) ?
			m_dynamicSamplerDescriptorBuffer :
			m_dynamicResourceDescriptorBuffer;

		dynamicDescriptorBuffer.SetDescriptor(graphicsPipe, rootIndex, binding, 0, descriptorVK);
	}
}


void CommandContextVK::SetRenderingArea(uint32_t width, uint32_t height)
{
	m_renderingArea.offset.x = 0;
	m_renderingArea.offset.y = 0;
	m_renderingArea.extent.width = width;
	m_renderingArea.extent.height = height;
}


void CommandContextVK::SetRenderingArea(const ColorBuffer& colorBuffer)
{
	m_renderingArea.offset.x = 0;
	m_renderingArea.offset.y = 0;

	if (m_renderingArea.extent.width != 0 || m_renderingArea.extent.height != 0)
	{
		// Validate dimensions
		assert(m_renderingArea.extent.width == (uint32_t)colorBuffer.GetWidth());
		assert(m_renderingArea.extent.height == colorBuffer.GetHeight());
	}

	m_renderingArea.extent.width = (uint32_t)colorBuffer.GetWidth();
	m_renderingArea.extent.height = colorBuffer.GetHeight();
}


void CommandContextVK::SetRenderingArea(const DepthBuffer& depthBuffer)
{
	m_renderingArea.offset.x = 0;
	m_renderingArea.offset.y = 0;

	if (m_renderingArea.extent.width != 0 || m_renderingArea.extent.height != 0)
	{
		// Validate dimensions
		assert(m_renderingArea.extent.width == (uint32_t)depthBuffer.GetWidth());
		assert(m_renderingArea.extent.height == depthBuffer.GetHeight());
	}

	m_renderingArea.extent.width = (uint32_t)depthBuffer.GetWidth();
	m_renderingArea.extent.height = depthBuffer.GetHeight();
}


void CommandContextVK::BeginRenderingBlock()
{
	assert(!m_isRendering);

	FlushResourceBarriers();

	VkRenderingInfo renderingInfo{
		.sType					= VK_STRUCTURE_TYPE_RENDERING_INFO,
		.renderArea				= m_renderingArea,
		.layerCount				= 1,
		.viewMask				= 0,
		.colorAttachmentCount	= m_numRtvs,
		.pColorAttachments		= m_numRtvs > 0 ? m_rtvs.data() : nullptr,
		.pDepthAttachment		= m_hasDsv ? &m_dsv : nullptr,
		.pStencilAttachment		= (m_hasDsv && IsStencilFormat(m_dsvFormat)) ? &m_dsv : nullptr
	};

	vkCmdBeginRendering(m_commandBuffer, &renderingInfo);

	m_isRendering = true;
}


void CommandContextVK::ResetRenderTargets()
{
	for (uint32_t i = 0; i < 8; ++i)
	{
		m_rtvFormats[i] = VK_FORMAT_UNDEFINED;
	}
	m_numRtvs = 0;
	m_dsvFormat = VK_FORMAT_UNDEFINED;
	m_hasDsv = false;

	// Reset the rendering area
	m_renderingArea.offset.x = -1;
	m_renderingArea.offset.y = -1;
	m_renderingArea.extent.width = 0;
	m_renderingArea.extent.height = 0;
}


void CommandContextVK::ParseRootSignature(CommandListType type)
{
	const IRootSignatureVK* rootSignatureVK = nullptr;
	bool graphicsPipe = true;
	bool shouldParse = false;

	if (type == CommandListType::Graphics)
	{
		if (!m_isGraphicsRootSignatureParsed && (m_graphicsRootSignature != nullptr))
		{
			rootSignatureVK = (const IRootSignatureVK*)m_graphicsRootSignature;
			shouldParse = true;

			m_isGraphicsRootSignatureParsed = true;
		}
	}
	else
	{
		if (!m_isComputeRootSignatureParsed && (m_computeRootSignature != nullptr))
		{
			rootSignatureVK = (const IRootSignatureVK*)m_computeRootSignature;
			graphicsPipe = false;
			shouldParse = true;

			m_isComputeRootSignatureParsed = true;
		}
	}

	if (shouldParse)
	{
		if (rootSignatureVK->GetDescriptorManagement() == DescriptorManagement::Heap)
		{
			const auto* heapRootSignature = (const HeapRootSignature*)rootSignatureVK;
			m_dynamicDescriptorHeap.ParseRootSignature(*heapRootSignature, graphicsPipe);
		}
		else
		{
			const auto* bufferRootSignature = (const BufferRootSignature*)rootSignatureVK;
			m_dynamicResourceDescriptorBuffer.ParseRootSignature(*bufferRootSignature, graphicsPipe);
			m_dynamicSamplerDescriptorBuffer.ParseRootSignature(*bufferRootSignature, graphicsPipe);
		}
	}
}


void CommandContextVK::SetPushData(uint32_t offset, const void* data, size_t size)
{
	assert(offset + size <= m_pushDataCurrentSize);
	memcpy(m_pushData.get() + offset, data, size);
	m_pushDataDirty = true;
}


void CommandContextVK::CommitPushData()
{
	if (m_pushDataDirty)
	{
		VkPushDataInfoEXT info
		{
			.sType		= VK_STRUCTURE_TYPE_PUSH_DATA_INFO_EXT,
			.pNext		= nullptr,
			.offset		= 0,
			.data		= {
				.address	= m_pushData.get(),
				.size		= m_pushDataCurrentSize
			}
		};

		vkCmdPushDataEXT(m_commandBuffer, &info);

		m_pushDataDirty = false;
	}
}


void CommandContextVK::PreDraw()
{
	FlushResourceBarriers();

	// Dynamic descriptors are only committed if they were staged for the current root signature
	if (IsRootSignatureParsed(CommandListType::Graphics))
	{
		const bool graphicsPipe = true;
		UpdateAndBindDynamicDescriptors(graphicsPipe);
	}

	if (m_useDescriptorHeaps)
	{
		CommitPushData();
	}
}


void CommandContextVK::PreDispatch()
{
	FlushResourceBarriers();

	// Dynamic descriptors are only committed if they were staged for the current root signature
	if (IsRootSignatureParsed(CommandListType::Compute))
	{
		const bool graphicsPipe = false;
		UpdateAndBindDynamicDescriptors(graphicsPipe);
	}

	if (m_useDescriptorHeaps)
	{
		CommitPushData();
	}
}


void CommandContextVK::SetPushDataOrPushConstants(CommandListType type, uint32_t rootIndex, uint32_t offset, const void* data, uint32_t size)
{
	if (m_useDescriptorHeaps)
	{
		const auto* rootSignature = GetRootSignature(type);
		const auto* heapRootSignature = (HeapRootSignature*)rootSignature;

		const auto& pushDataEntry = heapRootSignature->GetPushDataEntry(rootIndex, 0);
		SetPushData(pushDataEntry.offset + offset, data, size);
	}
	else
	{
		VkPushConstantsInfo info{
			.sType			= VK_STRUCTURE_TYPE_PUSH_CONSTANTS_INFO,
			.pNext			= nullptr,
			.layout			= GetPipelineLayout(type),
			.stageFlags		= m_shaderStages[rootIndex],
			.offset			= offset,
			.size			= size,
			.pValues		= data
		};

		vkCmdPushConstants2(m_commandBuffer, &info);
	}
}


const IRootSignature* CommandContextVK::GetRootSignature(CommandListType type) const
{
	if (type == CommandListType::Graphics)
	{
		return m_graphicsRootSignature;
	}
	else
	{
		return m_computeRootSignature;
	}
}


void CommandContextVK::SetRootBufferForDescriptorBuffer(CommandListType type, const BufferRootSignature* bufferRootSignature, uint32_t rootIndex, const GpuBuffer* gpuBuffer, size_t offsetInBytes)
{
	VkDescriptorBufferInfo info{
		.buffer		= gpuBuffer->GetBuffer(),
		.offset		= offsetInBytes,
		.range		= VK_WHOLE_SIZE
	};

	const bool isAccelerationStructure = bufferRootSignature->GetRootParameter(rootIndex).isAccelerationStructure;
	const auto rootParameterType = bufferRootSignature->GetRootParameter(rootIndex).parameterType;

	const uint32_t binding = bufferRootSignature->GetPushDescriptorBinding(rootIndex);
	assert(binding != (uint32_t)-1);

	const VkDescriptorType descriptorType = isAccelerationStructure ?
		VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR :
		RootParameterTypeToVulkanDescriptorType(rootParameterType);

	VkWriteDescriptorSet writeDescriptor{
		.sType				= VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
		.dstBinding			= binding + GetRegisterShift(rootParameterType),
		.dstArrayElement	= 0,
		.descriptorCount	= 1,
		.descriptorType		= descriptorType,
		.pBufferInfo		= &info
	};

	// Bind acceleration structure descriptor info, if needed
	VkAccelerationStructureKHR accelerationStructure = VK_NULL_HANDLE;
	VkWriteDescriptorSetAccelerationStructureKHR descriptorAccelerationStructureInfo{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR };
	if (isAccelerationStructure)
	{
		accelerationStructure = gpuBuffer->GetAccelerationStructure();

		descriptorAccelerationStructureInfo.accelerationStructureCount = 1;
		descriptorAccelerationStructureInfo.pAccelerationStructures = &accelerationStructure;
		writeDescriptor.pNext = &descriptorAccelerationStructureInfo;
	}

	const uint32_t pushDescriptorSetIndex = bufferRootSignature->GetPushDescriptorSetIndex();
	assert(pushDescriptorSetIndex != (uint32_t)-1);

	VkPushDescriptorSetInfo pushInfo{
		.sType					= VK_STRUCTURE_TYPE_PUSH_DESCRIPTOR_SET_INFO,
		.pNext					= nullptr,
		.stageFlags				= m_shaderStages[rootIndex],
		.layout					= GetPipelineLayout(type),
		.set					= pushDescriptorSetIndex,
		.descriptorWriteCount	= 1,
		.pDescriptorWrites		= &writeDescriptor
	};

	vkCmdPushDescriptorSet2(m_commandBuffer, &pushInfo);
}


void CommandContextVK::SetRootBufferForDescriptorHeap(const HeapRootSignature* heapRootSignature, uint32_t rootIndex, const GpuBuffer* gpuBuffer, size_t offsetInBytes)
{
	// Update push data
	uint32_t offset = heapRootSignature->GetPushDataEntry(rootIndex, 0).offset;
	const VkDeviceAddress bufferDeviceAddress = gpuBuffer->GetGpuAddress() + offsetInBytes;
	assert(bufferDeviceAddress != 0);

	SetPushData(offset, &bufferDeviceAddress, sizeof(VkDeviceAddress));
}

} // namespace Luna::VK