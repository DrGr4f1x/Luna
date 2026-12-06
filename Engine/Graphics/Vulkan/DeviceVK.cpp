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

#include "DeviceVK.h"

#include "FileSystem.h"

#include "Graphics\CommandContext.h"
#include "Graphics\Shader.h"

#include "ColorBufferVK.h"
#include "DepthBufferVK.h"
#include "DescriptorAllocationVK.h"
#include "DescriptorHeapVK.h"
#include "DescriptorSetVK.h"
#include "DeviceManagerVK.h"
#include "GpuBufferVK.h"
#include "PipelineStateVK.h"
#include "PipelineStateUtilVK.h"
#include "QueryHeapVK.h"
#include "SamplerVK.h"
#include "TextureVK.h"

#include "RayTracing\RayTracingGeometryVK.h"
#include "RayTracing\RayTracingPipelineVK.h"

using namespace std;


namespace Luna::VK
{

static Device* g_vulkanDevice{ nullptr };


pair<string, bool> GetShaderFilenameWithExtension(const string& shaderFilename)
{
	auto fileSystem = GetFileSystem();

	string shaderFileWithExtension = shaderFilename;
	bool exists = false;

	// See if the filename already has an extension
	string extension = fileSystem->GetFileExtension(shaderFilename);
	if (!extension.empty())
	{
		exists = fileSystem->Exists(shaderFileWithExtension);
	}
	else
	{
		// Try .spirv extension
		shaderFileWithExtension = shaderFilename + ".spirv";
		exists = fileSystem->Exists(shaderFileWithExtension);
	}

	return make_pair(shaderFileWithExtension, exists);
}


Shader* LoadShader(ShaderType type, const ShaderNameAndEntry& shaderNameAndEntry)
{
	std::string shaderFile = shaderNameAndEntry.shaderFile;

	auto [shaderFilenameWithExtension, exists] = GetShaderFilenameWithExtension(shaderFile);

	if (!exists)
	{
		return nullptr;
	}

	ShaderDesc shaderDesc{
		.filenameWithExtension	= shaderFilenameWithExtension,
		.entry					= shaderNameAndEntry.entry,
		.type					= type
	};

	return Shader::Load(shaderDesc);
}


void FillShaderStageCreateInfo(
	VkPipelineShaderStageCreateInfo& createInfo, 
	VkShaderModule shaderModule, 
	const Shader* shader, 
	bool useBindMappings, 
	const VkShaderDescriptorSetAndBindingMappingInfoEXT& bindMappingInfo)
{
	createInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	createInfo.pNext = nullptr;
	createInfo.flags = 0;
	createInfo.stage = ShaderTypeToVulkan(shader->GetShaderType());
	//createInfo.pName = "main";
	createInfo.pName = shader->GetEntry().c_str();
	createInfo.module = shaderModule;
	createInfo.pSpecializationInfo = nullptr;

	if (useBindMappings)
	{
		createInfo.pNext = &bindMappingInfo;
	}
}


Device::Device(CVkDevice* device, CVmaAllocator* allocator, const Luna::DeviceCaps& caps)
	: m_device{ device }
	, m_allocator{ allocator }
	, m_caps{ caps }
{
	m_pipelineCache = CreatePipelineCache();

	assert(g_vulkanDevice == nullptr);
	g_vulkanDevice = this;
}


void Device::SetQueueFamilyIndices(const std::vector<uint32_t>& queueFamilyIndices)
{
	m_queueFamilyIndices = queueFamilyIndices;
	std::ranges::sort(m_queueFamilyIndices);
	const auto [first, last] = std::ranges::unique(m_queueFamilyIndices);
	m_queueFamilyIndices.erase(first, last);
}


void Device::SetConcurrentSharingMode(VkBufferCreateInfo& createInfo) const noexcept
{
	if (m_queueFamilyIndices.size() > 1)
	{
		createInfo.sharingMode = VK_SHARING_MODE_CONCURRENT;
		createInfo.queueFamilyIndexCount = (uint32_t)m_queueFamilyIndices.size();
		createInfo.pQueueFamilyIndices = m_queueFamilyIndices.data();
	}
}


void Device::SetConcurrentSharingMode(VkImageCreateInfo& createInfo) const noexcept
{
	if (m_queueFamilyIndices.size() > 1)
	{
		createInfo.sharingMode = VK_SHARING_MODE_CONCURRENT;
		createInfo.queueFamilyIndexCount = (uint32_t)m_queueFamilyIndices.size();
		createInfo.pQueueFamilyIndices = m_queueFamilyIndices.data();
	}
}


DescriptorHeapPtr Device::CreateDescriptorHeap(uint32_t numImages, uint32_t numBuffers, uint32_t numSamplers)
{
	// Descriptor heap
	if (UseDescriptorHeap())
	{
		auto descriptorHeap = make_shared<DescriptorHeap>();

		descriptorHeap->m_device = this;

		const size_t imageDescriptorSize = m_caps.descriptorHeap.imageDescriptorSize;
		const size_t bufferDescriptorSize = m_caps.descriptorHeap.bufferDescriptorSize;
		const size_t samplerDescriptorSize = m_caps.descriptorHeap.samplerDescriptorSize;

		// Each class of descriptors is followed by a dynamic region used by DynamicDescriptorHeap:
		//   Resource heap: [images][dynamic images][buffers][dynamic buffers][reserved]
		//   Sampler heap:  [samplers][dynamic samplers][reserved]
		const uint32_t numDynamicImages = DescriptorHeap::NumDynamicImagePages * DescriptorHeap::DynamicImagePageSize;
		const uint32_t numDynamicBuffers = DescriptorHeap::NumDynamicBufferPages * DescriptorHeap::DynamicBufferPageSize;
		const uint32_t numDynamicSamplers = DescriptorHeap::NumDynamicSamplerPages * DescriptorHeap::DynamicSamplerPageSize;

		// Buffer descriptors follow the image descriptors.  Shaders address them with heapOffset (this offset)
		// plus index * bufferDescriptorSize, so the offset must be a multiple of the buffer descriptor size.
		const size_t imageRegionSize = (numImages + numDynamicImages) * imageDescriptorSize;
		const size_t bufferDescriptorOffset = Math::DivideByMultiple(imageRegionSize, bufferDescriptorSize) * bufferDescriptorSize;
		const size_t bufferRegionSize = (numBuffers + numDynamicBuffers) * bufferDescriptorSize;

		// Resource heap
		const size_t resourceHeapSize = Math::AlignUp(
			bufferDescriptorOffset + bufferRegionSize + m_caps.descriptorHeap.minResourceHeapReservedRange,
			m_caps.descriptorHeap.resourceHeapAlignment);
		auto resourceHeap = CreateDescriptorHeapBuffer(DescriptorHeapType::Resource, resourceHeapSize);
		ThrowIfFailed(vmaMapMemory(resourceHeap->GetAllocator(), resourceHeap->GetAllocation(), (void**)&descriptorHeap->m_resourceState.bufferHead));

		ZeroMemory(descriptorHeap->m_resourceState.bufferHead, resourceHeap->GetSize());

		descriptorHeap->m_resourceState.descriptorHeap = resourceHeap;

		descriptorHeap->m_resourceState.bindInfo.sType = VK_STRUCTURE_TYPE_BIND_HEAP_INFO_EXT;
		descriptorHeap->m_resourceState.bindInfo.heapRange.address = descriptorHeap->m_resourceState.descriptorHeap->GetBufferDeviceAddress();
		descriptorHeap->m_resourceState.bindInfo.heapRange.size = descriptorHeap->m_resourceState.descriptorHeap->GetSize();
		descriptorHeap->m_resourceState.bindInfo.reservedRangeOffset = descriptorHeap->m_resourceState.bindInfo.heapRange.size - m_caps.descriptorHeap.minResourceHeapReservedRange;
		descriptorHeap->m_resourceState.bindInfo.reservedRangeSize = m_caps.descriptorHeap.minResourceHeapReservedRange;
		descriptorHeap->m_numImageDescriptors = numImages;
		descriptorHeap->m_numBufferDescriptors = numBuffers;
		descriptorHeap->m_bufferDescriptorOffset = (uint32_t)bufferDescriptorOffset;

		std::byte* resourceHead = descriptorHeap->m_resourceState.bufferHead;
		descriptorHeap->InitDynamicPagePool(
			DescriptorClass::Image,
			numImages,
			DescriptorHeap::DynamicImagePageSize,
			DescriptorHeap::NumDynamicImagePages,
			imageDescriptorSize,
			resourceHead + numImages * imageDescriptorSize);
		descriptorHeap->InitDynamicPagePool(
			DescriptorClass::Buffer,
			numBuffers,
			DescriptorHeap::DynamicBufferPageSize,
			DescriptorHeap::NumDynamicBufferPages,
			bufferDescriptorSize,
			resourceHead + bufferDescriptorOffset + numBuffers * bufferDescriptorSize);

		// Sampler heap
		const size_t samplerHeapSize = Math::AlignUp(
			(numSamplers + numDynamicSamplers) * samplerDescriptorSize + m_caps.descriptorHeap.minSamplerHeapReservedRangeWithEmbedded,
			m_caps.descriptorHeap.samplerHeapAlignment);
		auto samplerHeap = CreateDescriptorHeapBuffer(DescriptorHeapType::Sampler, samplerHeapSize);
		ThrowIfFailed(vmaMapMemory(samplerHeap->GetAllocator(), samplerHeap->GetAllocation(), (void**)&descriptorHeap->m_samplerState.bufferHead));

		ZeroMemory(descriptorHeap->m_samplerState.bufferHead, samplerHeap->GetSize());

		descriptorHeap->m_samplerState.descriptorHeap = samplerHeap;

		descriptorHeap->m_samplerState.bindInfo.sType = VK_STRUCTURE_TYPE_BIND_HEAP_INFO_EXT;
		descriptorHeap->m_samplerState.bindInfo.heapRange.address = descriptorHeap->m_samplerState.descriptorHeap->GetBufferDeviceAddress();
		descriptorHeap->m_samplerState.bindInfo.heapRange.size = descriptorHeap->m_samplerState.descriptorHeap->GetSize();
		descriptorHeap->m_samplerState.bindInfo.reservedRangeOffset = descriptorHeap->m_samplerState.bindInfo.heapRange.size - m_caps.descriptorHeap.minSamplerHeapReservedRangeWithEmbedded;
		descriptorHeap->m_samplerState.bindInfo.reservedRangeSize = m_caps.descriptorHeap.minSamplerHeapReservedRangeWithEmbedded;
		descriptorHeap->m_numSamplerDescriptors = numSamplers;

		descriptorHeap->InitDynamicPagePool(
			DescriptorClass::Sampler,
			numSamplers,
			DescriptorHeap::DynamicSamplerPageSize,
			DescriptorHeap::NumDynamicSamplerPages,
			samplerDescriptorSize,
			descriptorHeap->m_samplerState.bufferHead + numSamplers * samplerDescriptorSize);

		return descriptorHeap;
	}
	// Descriptor buffer (fallback)
	else
	{
		auto descriptorBuffer = make_shared<DescriptorBuffer>();

		descriptorBuffer->m_device = this;

		// Resource buffer
		descriptorBuffer->m_resourceBuffer.alignment = m_caps.descriptorBuffer.descriptorBufferOffsetAlignment;
		descriptorBuffer->m_resourceBuffer.bufferSize = m_caps.descriptorBuffer.descriptorSize.largest * (numImages + numBuffers);

		auto resourceBuffer = CreateDescriptorBuffer(DescriptorHeapType::Resource, descriptorBuffer->m_resourceBuffer.bufferSize);
		ThrowIfFailed(vmaMapMemory(resourceBuffer->GetAllocator(), resourceBuffer->GetAllocation(), (void**)&descriptorBuffer->m_resourceBuffer.bufferHead));

		descriptorBuffer->m_resourceBuffer.descriptorBuffer = resourceBuffer;
		descriptorBuffer->m_resourceBuffer.initialHead = descriptorBuffer->m_resourceBuffer.bufferHead;
		descriptorBuffer->m_resourceBuffer.freeSpace = descriptorBuffer->m_resourceBuffer.bufferSize;
		descriptorBuffer->m_numResourceDescriptors = numImages + numBuffers;

		// Sampler buffer
		descriptorBuffer->m_samplerBuffer.alignment = m_caps.descriptorBuffer.descriptorBufferOffsetAlignment;
		descriptorBuffer->m_samplerBuffer.bufferSize = m_caps.descriptorBuffer.descriptorSize.sampler * numSamplers;

		auto samplerBuffer = CreateDescriptorBuffer(DescriptorHeapType::Sampler, descriptorBuffer->m_samplerBuffer.bufferSize);
		ThrowIfFailed(vmaMapMemory(samplerBuffer->GetAllocator(), samplerBuffer->GetAllocation(), (void**)&descriptorBuffer->m_samplerBuffer.bufferHead));

		descriptorBuffer->m_samplerBuffer.descriptorBuffer = samplerBuffer;
		descriptorBuffer->m_samplerBuffer.initialHead = descriptorBuffer->m_samplerBuffer.bufferHead;
		descriptorBuffer->m_samplerBuffer.freeSpace = descriptorBuffer->m_samplerBuffer.bufferSize;
		descriptorBuffer->m_numSamplerDescriptors = numSamplers;

		return descriptorBuffer;
	}
}


ColorBufferPtr Device::CreateColorBuffer(const ColorBufferDesc& colorBufferDesc)
{
	// Create image
	ImageDesc imageDesc{
		.name				= colorBufferDesc.name,
		.width				= colorBufferDesc.width,
		.height				= colorBufferDesc.height,
		.arraySizeOrDepth	= colorBufferDesc.arraySizeOrDepth,
		.format				= colorBufferDesc.format,
		.numMips			= colorBufferDesc.numMips,
		.numSamples			= colorBufferDesc.numSamples,
		.resourceType		= colorBufferDesc.resourceType,
		.imageUsage			= GpuImageUsage::ColorBuffer,
		.memoryAccess		= MemoryAccess::GpuReadWrite,
		.multiQueueAccess	= colorBufferDesc.multiQueueAccess
	};

	if (HasFlag(colorBufferDesc.resourceType, ResourceType::Texture3D))
	{
		imageDesc.SetNumMips(1);
		imageDesc.SetDepth(colorBufferDesc.arraySizeOrDepth);
	}
	else if (HasAnyFlag(colorBufferDesc.resourceType, ResourceType::Texture2D_Type))
	{
		if (HasAnyFlag(colorBufferDesc.resourceType, ResourceType::TextureArray_Type))
		{
			imageDesc.SetResourceType(colorBufferDesc.numSamples == 1 ? ResourceType::Texture2D_Array : ResourceType::Texture2DMS_Array);
			imageDesc.SetArraySize(colorBufferDesc.arraySizeOrDepth);
		}
		else
		{
			imageDesc.SetResourceType(colorBufferDesc.numSamples == 1 ? ResourceType::Texture2D : ResourceType::Texture2DMS_Array);
		}
	}

	auto image = CreateImage(imageDesc);

	// Render target view
	ImageViewDesc imageViewDesc{
		.image				= image.get(),
		.name				= colorBufferDesc.name,
		.resourceType		= ResourceType::Texture2D,
		.imageUsage			= GpuImageUsage::RenderTarget,
		.format				= colorBufferDesc.format,
		.imageAspect		= ImageAspect::Color,
		.baseMipLevel		= 0,
		.mipCount			= colorBufferDesc.numMips,
		.baseArraySlice		= 0,
		.arraySize			= colorBufferDesc.arraySizeOrDepth
	};
	auto imageViewRtv = CreateImageView(imageViewDesc);

	// Shader resource view
	imageViewDesc.SetImageUsage(GpuImageUsage::ShaderResource);
	auto imageViewSrv = CreateImageView(imageViewDesc);

	// Create Luna Vulkan ColorBuffer object
	auto colorBuffer = std::make_shared<Luna::VK::ColorBuffer>(colorBufferDesc, image.get(), imageViewRtv.get(), imageViewSrv.get());

	colorBuffer->InitializeDescriptors(this, true);

	return colorBuffer;
}


DepthBufferPtr Device::CreateDepthBuffer(const DepthBufferDesc& depthBufferDesc)
{
	// Create depth image
	ImageDesc imageDesc{
		.name				= depthBufferDesc.name,
		.width				= depthBufferDesc.width,
		.height				= depthBufferDesc.height,
		.arraySizeOrDepth	= depthBufferDesc.arraySizeOrDepth,
		.format				= depthBufferDesc.format,
		.numMips			= depthBufferDesc.numMips,
		.numSamples			= depthBufferDesc.numSamples,
		.resourceType		= depthBufferDesc.resourceType,
		.imageUsage			= GpuImageUsage::DepthBuffer,
		.memoryAccess		= MemoryAccess::GpuReadWrite,
		.multiQueueAccess	= depthBufferDesc.multiQueueAccess
	};

	auto image = CreateImage(imageDesc);

	// Create image views and descriptors
	const bool bHasStencil = IsStencilFormat(depthBufferDesc.format);

	auto imageAspect = ImageAspect::Depth;
	if (bHasStencil)
	{
		imageAspect |= ImageAspect::Stencil;
	}

	VkImageViewCreateInfo depthStencilImageViewCreateInfo{};
	VkImageViewCreateInfo depthOnlyImageViewCreateInfo{};
	VkImageViewCreateInfo stencilOnlyImageViewCreateInfo{};

	ImageViewDesc imageViewDesc{
		.image				= image.get(),
		.name				= depthBufferDesc.name,
		.resourceType		= ResourceType::Texture2D,
		.imageUsage			= GpuImageUsage::DepthStencilTarget,
		.format				= depthBufferDesc.format,
		.imageAspect		= imageAspect,
		.baseMipLevel		= 0,
		.mipCount			= depthBufferDesc.numMips,
		.baseArraySlice		= 0,
		.arraySize			= depthBufferDesc.arraySizeOrDepth
	};

	depthStencilImageViewCreateInfo = GetImageViewCreateInfo(imageViewDesc);
	auto imageViewDepthStencil = CreateImageView(imageViewDesc);

	wil::com_ptr<CVkImageView> imageViewDepthOnly;
	wil::com_ptr<CVkImageView> imageViewStencilOnly;

	if (bHasStencil)
	{
		imageViewDesc
			.SetName(format("{} Depth Image View", depthBufferDesc.name))
			.SetImageAspect(ImageAspect::Depth)
			.SetViewType(TextureSubresourceViewType::DepthOnly);

		depthOnlyImageViewCreateInfo = GetImageViewCreateInfo(imageViewDesc);
		imageViewDepthOnly = CreateImageView(imageViewDesc);

		imageViewDesc
			.SetName(format("{} Stencil Image View", depthBufferDesc.name))
			.SetImageAspect(ImageAspect::Stencil)
			.SetViewType(TextureSubresourceViewType::StencilOnly);

		stencilOnlyImageViewCreateInfo = GetImageViewCreateInfo(imageViewDesc);
		imageViewStencilOnly = CreateImageView(imageViewDesc);
	}
	else
	{
		imageViewDepthOnly = imageViewDepthStencil;
		imageViewStencilOnly = imageViewDepthStencil;

		depthOnlyImageViewCreateInfo = depthStencilImageViewCreateInfo;
		stencilOnlyImageViewCreateInfo = depthStencilImageViewCreateInfo;
	}

	// Create Luna Vulkan DepthBuffer object
	auto depthBuffer = std::make_shared<Luna::VK::DepthBuffer>(depthBufferDesc, image.get(), imageViewDepthStencil.get(), imageViewDepthOnly.get(), imageViewStencilOnly.get());

	depthBuffer->InitializeDescriptors(this);

	return depthBuffer;
}


GpuBufferPtr Device::CreateGpuBuffer(const GpuBufferDesc& gpuBufferDescIn)
{
	// Make a writable copy of the GpuBufferDesc, since we need to do
	// a few Vulkan-specific calculations and conversions.
	GpuBufferDesc gpuBufferDesc = gpuBufferDescIn;

	constexpr VkBufferUsageFlags transferFlags = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;

	// Set GPU access flags for StructuredBuffer, ByteAddressBuffer, and TypedBuffer
	if (gpuBufferDesc.resourceType == ResourceType::StructuredBuffer || 
		gpuBufferDesc.resourceType == ResourceType::ByteAddressBuffer ||
		gpuBufferDesc.resourceType == ResourceType::TypedBuffer)
	{
		if (HasFlag(gpuBufferDesc.memoryAccess, MemoryAccess::GpuRead))
		{
			gpuBufferDesc.bAllowShaderResource = true;
		}

		if (HasFlag(gpuBufferDesc.memoryAccess, MemoryAccess::GpuWrite))
		{
			gpuBufferDesc.bAllowUnorderedAccess = true;
		}
	}

	// Set GPU access flags for IndirectArgsBuffer
	if (gpuBufferDesc.resourceType == ResourceType::IndirectArgsBuffer)
	{
		if (HasFlag(gpuBufferDesc.memoryAccess, MemoryAccess::GpuWrite))
		{
			gpuBufferDesc.bAllowUnorderedAccess = true;
		}
	}

	VkBufferUsageFlags extraFlags = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

	bool isStorageBuffer = false;
	if (gpuBufferDesc.bAllowShaderResource || gpuBufferDesc.bAllowUnorderedAccess)
	{
		extraFlags |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
		isStorageBuffer = true;
	}
	if (gpuBufferDesc.resourceType == ResourceType::IndirectArgsBuffer)
		extraFlags |= VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
	if (gpuBufferDesc.bRayTracingBuildInput)
		extraFlags |= VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;

	const bool isTypedBuffer = gpuBufferDesc.resourceType == ResourceType::TypedBuffer;

	VkBufferCreateInfo bufferCreateInfo{
		.sType	= VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
		.size	= gpuBufferDesc.elementCount * gpuBufferDesc.elementSize,
		.usage	= GetBufferUsageFlags(gpuBufferDesc.resourceType) | transferFlags | extraFlags
	};
	SetConcurrentSharingMode(bufferCreateInfo);

	VmaAllocationCreateInfo allocCreateInfo{};
	allocCreateInfo.flags = GetMemoryFlags(gpuBufferDesc.memoryAccess);
	allocCreateInfo.usage = GetMemoryUsage(gpuBufferDesc.memoryAccess);

	VkBuffer vkBuffer{ VK_NULL_HANDLE };
	VmaAllocation vmaBufferAllocation{ VK_NULL_HANDLE };

	auto res = vmaCreateBuffer(*m_allocator, &bufferCreateInfo, &allocCreateInfo, &vkBuffer, &vmaBufferAllocation, nullptr);
	assert(res == VK_SUCCESS);

	SetDebugName(*m_device, vkBuffer, gpuBufferDesc.name);

	auto buffer = Create<CVkBuffer>(m_device.get(), m_allocator.get(), vkBuffer, vmaBufferAllocation, bufferCreateInfo.size);

	wil::com_ptr<CVkBufferView> bufferView;
	if (isTypedBuffer)
	{
		VkBufferViewCreateInfo bufferViewCreateInfo{
			.sType		= VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO,
			.buffer		= vkBuffer,
			.format		= FormatToVulkan(gpuBufferDesc.format),
			.offset		= 0,
			.range		= VK_WHOLE_SIZE
		};
		VkBufferView vkBufferView{ VK_NULL_HANDLE };
		vkCreateBufferView(*m_device, &bufferViewCreateInfo, nullptr, &vkBufferView);
		bufferView = Create<CVkBufferView>(m_device.get(), vkBufferView);
	}

	// Create Luna Vulkan GpuBuffer object
	const uint64_t bufferDeviceAddress = GetBufferDeviceAddress(m_device->Get(), buffer->Get());
	const bool isCpuWriteable = HasFlag(gpuBufferDesc.memoryAccess, MemoryAccess::CpuWrite);

	auto gpuBuffer = std::make_shared<GpuBuffer>(gpuBufferDesc, buffer.get(), bufferDeviceAddress, isCpuWriteable, isStorageBuffer);

	gpuBuffer->InitializeDescriptors(this, gpuBufferDesc.bAllowShaderResource, gpuBufferDesc.bAllowUnorderedAccess);
	
	// Load initial data
	if (gpuBufferDesc.initialData)
	{
		if (gpuBuffer->m_type == ResourceType::ConstantBuffer)
		{
			const size_t initialSize = gpuBuffer->GetBufferSize();
			gpuBuffer->Update(initialSize, gpuBufferDesc.initialData);
		}
		else
		{
			GpuBufferPtr temp = gpuBuffer;
			CommandContext::InitializeBuffer(temp, gpuBufferDesc.initialData, gpuBuffer->GetBufferSize());
		}
	}

	return gpuBuffer;
}


RootSignaturePtr Device::CreateRootSignature(DescriptorHeapPtr descriptorHeap, const RootSignatureDesc& rootSignatureDesc)
{
	// Validate RootSignatureDesc
	if (!rootSignatureDesc.Validate())
	{
		LogError(LogVulkan) << "RootSignature is not valid!" << endl;
		return nullptr;
	}

	if (UseDescriptorHeap())
	{
		IDescriptorHeapVK* descriptorHeapVk = (IDescriptorHeapVK*)descriptorHeap.get();
		auto rootSignature = CreateRootSignatureForDescriptorHeap(descriptorHeapVk, rootSignatureDesc);
		rootSignature->SetDescriptorHeap(descriptorHeap);
		return rootSignature;
	}
	else
	{
		auto rootSignature = CreateRootSignatureForDescriptorBuffer(rootSignatureDesc);
		rootSignature->SetDescriptorHeap(descriptorHeap);
		return rootSignature;
	}
}


GraphicsPipelinePtr Device::CreateGraphicsPipeline(const GraphicsPipelineDesc& pipelineDesc)
{
	// Shaders
	vector<VkPipelineShaderStageCreateInfo> shaderStages;

	auto AddShaderStageCreateInfo = [this, &shaderStages](ShaderType type, const ShaderNameAndEntry& shaderAndEntry, const VkShaderDescriptorSetAndBindingMappingInfoEXT& bindMappingInfo)
		{
			if (shaderAndEntry)
			{
				Shader* shader = LoadShader(type, shaderAndEntry);
				assert(shader);
				auto shaderModule = CreateShaderModule(shader);

				VkPipelineShaderStageCreateInfo createInfo{};
				FillShaderStageCreateInfo(createInfo, *shaderModule, shader, UseDescriptorHeap(), bindMappingInfo);
				shaderStages.push_back(createInfo);
			}
		};

	const auto* rootSignatureVK = (const IRootSignatureVK*)pipelineDesc.rootSignature.get();

	if (rootSignatureVK->GetDescriptorManagement() == DescriptorManagement::Heap)
	{
		const auto* heapRootSignature = (HeapRootSignature*)rootSignatureVK;

		const ShaderSetAndBindingMapping& shaderSetAndBindingMapping = heapRootSignature->GetShaderSetAndBindingMapping();

		AddShaderStageCreateInfo(ShaderType::Vertex, pipelineDesc.vertexShader, shaderSetAndBindingMapping.vertex.info);
		AddShaderStageCreateInfo(ShaderType::Pixel, pipelineDesc.pixelShader, shaderSetAndBindingMapping.pixel.info);
		AddShaderStageCreateInfo(ShaderType::Geometry, pipelineDesc.geometryShader, shaderSetAndBindingMapping.geometry.info);
		AddShaderStageCreateInfo(ShaderType::Hull, pipelineDesc.hullShader, shaderSetAndBindingMapping.hull.info);
		AddShaderStageCreateInfo(ShaderType::Domain, pipelineDesc.domainShader, shaderSetAndBindingMapping.domain.info);
	}
	else
	{
		VkShaderDescriptorSetAndBindingMappingInfoEXT info{};
		AddShaderStageCreateInfo(ShaderType::Vertex, pipelineDesc.vertexShader, info);
		AddShaderStageCreateInfo(ShaderType::Pixel, pipelineDesc.pixelShader, info);
		AddShaderStageCreateInfo(ShaderType::Geometry, pipelineDesc.geometryShader, info);
		AddShaderStageCreateInfo(ShaderType::Hull, pipelineDesc.hullShader, info);
		AddShaderStageCreateInfo(ShaderType::Domain, pipelineDesc.domainShader, info);
	}

	// Vertex streams
	vector<VkVertexInputBindingDescription> vertexInputBindings;
	const auto& vertexStreams = pipelineDesc.vertexStreams;
	const uint32_t numStreams = (uint32_t)vertexStreams.size();
	if (numStreams > 0)
	{
		vertexInputBindings.resize(numStreams);
		for (uint32_t i = 0; i < numStreams; ++i)
		{
			vertexInputBindings[i].binding = vertexStreams[i].inputSlot;
			vertexInputBindings[i].inputRate = InputClassificationToVulkan(vertexStreams[i].inputClassification);
			vertexInputBindings[i].stride = vertexStreams[i].stride;
		}
	}

	// Vertex elements
	vector<VkVertexInputAttributeDescription> vertexAttributes;
	const auto& vertexElements = pipelineDesc.vertexElements;
	const uint32_t numElements = (uint32_t)vertexElements.size();
	if (numElements > 0)
	{
		vertexAttributes.resize(numElements);
		uint32_t curOffset = 0;
		for (uint32_t i = 0; i < numElements; ++i)
		{
			vertexAttributes[i].binding = vertexElements[i].inputSlot;
			vertexAttributes[i].location = i;
			vertexAttributes[i].format = FormatToVulkan(vertexElements[i].format);
			if (vertexElements[i].alignedByteOffset == APPEND_ALIGNED_ELEMENT)
			{
				vertexAttributes[i].offset = curOffset;
			}
			else
			{
				vertexAttributes[i].offset = vertexElements[i].alignedByteOffset;
			}
			curOffset += BlockSize(vertexElements[i].format);
		}
	}

	// Vertex input layout
	VkPipelineVertexInputStateCreateInfo vertexInputInfo{
		.sType								= VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
		.vertexBindingDescriptionCount		= (uint32_t)vertexInputBindings.size(),
		.pVertexBindingDescriptions			= vertexInputBindings.data(),
		.vertexAttributeDescriptionCount	= (uint32_t)vertexAttributes.size(),
		.pVertexAttributeDescriptions		= vertexAttributes.data()
	};

	// Input assembly
	VkPipelineInputAssemblyStateCreateInfo inputAssemblyInfo{
		.sType						= VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
		.topology					= PrimitiveTopologyToVulkan(pipelineDesc.topology),
		.primitiveRestartEnable		= pipelineDesc.indexBufferStripCut == IndexBufferStripCutValue::Disabled ? VK_FALSE : VK_TRUE
	};

	// Tessellation state
	VkPipelineTessellationStateCreateInfo tessellationInfo{
		.sType					= VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO,
		.patchControlPoints		= GetControlPointCount(pipelineDesc.topology)
	};

	// Viewport state
	VkPipelineViewportStateCreateInfo viewportStateInfo{};
	FillViewportState(viewportStateInfo);

	// Rasterizer state
	VkPipelineRasterizationStateCreateInfo rasterizerInfo{};
	FillRasterizerState(rasterizerInfo, pipelineDesc.rasterizerState);

	// Multisample state
	VkPipelineMultisampleStateCreateInfo multisampleInfo{};
	FillMultisampleState(multisampleInfo, pipelineDesc);

	// Depth stencil state
	VkPipelineDepthStencilStateCreateInfo depthStencilInfo{};
	FillDepthStencilState(depthStencilInfo, pipelineDesc.depthStencilState);

	// Blend state
	VkPipelineColorBlendStateCreateInfo blendStateInfo{ .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
	array<VkPipelineColorBlendAttachmentState, 8> blendAttachments;
	FillBlendState(blendStateInfo, blendAttachments, pipelineDesc);

	// Dynamic states
	VkPipelineDynamicStateCreateInfo dynamicStateInfo{};
	vector<VkDynamicState> dynamicStates;
	FillDynamicStates(dynamicStateInfo, dynamicStates, false /*isMeshletState*/, pipelineDesc.variableRateShading);

	// TODO: Check for dynamic rendering support here.  Will need proper extension/feature system.
	const uint32_t numRtvs = (uint32_t)pipelineDesc.rtvFormats.size();
	vector<VkFormat> rtvFormats(numRtvs);
	VkPipelineRenderingCreateInfo dynamicRenderingInfo{};
	FillRenderTargetState(dynamicRenderingInfo, rtvFormats, pipelineDesc);

	// Descriptor heaps
	VkPipelineCreateFlags2CreateInfo pipelineCreateFlags2CI{
		.sType = VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO,
		.pNext = nullptr,
		.flags = VK_PIPELINE_CREATE_2_DESCRIPTOR_HEAP_BIT_EXT
	};

	if (UseDescriptorHeap())
	{
		dynamicRenderingInfo.pNext = &pipelineCreateFlags2CI;
	}

	// Flags
	VkPipelineCreateFlags flags = UseDescriptorBuffer() ? VK_PIPELINE_CREATE_DESCRIPTOR_BUFFER_BIT_EXT : 0;
	
	VkGraphicsPipelineCreateInfo pipelineCreateInfo{
		.sType					= VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
		.pNext					= &dynamicRenderingInfo,
		.flags					= flags,
		.stageCount				= (uint32_t)shaderStages.size(),
		.pStages				= shaderStages.data(),
		.pVertexInputState		= &vertexInputInfo,
		.pInputAssemblyState	= &inputAssemblyInfo,
		.pTessellationState		= &tessellationInfo,
		.pViewportState			= &viewportStateInfo,
		.pRasterizationState	= &rasterizerInfo,
		.pMultisampleState		= &multisampleInfo,
		.pDepthStencilState		= &depthStencilInfo,
		.pColorBlendState		= &blendStateInfo,
		.pDynamicState			= &dynamicStateInfo,
		.layout					= rootSignatureVK->GetPipelineLayout(),
		.renderPass				= VK_NULL_HANDLE,
		.subpass				= 0,
		.basePipelineHandle		= VK_NULL_HANDLE,
		.basePipelineIndex		= 0
	};

	VkPipeline vkPipeline{ VK_NULL_HANDLE };
	wil::com_ptr<CVkPipeline> pipeline;
	if (VK_SUCCEEDED(vkCreateGraphicsPipelines(*m_device, *m_pipelineCache, 1, &pipelineCreateInfo, nullptr, &vkPipeline)))
	{
		pipeline = Create<CVkPipeline>(m_device.get(), vkPipeline);
	}
	else
	{
		LogError(LogVulkan) << "Failed to create VkPipeline (graphics).  Error code: " << res << endl;
	}

	auto graphicsPipeline = std::make_shared<GraphicsPipeline>();

	graphicsPipeline->m_device = this;
	graphicsPipeline->m_desc = pipelineDesc;
	graphicsPipeline->m_pipelineState = pipeline;

	return graphicsPipeline;
}


ComputePipelinePtr Device::CreateComputePipeline(const ComputePipelineDesc& pipelineDesc)
{
	// Shaders
	VkPipelineShaderStageCreateInfo shaderStage{};

	Shader* shader = LoadShader(ShaderType::Compute, pipelineDesc.computeShader);
	assert(shader);
	auto shaderModule = CreateShaderModule(shader);

	// Setup bind mapping info for descriptor heaps
	const auto* rootSignatureVK = (const IRootSignatureVK*)pipelineDesc.rootSignature.get();

	if (rootSignatureVK->GetDescriptorManagement() == DescriptorManagement::Heap)
	{
		const auto heapRootSignature = (HeapRootSignature*)rootSignatureVK;
		const ShaderSetAndBindingMapping& shaderSetAndBindingMapping = heapRootSignature->GetShaderSetAndBindingMapping();

		FillShaderStageCreateInfo(shaderStage, *shaderModule, shader, UseDescriptorHeap(), shaderSetAndBindingMapping.compute.info);
	}
	else
	{
		VkShaderDescriptorSetAndBindingMappingInfoEXT info{};
		FillShaderStageCreateInfo(shaderStage, *shaderModule, shader, UseDescriptorHeap(), info);
	}


	// Flags
	VkPipelineCreateFlags flags = UseDescriptorBuffer() ? VK_PIPELINE_CREATE_DESCRIPTOR_BUFFER_BIT_EXT : 0;

	VkComputePipelineCreateInfo pipelineCreateInfo{
		.sType					= VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
		.pNext					= nullptr,
		.flags					= flags,
		.stage					= shaderStage,
		.layout					= rootSignatureVK->GetPipelineLayout(),
		.basePipelineHandle		= VK_NULL_HANDLE,
		.basePipelineIndex		= 0
	};

	// Descriptor heaps
	VkPipelineCreateFlags2CreateInfo pipelineCreateFlags2CI{
		.sType = VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO,
		.pNext = nullptr,
		.flags = VK_PIPELINE_CREATE_2_DESCRIPTOR_HEAP_BIT_EXT
	};

	if (UseDescriptorHeap())
	{
		pipelineCreateInfo.pNext = &pipelineCreateFlags2CI;
	}

	VkPipeline vkPipeline{ VK_NULL_HANDLE };
	wil::com_ptr<CVkPipeline> pipeline;
	if (VK_SUCCEEDED(vkCreateComputePipelines(*m_device, *m_pipelineCache, 1, &pipelineCreateInfo, nullptr, &vkPipeline)))
	{
		pipeline = Create<CVkPipeline>(m_device.get(), vkPipeline);
	}
	else
	{
		LogError(LogVulkan) << "Failed to create VkPipeline (compute).  Error code: " << res << endl;
	}

	auto computePipeline = std::make_shared<ComputePipeline>();

	computePipeline->m_device = this;
	computePipeline->m_desc = pipelineDesc;
	computePipeline->m_pipelineState = pipeline;

	return computePipeline;
}


MeshletPipelinePtr Device::CreateMeshletPipeline(const MeshletPipelineDesc& pipelineDesc)
{
	// Shaders
	vector<VkPipelineShaderStageCreateInfo> shaderStages;

	auto AddShaderStageCreateInfo = [this, &shaderStages](ShaderType type, const ShaderNameAndEntry& shaderAndEntry, const VkShaderDescriptorSetAndBindingMappingInfoEXT& bindMappingInfo)
		{
			if (shaderAndEntry)
			{
				Shader* shader = LoadShader(type, shaderAndEntry);
				assert(shader);
				auto shaderModule = CreateShaderModule(shader);

				VkPipelineShaderStageCreateInfo createInfo{};
				FillShaderStageCreateInfo(createInfo, *shaderModule, shader, UseDescriptorHeap(), bindMappingInfo);
				shaderStages.push_back(createInfo);
			}
		};

	const auto* rootSignatureVK = (const IRootSignatureVK*)pipelineDesc.rootSignature.get();

	if (rootSignatureVK->GetDescriptorManagement() == DescriptorManagement::Heap)
	{
		const auto* heapRootSignature = (HeapRootSignature*)rootSignatureVK;

		const ShaderSetAndBindingMapping& shaderSetAndBindingMapping = heapRootSignature->GetShaderSetAndBindingMapping();

		AddShaderStageCreateInfo(ShaderType::Amplification, pipelineDesc.amplificationShader, shaderSetAndBindingMapping.amplification.info);
		AddShaderStageCreateInfo(ShaderType::Mesh, pipelineDesc.meshShader, shaderSetAndBindingMapping.mesh.info);
		AddShaderStageCreateInfo(ShaderType::Pixel, pipelineDesc.pixelShader, shaderSetAndBindingMapping.pixel.info);
	}
	else
	{
		VkShaderDescriptorSetAndBindingMappingInfoEXT info{};
		AddShaderStageCreateInfo(ShaderType::Amplification, pipelineDesc.amplificationShader, info);
		AddShaderStageCreateInfo(ShaderType::Mesh, pipelineDesc.meshShader, info);
		AddShaderStageCreateInfo(ShaderType::Pixel, pipelineDesc.pixelShader, info);
	}

	// Viewport state
	VkPipelineViewportStateCreateInfo viewportStateInfo{};
	FillViewportState(viewportStateInfo);

	// Rasterizer state
	VkPipelineRasterizationStateCreateInfo rasterizerInfo{};
	FillRasterizerState(rasterizerInfo, pipelineDesc.rasterizerState);

	// Multisample state
	VkPipelineMultisampleStateCreateInfo multisampleInfo{};
	FillMultisampleState(multisampleInfo, pipelineDesc);

	// Depth stencil state
	VkPipelineDepthStencilStateCreateInfo depthStencilInfo{};
	FillDepthStencilState(depthStencilInfo, pipelineDesc.depthStencilState);

	// Blend state
	VkPipelineColorBlendStateCreateInfo blendStateInfo{ .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
	array<VkPipelineColorBlendAttachmentState, 8> blendAttachments;
	FillBlendState(blendStateInfo, blendAttachments, pipelineDesc);

	// Dynamic states
	VkPipelineDynamicStateCreateInfo dynamicStateInfo{};
	vector<VkDynamicState> dynamicStates;
	FillDynamicStates(dynamicStateInfo, dynamicStates, true /*isMeshletState*/, pipelineDesc.variableRateShading);

	// TODO: Check for dynamic rendering support here.  Will need proper extension/feature system.
	const uint32_t numRtvs = (uint32_t)pipelineDesc.rtvFormats.size();
	vector<VkFormat> rtvFormats(numRtvs);
	VkPipelineRenderingCreateInfo dynamicRenderingInfo{};
	FillRenderTargetState(dynamicRenderingInfo, rtvFormats, pipelineDesc);

	// Descriptor heaps
	VkPipelineCreateFlags2CreateInfo pipelineCreateFlags2CI{
		.sType = VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO,
		.pNext = nullptr,
		.flags = VK_PIPELINE_CREATE_2_DESCRIPTOR_HEAP_BIT_EXT
	};

	if (UseDescriptorHeap())
	{
		dynamicRenderingInfo.pNext = &pipelineCreateFlags2CI;
	}

	// Flags
	VkPipelineCreateFlags flags = UseDescriptorBuffer() ? VK_PIPELINE_CREATE_DESCRIPTOR_BUFFER_BIT_EXT : 0;
	
	VkGraphicsPipelineCreateInfo pipelineCreateInfo{
		.sType					= VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
		.pNext					= &dynamicRenderingInfo,
		.flags					= flags,
		.stageCount				= (uint32_t)shaderStages.size(),
		.pStages				= shaderStages.data(),
		.pVertexInputState		= nullptr,
		.pInputAssemblyState	= nullptr,
		.pTessellationState		= nullptr,
		.pViewportState			= &viewportStateInfo,
		.pRasterizationState	= &rasterizerInfo,
		.pMultisampleState		= &multisampleInfo,
		.pDepthStencilState		= &depthStencilInfo,
		.pColorBlendState		= &blendStateInfo,
		.pDynamicState			= &dynamicStateInfo,
		.layout					= rootSignatureVK->GetPipelineLayout(),
		.renderPass				= VK_NULL_HANDLE,
		.subpass				= 0,
		.basePipelineHandle		= VK_NULL_HANDLE,
		.basePipelineIndex		= 0
	};

	VkPipeline vkPipeline{ VK_NULL_HANDLE };
	wil::com_ptr<CVkPipeline> pipeline;
	if (VK_SUCCEEDED(vkCreateGraphicsPipelines(*m_device, *m_pipelineCache, 1, &pipelineCreateInfo, nullptr, &vkPipeline)))
	{
		pipeline = Create<CVkPipeline>(m_device.get(), vkPipeline);
	}
	else
	{
		LogError(LogVulkan) << "Failed to create VkPipeline (meshlet).  Error code: " << res << endl;
	}

	auto meshletPipeline = std::make_shared<MeshletPipeline>();

	meshletPipeline->m_device = this;
	meshletPipeline->m_desc = pipelineDesc;
	meshletPipeline->m_pipelineState = pipeline;

	return meshletPipeline;
}


QueryHeapPtr Device::CreateQueryHeap(const QueryHeapDesc& queryHeapDesc)
{
	VkQueryPipelineStatisticFlags pipelineStatisticFlags = 0;

	if (queryHeapDesc.type == QueryHeapType::PipelineStats)
	{
		pipelineStatisticFlags |= VK_QUERY_PIPELINE_STATISTIC_INPUT_ASSEMBLY_VERTICES_BIT;
		pipelineStatisticFlags |= VK_QUERY_PIPELINE_STATISTIC_INPUT_ASSEMBLY_PRIMITIVES_BIT;
		pipelineStatisticFlags |= VK_QUERY_PIPELINE_STATISTIC_VERTEX_SHADER_INVOCATIONS_BIT;
		pipelineStatisticFlags |= VK_QUERY_PIPELINE_STATISTIC_GEOMETRY_SHADER_INVOCATIONS_BIT;
		pipelineStatisticFlags |= VK_QUERY_PIPELINE_STATISTIC_GEOMETRY_SHADER_PRIMITIVES_BIT;
		pipelineStatisticFlags |= VK_QUERY_PIPELINE_STATISTIC_CLIPPING_INVOCATIONS_BIT;
		pipelineStatisticFlags |= VK_QUERY_PIPELINE_STATISTIC_CLIPPING_PRIMITIVES_BIT;
		pipelineStatisticFlags |= VK_QUERY_PIPELINE_STATISTIC_FRAGMENT_SHADER_INVOCATIONS_BIT;
		pipelineStatisticFlags |= VK_QUERY_PIPELINE_STATISTIC_TESSELLATION_CONTROL_SHADER_PATCHES_BIT;
		pipelineStatisticFlags |= VK_QUERY_PIPELINE_STATISTIC_TESSELLATION_EVALUATION_SHADER_INVOCATIONS_BIT;
		pipelineStatisticFlags |= VK_QUERY_PIPELINE_STATISTIC_COMPUTE_SHADER_INVOCATIONS_BIT;

		// Mesh shader statistics
		if (m_caps.features.meshShaderPipelineStats)
		{
			pipelineStatisticFlags |= VK_QUERY_PIPELINE_STATISTIC_TASK_SHADER_INVOCATIONS_BIT_EXT;
			pipelineStatisticFlags |= VK_QUERY_PIPELINE_STATISTIC_MESH_SHADER_INVOCATIONS_BIT_EXT;
		}
	}

	VkQueryPoolCreateInfo createInfo{
		.sType					= VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
		.queryType				= QueryHeapTypeToVulkan(queryHeapDesc.type),
		.queryCount				= queryHeapDesc.queryCount,
		.pipelineStatistics		= pipelineStatisticFlags
	};

	wil::com_ptr<CVkQueryPool> queryPool;

	VkQueryPool vkQueryPool = VK_NULL_HANDLE;
	if (VK_SUCCEEDED(vkCreateQueryPool(m_device->Get(), &createInfo, nullptr, &vkQueryPool)))
	{
		queryPool = Create<CVkQueryPool>(m_device.get(), vkQueryPool);
	}
	else
	{
		LogError(LogVulkan) << "Failed to create VkQueryPool.  Error code: " << res << endl;
	}

	auto queryHeap = make_shared<QueryHeap>();
	queryHeap->m_desc = queryHeapDesc;
	queryHeap->m_device = this;
	queryHeap->m_pool = queryPool;
	return queryHeap;
}


DescriptorSetPtr Device::CreateDescriptorSet(IDescriptorHeapVK* descriptorHeap, const DescriptorSetDesc& descriptorSetDesc)
{
	std::lock_guard guard(m_descriptorSetMutex);

	VkDescriptorSetLayout vkDescriptorSetLayout = descriptorSetDesc.descriptorSetLayout->GetDescriptorSetLayout()->Get();
	assert(vkDescriptorSetLayout != VK_NULL_HANDLE);

	// TODO: Handle sampler descriptor sets
	const bool isSamplerSet = descriptorSetDesc.rootParameter.IsSamplerTable();
	const DescriptorHeapType heapType = isSamplerSet ? DescriptorHeapType::Sampler : DescriptorHeapType::Resource;
	DescriptorAllocation allocation = descriptorHeap->AllocateDescriptorMemory(heapType, vkDescriptorSetLayout);

	auto descriptorSet = std::make_shared<BufferDescriptorSet>(this, descriptorSetDesc.rootParameter);
	descriptorSet->m_allocation = allocation;
	descriptorSet->m_layout = descriptorSetDesc.descriptorSetLayout;

	return descriptorSet;
}


DescriptorSetPtr Device::CreateDescriptorSet(
	IDescriptorHeapVK* descriptorHeap, 
	const std::vector<PushDataEntry>& pushDataEntries, 
	HeapDescriptorBindingMapPtr registerOffsetMap, 
	const RootParameter& rootParameter)
{
	std::lock_guard guard(m_descriptorSetMutex);

	auto descriptorSet = std::make_shared<HeapDescriptorSet>(this, rootParameter);

	const bool isSamplerTable = rootParameter.IsSamplerTable();
	uint32_t rangeIndex = 0;
	for (const auto& range : rootParameter.table)
	{
		const auto descriptorClass = GetDescriptorClass(range.descriptorType);

		DescriptorAllocation allocation = descriptorHeap->AllocateDescriptors(descriptorClass, range.numDescriptors);

		PushData pushData{ .offset = pushDataEntries[rangeIndex].offset, .value = (uint32_t)allocation.offsetInItems };
		descriptorSet->m_pushData.push_back(pushData);

		descriptorSet->m_rangeAllocations.push_back(allocation);
		descriptorSet->m_registerOffsetMap = registerOffsetMap;

		++rangeIndex;
	}

	return descriptorSet;
}


SamplerPtr Device::CreateSampler(const SamplerDesc& samplerDesc)
{
	const VkSamplerCreateInfo createInfo = FillSamplerCreateInfo(samplerDesc);

	wil::com_ptr<CVkSampler> pSampler;

	size_t hashValue = Utility::HashState(&createInfo);

	std::lock_guard lock(m_samplerMutex);

	auto iter = m_samplerMap.find(hashValue);
	if (iter != m_samplerMap.end())
	{
		pSampler = iter->second;
	}
	else
	{
		VkSampler vkSampler = VK_NULL_HANDLE;
		vkCreateSampler(m_device->Get(), &createInfo, nullptr, &vkSampler);

		pSampler = Create<CVkSampler>(m_device.get(), vkSampler);
	}

	VkDescriptorImageInfo imageInfoSampler{
		.sampler		= pSampler->Get(),
		.imageView		= VK_NULL_HANDLE,
		.imageLayout	= VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
	};

	// Create Sampler
	auto samplerPtr = std::make_shared<Sampler>();
	samplerPtr->m_sampler = pSampler;
	samplerPtr->m_descriptor.ReadSamplerDescriptor(this, pSampler->Get(), createInfo);

	return samplerPtr;
};


TexturePtr Device::CreateTexture1D(const TextureDesc& textureDesc)
{
	return CreateTextureSimple(TextureDimension::Texture1D, textureDesc);
}


TexturePtr Device::CreateTexture2D(const TextureDesc& textureDesc)
{
	return CreateTextureSimple(TextureDimension::Texture2D, textureDesc);
}


TexturePtr Device::CreateTexture3D(const TextureDesc& textureDesc)
{
	return CreateTextureSimple(TextureDimension::Texture3D, textureDesc);
}


GpuBufferPtr Device::CreateBLAS(const RayTracingGeometryDesc& geometryDesc)
{
	vector<RayTracingGeometryDesc> geometryDescs = { geometryDesc };
	return CreateBLAS(geometryDescs, geometryDesc.buildFlags);
}


GpuBufferPtr Device::CreateTransformBuffer(std::span<Math::Matrix4> transforms)
{
	const size_t dataSize = transforms.size() * 12 * sizeof(float);

	GpuBufferDesc desc{
		.name			= "Transform Buffer",
		.resourceType	= ResourceType::StructuredBuffer,
		.memoryAccess	= MemoryAccess::CpuWrite | MemoryAccess::GpuRead,
		.elementCount	= 12 * transforms.size(),
		.elementSize	= sizeof(float),
		.bRayTracingBuildInput = true
	};

	auto buffer = CreateGpuBuffer(desc);

	XMFLOAT3X4* ptr = (XMFLOAT3X4*)buffer->Map();

	for (const auto& transform : transforms)
	{
		XMStoreFloat3x4(ptr, transform);
		ptr++;
	}

	buffer->Unmap();
	return buffer;
}


GpuBufferPtr Device::CreateBLAS(span<RayTracingGeometryDesc> geometryDescs, RayTracingAccelerationStructureFlags buildFlags)
{
	vector<VkAccelerationStructureGeometryKHR> vkAccelerationStructureGeometries;
	vector<uint32_t> primitiveCounts;
	std::vector<VkAccelerationStructureBuildRangeInfoKHR> buildRangeInfos{};
	std::vector<VkAccelerationStructureBuildRangeInfoKHR*> pBuildRangeInfos{};

	constexpr uint32_t transform3x4Size = 12 * sizeof(float);

	for (const auto& geometryDesc : geometryDescs)
	{
		// Vulkan acceleration structure
		VkAccelerationStructureGeometryKHR accelerationStructureGeometry{};
		accelerationStructureGeometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
		accelerationStructureGeometry.flags = RayTracingGeometryFlagsToVulkan(geometryDesc.flags);
		accelerationStructureGeometry.geometryType = RayTracingGeometryTypeToVulkan(geometryDesc.geometryType);

		uint32_t numPrimitives = 0;
		uint32_t transformOffset = 0;
		if (geometryDesc.geometryType == RayTracingGeometryType::Triangles)
		{
			// Make sure the index buffer has an appropriate format
			const auto indexFormat = geometryDesc.triangles.indexFormat;
			assert(indexFormat == Format::R32_UInt || indexFormat == Format::R16_UInt);

			accelerationStructureGeometry.geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
			accelerationStructureGeometry.geometry.triangles.vertexFormat = FormatToVulkan(geometryDesc.triangles.vertexFormat);
			accelerationStructureGeometry.geometry.triangles.vertexData.deviceAddress = geometryDesc.triangles.vertexBuffer;
			accelerationStructureGeometry.geometry.triangles.vertexStride = geometryDesc.triangles.vertexStride;
			accelerationStructureGeometry.geometry.triangles.maxVertex = (uint32_t)geometryDesc.triangles.vertexCount - 1;
			accelerationStructureGeometry.geometry.triangles.indexType = indexFormat == Format::R32_UInt ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16;
			accelerationStructureGeometry.geometry.triangles.indexData.deviceAddress = geometryDesc.triangles.indexBuffer;
			accelerationStructureGeometry.geometry.triangles.transformData.deviceAddress = geometryDesc.triangles.transform3x4;
			transformOffset = geometryDesc.triangles.transformOffset * transform3x4Size;
			numPrimitives = (uint32_t)geometryDesc.triangles.indexCount / 3;
		}
		else if (geometryDesc.geometryType == RayTracingGeometryType::AABBs)
		{
			accelerationStructureGeometry.geometry.aabbs.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_AABBS_DATA_KHR;
			accelerationStructureGeometry.geometry.aabbs.stride = geometryDesc.aabbs.aabbStride;
			accelerationStructureGeometry.geometry.aabbs.data.deviceAddress = geometryDesc.aabbs.aabbBuffer;
			numPrimitives = (uint32_t)geometryDesc.aabbs.aabbCount;
		}
		else
		{
			// TODO
			assert(false);
		}

		vkAccelerationStructureGeometries.push_back(accelerationStructureGeometry);
		primitiveCounts.push_back(numPrimitives);

		VkAccelerationStructureBuildRangeInfoKHR accelerationStructureBuildRangeInfo{
			.primitiveCount		= numPrimitives,
			.primitiveOffset	= 0,
			.firstVertex		= 0,
			.transformOffset	= transformOffset
		};
		buildRangeInfos.push_back(accelerationStructureBuildRangeInfo);
	}

	for (auto& buildRangeInfo : buildRangeInfos)
	{
		pBuildRangeInfos.push_back(&buildRangeInfo);
	}

	// Get size info
	VkAccelerationStructureBuildGeometryInfoKHR accelerationStructureBuildGeometryInfo{
		.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
		.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
		.flags = RayTracingAccelerationStructureFlagsToVulkan(buildFlags),
		.geometryCount = (uint32_t)vkAccelerationStructureGeometries.size(),
		.pGeometries	= vkAccelerationStructureGeometries.data()
	};

	VkAccelerationStructureBuildSizesInfoKHR accelerationStructureBuildSizesInfo{
		.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR
	};

	vkGetAccelerationStructureBuildSizesKHR(
		m_device->Get(),
		VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
		&accelerationStructureBuildGeometryInfo,
		primitiveCounts.data(),
		&accelerationStructureBuildSizesInfo
	);

	// Create a buffer for the acceleration buffer
	auto accelerationStructureBuffer = CreateAccelerationStructureBuffer(accelerationStructureBuildSizesInfo);

	// Create the actual acceleration structure (not populated with data yet)
	VkAccelerationStructureCreateInfoKHR accelerationStructureCreateInfo{
		.sType		= VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
		.buffer		= accelerationStructureBuffer->Get(),
		.size		= accelerationStructureBuildSizesInfo.accelerationStructureSize,
		.type		= VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR
	};

	VkAccelerationStructureKHR vkAccelerationStructure{ VK_NULL_HANDLE };
	vkCreateAccelerationStructureKHR(m_device->Get(), &accelerationStructureCreateInfo, nullptr, &vkAccelerationStructure);

	auto accelerationStructure = Create<CVkAccelerationStructure>(m_device.get(), vkAccelerationStructure);

	// Create a small scratch buffer for use in the build
	auto scratchBuffer = CreateRayTracingScratchBuffer(accelerationStructureBuildSizesInfo);

	// Finally, we're ready to build the acceleration structure
	VkAccelerationStructureBuildGeometryInfoKHR accelerationBuildGeometryInfo{
		.sType						= VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
		.type						= VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
		.flags						= RayTracingAccelerationStructureFlagsToVulkan(buildFlags),
		.mode						= VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
		.dstAccelerationStructure	= accelerationStructure->Get(),
		.geometryCount				= (uint32_t)vkAccelerationStructureGeometries.size(),
		.pGeometries				= vkAccelerationStructureGeometries.data(),
		.scratchData				= { .deviceAddress = scratchBuffer->GetBufferDeviceAddress() }
	};

	// Fire off a one-shot command buffer to create the acceleration structure on the GPU
	RayTracingBuildInfo buildInfo{
		.buildGeometryInfo	= accelerationBuildGeometryInfo,
		.rangeInfos			= pBuildRangeInfos
	};
	CommandContext::BuildAccelerationStructure(&buildInfo);

	// We have to get the acceleration structure device address in a particular way.
	VkAccelerationStructureDeviceAddressInfoKHR accelerationDeviceAddressInfo{
		.sType					= VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR,
		.accelerationStructure	= accelerationStructure->Get()
	};
	auto accelStructureDeviceAddress = vkGetAccelerationStructureDeviceAddressKHR(m_device->Get(), &accelerationDeviceAddressInfo);

	// Create Luna Vulkan GpuBuffer for the BLAS
	GpuBufferDesc gpuBufferDesc{
		.name			= "BLAS",
		.resourceType	= ResourceType::AccelerationStructure,
		.usageState		= ResourceState::GenericRead,
		.elementSize	= accelerationStructureBuildSizesInfo.accelerationStructureSize
	};

	auto gpuBuffer = std::make_shared<GpuBuffer>(
		gpuBufferDesc, 
		accelerationStructureBuffer.get(), 
		accelerationStructure.get(), 
		accelerationStructureBuffer->GetBufferDeviceAddress(),
		accelStructureDeviceAddress,
		false);

	return gpuBuffer;
}


GpuBufferPtr Device::CreateTLAS(const RayTracingTLASDesc& tlasDesc)
{
	// Build the instance buffer
	vector<VkAccelerationStructureInstanceKHR> instances;
	for (const auto& instance : tlasDesc.instances)
	{
		GpuBuffer* blas = (GpuBuffer*)instance.blas.get();

		VkAccelerationStructureInstanceKHR instanceDesc{};

		// Luna matrices store columns (basis vectors + translation in W).  VkTransformMatrixKHR is a row-major
		// 3x4 with translation in column 3, so copy the first three rows of the transpose.
		const Math::Matrix4 rowMajorTransform = Math::Transpose(instance.transform);

		instanceDesc.transform.matrix[0][0] = rowMajorTransform.GetX().GetX();
		instanceDesc.transform.matrix[0][1] = rowMajorTransform.GetX().GetY();
		instanceDesc.transform.matrix[0][2] = rowMajorTransform.GetX().GetZ();
		instanceDesc.transform.matrix[0][3] = rowMajorTransform.GetX().GetW();

		instanceDesc.transform.matrix[1][0] = rowMajorTransform.GetY().GetX();
		instanceDesc.transform.matrix[1][1] = rowMajorTransform.GetY().GetY();
		instanceDesc.transform.matrix[1][2] = rowMajorTransform.GetY().GetZ();
		instanceDesc.transform.matrix[1][3] = rowMajorTransform.GetY().GetW();

		instanceDesc.transform.matrix[2][0] = rowMajorTransform.GetZ().GetX();
		instanceDesc.transform.matrix[2][1] = rowMajorTransform.GetZ().GetY();
		instanceDesc.transform.matrix[2][2] = rowMajorTransform.GetZ().GetZ();
		instanceDesc.transform.matrix[2][3] = rowMajorTransform.GetZ().GetW();

		instanceDesc.instanceCustomIndex = instance.instanceID;
		instanceDesc.mask = instance.instanceMask;
		instanceDesc.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
		instanceDesc.accelerationStructureReference = blas->GetAccelerationStructureDeviceAddress();
		instances.push_back(instanceDesc);
	}

	auto instanceBuffer = CreateRayTracingInstanceBuffer(instances.size() * sizeof(VkAccelerationStructureInstanceKHR), instances.data(), "Ray Tracing Instance Buffer");

	VkAccelerationStructureGeometryKHR accelerationStructureGeometry{
		.sType			= VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
		.geometryType	= VK_GEOMETRY_TYPE_INSTANCES_KHR,
		.flags			= VK_GEOMETRY_OPAQUE_BIT_KHR
	};
	accelerationStructureGeometry.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
	accelerationStructureGeometry.geometry.instances.arrayOfPointers = VK_FALSE;
	accelerationStructureGeometry.geometry.instances.data.deviceAddress = instanceBuffer->GetBufferDeviceAddress();

	// Get size info
	VkAccelerationStructureBuildGeometryInfoKHR accelerationStructureBuildGeometryInfo{
		.sType			= VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
		.type			= VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,
		.flags			= RayTracingAccelerationStructureFlagsToVulkan(tlasDesc.buildFlags),
		.geometryCount	= 1,
		.pGeometries	= &accelerationStructureGeometry
	};

	const uint32_t numPrimitives = (uint32_t)tlasDesc.instances.size();
	VkAccelerationStructureBuildSizesInfoKHR accelerationStructureBuildSizesInfo{
		.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR
	};

	vkGetAccelerationStructureBuildSizesKHR(
		m_device->Get(),
		VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
		&accelerationStructureBuildGeometryInfo,
		&numPrimitives,
		&accelerationStructureBuildSizesInfo
	);

	// Create a buffer for the acceleration buffer
	auto accelerationStructureBuffer = CreateAccelerationStructureBuffer(accelerationStructureBuildSizesInfo);

	// Create the actual acceleration structure (not populated with data yet)
	VkAccelerationStructureCreateInfoKHR accelerationStructureCreateInfo{
		.sType		= VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
		.buffer		= accelerationStructureBuffer->Get(),
		.size		= accelerationStructureBuildSizesInfo.accelerationStructureSize,
		.type		= VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR
	};

	VkAccelerationStructureKHR vkAccelerationStructure{ VK_NULL_HANDLE };
	vkCreateAccelerationStructureKHR(m_device->Get(), &accelerationStructureCreateInfo, nullptr, &vkAccelerationStructure);

	auto accelerationStructure = Create<CVkAccelerationStructure>(m_device.get(), vkAccelerationStructure);

	// Create a small scratch buffer for use in the build
	auto scratchBuffer = CreateRayTracingScratchBuffer(accelerationStructureBuildSizesInfo);

	// Finally, we're ready to build the acceleration structure
	VkAccelerationStructureBuildGeometryInfoKHR accelerationBuildGeometryInfo{
		.sType						= VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
		.type						= VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,
		.flags						= RayTracingAccelerationStructureFlagsToVulkan(tlasDesc.buildFlags),
		.mode						= VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
		.dstAccelerationStructure	= accelerationStructure->Get(),
		.geometryCount				= 1,
		.pGeometries				= &accelerationStructureGeometry,
		.scratchData				= { .deviceAddress = scratchBuffer->GetBufferDeviceAddress() }
	};

	VkAccelerationStructureBuildRangeInfoKHR accelerationStructureBuildRangeInfo{
		.primitiveCount = numPrimitives,
		.primitiveOffset = 0,
		.firstVertex = 0,
		.transformOffset = 0
	};
	vector<VkAccelerationStructureBuildRangeInfoKHR*> rangeInfos = { &accelerationStructureBuildRangeInfo };

	// Fire off a one-shot command buffer to create the acceleration structure on the GPU
	RayTracingBuildInfo buildInfo{
		.buildGeometryInfo	= accelerationBuildGeometryInfo,
		.rangeInfos			= rangeInfos
	};
	CommandContext::BuildAccelerationStructure(&buildInfo);

	// We have to get the acceleration structure device address in a particular way.
	VkAccelerationStructureDeviceAddressInfoKHR accelerationDeviceAddressInfo{
		.sType					= VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR,
		.accelerationStructure	= accelerationStructure->Get()
	};
	auto accelStructureDeviceAddress = vkGetAccelerationStructureDeviceAddressKHR(m_device->Get(), &accelerationDeviceAddressInfo);

	// Create Luna Vulkan GpuBuffer for the TLAS
	GpuBufferDesc gpuBufferDesc{
		.name			= "TLAS",
		.resourceType	= ResourceType::AccelerationStructure,
		.usageState		= ResourceState::GenericRead,
		.elementSize	= accelerationStructureBuildSizesInfo.accelerationStructureSize
	};

	auto gpuBuffer = std::make_shared<GpuBuffer>(
		gpuBufferDesc,
		accelerationStructureBuffer.get(),
		accelerationStructure.get(),
		accelerationStructureBuffer->GetBufferDeviceAddress(),
		accelStructureDeviceAddress,
		false);

	gpuBuffer->InitializeDescriptors(this, true, false);

	return gpuBuffer;
}


RayTracingPipelinePtr Device::CreateRayTracingPipeline(const RayTracingPipelineDesc& pipelineDesc)
{
	// Load and setup shaders
	vector<Shader*> shaders;
	vector<VkPipelineShaderStageCreateInfo> shaderStages;

	auto AddShaderStageCreateInfo = [this, &shaderStages, &shaders](ShaderType type, const ShaderNameAndEntry& shaderAndEntry, const VkShaderDescriptorSetAndBindingMappingInfoEXT& bindMappingInfo)
		{
			if (shaderAndEntry)
			{
				Shader* shader = LoadShader(type, shaderAndEntry);
				assert(shader);

				shaders.push_back(shader);

				auto shaderModule = CreateShaderModule(shader);

				VkPipelineShaderStageCreateInfo createInfo{};
				FillShaderStageCreateInfo(createInfo, *shaderModule, shader, UseDescriptorHeap(), bindMappingInfo);
				shaderStages.push_back(createInfo);
			}
		};

	const auto* rootSignatureVK = (const IRootSignatureVK*)pipelineDesc.rootSignature.get();

	if (rootSignatureVK->GetDescriptorManagement() == DescriptorManagement::Heap)
	{
		const auto* heapRootSignature = (HeapRootSignature*)rootSignatureVK;

		const ShaderSetAndBindingMapping& shaderSetAndBindingMapping = heapRootSignature->GetShaderSetAndBindingMapping();

		// RayGeneration shaders
		for (const auto& libraryEntry : pipelineDesc.rayGenShaders)
		{
			assert(libraryEntry.type == ShaderType::RayGeneration);
			AddShaderStageCreateInfo(libraryEntry.type, libraryEntry.shaderNameAndEntry, shaderSetAndBindingMapping.raygen.info);
		}

		// Miss shaders
		for (const auto& libraryEntry : pipelineDesc.missShaders)
		{
			assert(libraryEntry.type == ShaderType::Miss);
			AddShaderStageCreateInfo(libraryEntry.type, libraryEntry.shaderNameAndEntry, shaderSetAndBindingMapping.miss.info);
		}

		// Callable shaders
		for (const auto& libraryEntry : pipelineDesc.callableShaders)
		{
			assert(libraryEntry.type == ShaderType::Callable);
			AddShaderStageCreateInfo(libraryEntry.type, libraryEntry.shaderNameAndEntry, shaderSetAndBindingMapping.miss.info);
		}

		// Hit group shaders
		for (const auto& libraryEntry : pipelineDesc.hitGroupShaders)
		{
			switch (libraryEntry.type)
			{
			case ShaderType::AnyHit:
				AddShaderStageCreateInfo(libraryEntry.type, libraryEntry.shaderNameAndEntry, shaderSetAndBindingMapping.anyhit.info);
				break;

			case ShaderType::ClosestHit:
				AddShaderStageCreateInfo(libraryEntry.type, libraryEntry.shaderNameAndEntry, shaderSetAndBindingMapping.closesthit.info);
				break;

			case ShaderType::Intersection:
				AddShaderStageCreateInfo(libraryEntry.type, libraryEntry.shaderNameAndEntry, shaderSetAndBindingMapping.intersection.info);
				break;

			default:
				assert(false);
				break;
			}
		}
	}
	else
	{
		VkShaderDescriptorSetAndBindingMappingInfoEXT info{};

		// RayGeneration shaders
		for (const auto& libraryEntry : pipelineDesc.rayGenShaders)
		{
			assert(libraryEntry.type == ShaderType::RayGeneration);
			AddShaderStageCreateInfo(libraryEntry.type, libraryEntry.shaderNameAndEntry, info);
		}

		// Miss shaders
		for (const auto& libraryEntry : pipelineDesc.missShaders)
		{
			assert(libraryEntry.type == ShaderType::Miss);
			AddShaderStageCreateInfo(libraryEntry.type, libraryEntry.shaderNameAndEntry, info);
		}

		// Callable shaders
		for (const auto& libraryEntry : pipelineDesc.callableShaders)
		{
			assert(libraryEntry.type == ShaderType::Callable);
			AddShaderStageCreateInfo(libraryEntry.type, libraryEntry.shaderNameAndEntry, info);
		}

		// Hit group shaders
		for (const auto& libraryEntry : pipelineDesc.hitGroupShaders)
		{
			switch (libraryEntry.type)
			{
			case ShaderType::AnyHit:
				AddShaderStageCreateInfo(libraryEntry.type, libraryEntry.shaderNameAndEntry, info);
				break;

			case ShaderType::ClosestHit:
				AddShaderStageCreateInfo(libraryEntry.type, libraryEntry.shaderNameAndEntry, info);
				break;

			case ShaderType::Intersection:
				AddShaderStageCreateInfo(libraryEntry.type, libraryEntry.shaderNameAndEntry, info);
				break;

			default:
				assert(false);
				break;
			}
		}
	}

	// Setup shader groups
	vector<VkRayTracingShaderGroupCreateInfoKHR> shaderGroupInfos;
	
	// Counts of shaders
	uint32_t numRayGenShaders = (uint32_t)pipelineDesc.rayGenShaders.size();
	uint32_t numMissShaders = (uint32_t)pipelineDesc.missShaders.size();
	uint32_t numCallableShaders = (uint32_t)pipelineDesc.callableShaders.size();
	uint32_t numHitGroupShaders = (uint32_t)pipelineDesc.hitGroupShaders.size();

	// Ray generation shader groups
	for(uint32_t shaderIndex = 0; shaderIndex < numRayGenShaders; ++shaderIndex)
	{
		VkRayTracingShaderGroupCreateInfoKHR rayGenGroupInfo{
			.sType					= VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR,
			.type					= VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR,
			.generalShader			= shaderIndex,
			.closestHitShader		= VK_SHADER_UNUSED_KHR,
			.anyHitShader			= VK_SHADER_UNUSED_KHR,
			.intersectionShader		= VK_SHADER_UNUSED_KHR
		};
		shaderGroupInfos.push_back(rayGenGroupInfo);
	}

	// Miss shader groups
	for(uint32_t shaderIndex = 0; shaderIndex < numMissShaders; ++shaderIndex)
	{
		const uint32_t offset = numRayGenShaders;

		VkRayTracingShaderGroupCreateInfoKHR missGroupInfo{
			.sType					= VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR,
			.type					= VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR,
			.generalShader			= shaderIndex + offset,
			.closestHitShader		= VK_SHADER_UNUSED_KHR,
			.anyHitShader			= VK_SHADER_UNUSED_KHR,
			.intersectionShader		= VK_SHADER_UNUSED_KHR
		};
		shaderGroupInfos.push_back(missGroupInfo);
	}

	// Callable shader groups
	for (uint32_t shaderIndex = 0; shaderIndex < numCallableShaders; ++shaderIndex)
	{
		const uint32_t offset = numRayGenShaders + numMissShaders;

		VkRayTracingShaderGroupCreateInfoKHR callableGroupInfo{
			.sType					= VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR,
			.type					= VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR,
			.generalShader			= shaderIndex + offset,
			.closestHitShader		= VK_SHADER_UNUSED_KHR,
			.anyHitShader			= VK_SHADER_UNUSED_KHR,
			.intersectionShader		= VK_SHADER_UNUSED_KHR
		};
		shaderGroupInfos.push_back(callableGroupInfo);
	}

	const uint32_t hitGroupOffset = numRayGenShaders + numMissShaders + numCallableShaders;

	// Hit groups
	const uint32_t numHitGroups = (uint32_t)pipelineDesc.hitGroups.size();

	for (uint32_t hitGroupIndex = 0; hitGroupIndex < numHitGroups; ++hitGroupIndex)
	{
		VkRayTracingShaderGroupCreateInfoKHR groupInfo{
			.sType				= VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR,
			.generalShader		= VK_SHADER_UNUSED_KHR,
			.closestHitShader	= VK_SHADER_UNUSED_KHR,
			.anyHitShader		= VK_SHADER_UNUSED_KHR,
			.intersectionShader = VK_SHADER_UNUSED_KHR
		};

		// Loop over the indices in the hit group
		for (uint32_t j = 0; j < 3; ++j)
		{
			int32_t lookupIndex = pipelineDesc.hitGroups[hitGroupIndex].shaderIndices[j];
			if (lookupIndex == -1)
				continue;

			lookupIndex += hitGroupOffset;

			Shader* shader = shaders[lookupIndex];

			const auto shaderType = shader->GetShaderType();

			switch (shaderType)
			{
			case ShaderType::RayGeneration:
			case ShaderType::Miss:
			case ShaderType::Callable:
				// Shouldn't have these shader types in hit groups.
				assert(false);
				break;

			case ShaderType::AnyHit:
				groupInfo.anyHitShader = lookupIndex;
				break;

			case ShaderType::ClosestHit:
				groupInfo.closestHitShader = lookupIndex;
				break;

			case ShaderType::Intersection:
				groupInfo.intersectionShader = lookupIndex;
				break;
			}
		}

		if (groupInfo.intersectionShader != VK_SHADER_UNUSED_KHR)
			groupInfo.type = VK_RAY_TRACING_SHADER_GROUP_TYPE_PROCEDURAL_HIT_GROUP_KHR;
		else if (groupInfo.generalShader != VK_SHADER_UNUSED_KHR)
			groupInfo.type = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR;
		else
			groupInfo.type = VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR;

		shaderGroupInfos.push_back(groupInfo);
	}

	VkRayTracingPipelineInterfaceCreateInfoKHR interfaceCreateInfo{ 
		.sType								= VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_INTERFACE_CREATE_INFO_KHR,
		.maxPipelineRayPayloadSize			= pipelineDesc.maxPayloadSize,
		.maxPipelineRayHitAttributeSize		= pipelineDesc.maxRayHitAttributeSize
	};
	
	VkRayTracingPipelineCreateInfoKHR createInfo = { VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR };
	createInfo.stageCount = (uint32_t)shaderStages.size();
	createInfo.pStages = shaderStages.data();
	createInfo.groupCount = (uint32_t)shaderGroupInfos.size();
	createInfo.pGroups = shaderGroupInfos.data();
	createInfo.maxPipelineRayRecursionDepth = pipelineDesc.maxRecursionDepth;
	createInfo.pLibraryInterface = &interfaceCreateInfo;
	createInfo.layout = rootSignatureVK->GetPipelineLayout();
	createInfo.basePipelineIndex = -1;
	createInfo.flags = RayTracingPipelineFlagsToVulkan(pipelineDesc.flags);

	VkPipelineCreateFlags2CreateInfo flags2
	{ 
		.sType = VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO 
	};
	if (UseDescriptorHeap())
	{
		flags2.flags = createInfo.flags | VK_PIPELINE_CREATE_2_DESCRIPTOR_HEAP_BIT_EXT;
		createInfo.pNext = &flags2;
	}
	else
	{
		createInfo.flags |= VK_PIPELINE_CREATE_DESCRIPTOR_BUFFER_BIT_EXT;
	}

	VkPipeline vkPipeline{ VK_NULL_HANDLE };
	wil::com_ptr<CVkPipeline> pipeline;
	if (VK_SUCCEEDED(vkCreateRayTracingPipelinesKHR(*m_device, VK_NULL_HANDLE, *m_pipelineCache, 1, &createInfo, nullptr, &vkPipeline)))
	{
		pipeline = Create<CVkPipeline>(m_device.get(), vkPipeline);
	}
	else
	{
		LogError(LogVulkan) << "Failed to create VkPipeline (ray tracing).  Error code: " << res << endl;
	}

	// Create and return the Luna RayTracingPipeline object
	auto raytracingPipeline = std::make_shared<RayTracingPipeline>(pipelineDesc, pipeline.get());
	raytracingPipeline->GatherShaderIdentifiers(this, numRayGenShaders, numMissShaders, numCallableShaders, numHitGroups);
	return raytracingPipeline;
}


ShaderBindingTablePtr Device::CreateShaderBindingTable(const ShaderBindingTableDesc& sbtDesc, RayTracingPipelinePtr pipeline)
{
	// Get the SBT alignment and the size of each SBT record
	const size_t shaderGroupIdentifierSize = m_caps.shaderStage.rayTracing.shaderGroupIdentifierSize;
	const size_t tableAlignment = m_caps.memoryAlignment.shaderBindingTable;
	const uint32_t sbtRecordStride = (uint32_t)Math::AlignUp(shaderGroupIdentifierSize, tableAlignment);

	RayTracingPipeline* pipelineVK = (RayTracingPipeline*)pipeline.get();

	// SBTBuffers
	SBTBuffer rayGenSBTBuffer{};
	SBTBuffer missSBTBuffer{};
	SBTBuffer hitGroupSBTBuffer{};
	SBTBuffer callableSBTBuffer{};

	// Lambda helper to allocate SBT buffer
	auto AllocateSBTBuffer = [this, tableAlignment](size_t size, const string& name) -> GpuBufferPtr
		{
			// Describe buffer
			GpuBufferDesc bufferDesc{
				.name					= name,
				.resourceType			= ResourceType::UploadBuffer,
				.memoryAccess			= MemoryAccess::CpuWrite | MemoryAccess::GpuRead,
				.elementSize			= size,
				.bShaderBindingTable	= true
			};

			VkBufferCreateInfo bufferCreateInfo{
				.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
				.size = size,
				.usage = VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT
			};
			SetConcurrentSharingMode(bufferCreateInfo);

			VmaAllocationCreateInfo allocCreateInfo{};
			allocCreateInfo.flags = GetMemoryFlags(bufferDesc.memoryAccess);
			allocCreateInfo.usage = GetMemoryUsage(bufferDesc.memoryAccess);
			allocCreateInfo.minAlignment = tableAlignment;

			VkBuffer vkBuffer{ VK_NULL_HANDLE };
			VmaAllocation vmaBufferAllocation{ VK_NULL_HANDLE };

			auto res = vmaCreateBuffer(*m_allocator, &bufferCreateInfo, &allocCreateInfo, &vkBuffer, &vmaBufferAllocation, nullptr);
			assert(res == VK_SUCCESS);

			SetDebugName(*m_device, vkBuffer, name);

			auto buffer = Create<CVkBuffer>(m_device.get(), m_allocator.get(), vkBuffer, vmaBufferAllocation, bufferCreateInfo.size);

			// Create Luna Vulkan GpuBuffer for shader binding table
			const uint64_t bufferDeviceAddress = GetBufferDeviceAddress(m_device->Get(), vkBuffer);
			const bool isCpuWriteable = HasFlag(bufferDesc.memoryAccess, MemoryAccess::CpuWrite);

			auto gpuBuffer = std::make_shared<GpuBuffer>(bufferDesc, buffer.get(), bufferDeviceAddress, isCpuWriteable, false);

			return gpuBuffer;
		};

	// Ray gen table
	if (!sbtDesc.rayGenShaders.empty())
	{
		const size_t dataSize = sbtDesc.GetRayGenDataSize();
		const size_t tableSize = sbtRecordStride + dataSize;

		auto gpuBuffer = AllocateSBTBuffer(tableSize, "RayGen Table");

		// Get the ray generation shader index
		const uint32_t shaderIndex = sbtDesc.rayGenShaders[0].id;

		// Copy the shader record
		std::byte* mem = (std::byte*)gpuBuffer->Map();
		memcpy(mem, pipelineVK->GetRayGenShaderIdentifier(shaderIndex), shaderGroupIdentifierSize);
		// Copy extra shader data
		if (dataSize > 0)
		{
			memcpy(mem + shaderGroupIdentifierSize, sbtDesc.rayGenShaders[0].data, sbtDesc.rayGenShaders[0].size);
		}
		gpuBuffer->Unmap();

		// Setup the SBTBuffer
		rayGenSBTBuffer.buffer = gpuBuffer;
		rayGenSBTBuffer.bufferAddress = gpuBuffer->GetGpuAddress();
		rayGenSBTBuffer.size = tableSize;
		rayGenSBTBuffer.stride = sbtRecordStride;
	}

	// Miss table
	if (!sbtDesc.missShaders.empty())
	{
		const size_t dataSize = sbtDesc.GetMissDataSize();
		const size_t tableStride = Math::AlignUp(shaderGroupIdentifierSize + dataSize, shaderGroupIdentifierSize);
		const size_t tableSize = tableStride * sbtDesc.missShaders.size();

		auto gpuBuffer = AllocateSBTBuffer(tableSize, "Miss Table");

		std::byte* mem = (std::byte*)gpuBuffer->Map();

		for (uint32_t i = 0; i < (uint32_t)sbtDesc.missShaders.size(); ++i)
		{
			// Get the miss shader index
			const uint32_t shaderIndex = sbtDesc.missShaders[i].id;

			// Copy the shader record
			memcpy(mem, pipelineVK->GetMissShaderIdentifier(shaderIndex), shaderGroupIdentifierSize);
			// Copy extra shader data
			if (dataSize > 0)
			{
				memcpy(mem + shaderGroupIdentifierSize, sbtDesc.missShaders[i].data, sbtDesc.missShaders[i].size);
			}
			mem += tableStride;
		}

		gpuBuffer->Unmap();

		// Setup the SBTBuffer
		missSBTBuffer.buffer = gpuBuffer;
		missSBTBuffer.bufferAddress = gpuBuffer->GetGpuAddress();
		missSBTBuffer.size = tableSize;
		missSBTBuffer.stride = tableStride;
	}

	// Callable table
	if (!sbtDesc.callableShaders.empty())
	{
		const size_t dataSize = sbtDesc.GetCallableDataSize();
		const size_t tableStride = Math::AlignUp(shaderGroupIdentifierSize + dataSize, shaderGroupIdentifierSize);
		const size_t tableSize = tableStride * sbtDesc.callableShaders.size();

		auto gpuBuffer = AllocateSBTBuffer(tableSize, "Callable Table");

		std::byte* mem = (std::byte*)gpuBuffer->Map();

		for (uint32_t i = 0; i < (uint32_t)sbtDesc.callableShaders.size(); ++i)
		{
			// Get the miss shader index
			const uint32_t shaderIndex = sbtDesc.callableShaders[i].id;

			// Copy the shader record
			memcpy(mem, pipelineVK->GetCallableShaderIdentifier(shaderIndex), shaderGroupIdentifierSize);
			// Copy extra shader data
			if (dataSize > 0)
			{
				memcpy(mem + shaderGroupIdentifierSize, sbtDesc.callableShaders[i].data, sbtDesc.callableShaders[i].size);
			}
			mem += tableStride;
		}

		gpuBuffer->Unmap();

		// Setup the SBTBuffer
		callableSBTBuffer.buffer = gpuBuffer;
		callableSBTBuffer.bufferAddress = gpuBuffer->GetGpuAddress();
		callableSBTBuffer.size = tableSize;
		callableSBTBuffer.stride = tableStride;
	}

	// Hit group table
	if (!sbtDesc.hitGroups.empty())
	{
		const size_t dataSize = sbtDesc.GetHitGroupDataSize();
		const size_t tableStride = Math::AlignUp(shaderGroupIdentifierSize + dataSize, shaderGroupIdentifierSize);
		const size_t tableSize = tableStride * sbtDesc.hitGroups.size();

		auto gpuBuffer = AllocateSBTBuffer(tableSize, "Hit Group Table");

		std::byte* mem = (std::byte*)gpuBuffer->Map();

		for (uint32_t i = 0; i < (uint32_t)sbtDesc.hitGroups.size(); ++i)
		{
			// Get the hit group index
			const uint32_t shaderIndex = sbtDesc.hitGroups[i].id;

			// Copy the hit group record
			memcpy(mem, pipelineVK->GetHitGroupIdentifier(shaderIndex), shaderGroupIdentifierSize);
			// Copy extra shader data
			if (dataSize > 0)
			{
				memcpy(mem + shaderGroupIdentifierSize, sbtDesc.hitGroups[i].data, sbtDesc.hitGroups[i].size);
			}
			mem += tableStride;
		}

		gpuBuffer->Unmap();

		// Setup the SBTBuffer
		hitGroupSBTBuffer.buffer = gpuBuffer;
		hitGroupSBTBuffer.bufferAddress = gpuBuffer->GetGpuAddress();
		hitGroupSBTBuffer.size = tableSize;
		hitGroupSBTBuffer.stride = tableStride;
	}

	// Create and return ShaderBindingTable
	auto shaderBindingTable = make_shared<ShaderBindingTable>(rayGenSBTBuffer, missSBTBuffer, callableSBTBuffer, hitGroupSBTBuffer);

	return shaderBindingTable;
}


ITexture* Device::CreateUninitializedTexture(const std::string& name, const std::string& mapKey)
{
	TextureDesc desc{};

	Texture* tex = new Texture(desc, this, nullptr, name);
	tex->m_mapKey = mapKey;
	return tex;
}


bool Device::InitializeTexture(ITexture* texture, const TextureInitializer& texInit)
{
	Texture* textureVK = (Texture*)texture;
	assert(textureVK != nullptr);

	const ResourceType type = TextureDimensionToResourceType(texInit.dimension);
	const bool isCubemap = HasAnyFlag(type, ResourceType::TextureCube_Type);
	const bool isVolume = HasFlag(type, ResourceType::Texture3D);
	uint32_t effectiveArraySize = texInit.arraySizeOrDepth;
	if (type == ResourceType::TextureCube)
	{
		effectiveArraySize = 1;
	}
	else if (type == ResourceType::TextureCube_Array)
	{
		effectiveArraySize /= 6;
	}
	
	textureVK->m_device = this;
	textureVK->m_type = type;
	textureVK->m_usageState = ResourceState::Undefined;
	textureVK->m_width = texInit.width;
	textureVK->m_height = texInit.height;
	textureVK->m_arraySizeOrDepth = effectiveArraySize;
	textureVK->m_numMips = texInit.numMips;
	textureVK->m_numSamples = 1;
	textureVK->m_format = texInit.format;

	// Create image
	ImageDesc imageDesc{
		.name				= textureVK->m_name,
		.width				= texInit.width,
		.height				= texInit.height,
		.arraySizeOrDepth	= texInit.arraySizeOrDepth,
		.format				= texInit.format,
		.numMips			= texInit.numMips,
		.numSamples			= 1,
		.resourceType		= textureVK->m_type,
		.imageUsage			= GpuImageUsage::ShaderResource | GpuImageUsage::CopyDest,
		.memoryAccess		= MemoryAccess::GpuReadWrite,
		// Read-only textures can be sampled from any queue.  They gain little from compression,
		// so it's cheap to share them across queue families.
		.multiQueueAccess	= true
	};

	textureVK->m_image = CreateImage(imageDesc);

	// Shader resource view
	ImageViewDesc imageViewDesc{
		.image				= textureVK->m_image.get(),
		.name				= textureVK->m_name,
		.resourceType		= textureVK->GetResourceType(),
		.imageUsage			= GpuImageUsage::ShaderResource,
		.format				= textureVK->GetFormat(),
		.imageAspect		= ImageAspect::Color,
		.mipCount			= textureVK->GetNumMips(),
		.arraySize			= isVolume ? 1 : texInit.arraySizeOrDepth
	};
	auto imageView = CreateImageView(imageViewDesc);
	auto imageViewCreateInfo = GetImageViewCreateInfo(imageViewDesc);

	// Setup descriptor
	textureVK->m_descriptor.ReadSampledImageDescriptor(this, imageViewCreateInfo, imageView->Get());

	// Copy initial data
	TexturePtr temp = texture;
	CommandContext::InitializeTexture(temp, texInit);

	return true;
}


ColorBufferPtr Device::CreateColorBufferFromSwapChainImage(CVkImage* swapChainImage, uint32_t width, uint32_t height, Format format, uint32_t imageIndex)
{
	const std::string name = std::format("Primary Swapchain Image {}", imageIndex);

	// Swapchain image
	ColorBufferDesc colorBufferDesc{
		.name		= name,
		.width		= width,
		.height		= height,
		.format		= format
	};

	SetDebugName(*m_device, swapChainImage->Get(), name);

	// RTV view
	ImageViewDesc imageViewDesc{
		.image				= swapChainImage,
		.name				= std::format("Primary Swapchain {} RTV Image View", imageIndex),
		.resourceType		= ResourceType::Texture2D,
		.imageUsage			= GpuImageUsage::RenderTarget,
		.format				= format,
		.imageAspect		= ImageAspect::Color,
		.baseMipLevel		= 0,
		.mipCount			= 1,
		.baseArraySlice		= 0,
		.arraySize			= 1
	};

	auto imageViewRtv = CreateImageView(imageViewDesc);

	// SRV view
	imageViewDesc
		.SetImageUsage(GpuImageUsage::ShaderResource)
		.SetName(std::format("Primary SwapChain {} SRV Image View", imageIndex));

	auto imageViewSrv = CreateImageView(imageViewDesc);

	// Create Luna Vulkan ColorBuffer object for swapchain
	auto colorBuffer = std::make_shared<Luna::VK::ColorBuffer>(colorBufferDesc, swapChainImage, imageViewRtv.get(), imageViewSrv.get());

	colorBuffer->InitializeDescriptors(this, false);

	return colorBuffer;
}


wil::com_ptr<CVkBuffer> Device::CreateDescriptorHeapBuffer(DescriptorHeapType type, size_t bufferSize)
{
	VkBufferUsageFlags extraFlags = VK_BUFFER_USAGE_DESCRIPTOR_HEAP_BIT_EXT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

	VmaAllocationCreateInfo allocCreateInfo{};
	const MemoryAccess memoryAccess = MemoryAccess::CpuWrite | MemoryAccess::GpuRead;
	allocCreateInfo.flags = GetMemoryFlags(memoryAccess);
	allocCreateInfo.usage = GetMemoryUsage(memoryAccess);

	VkBuffer vkBuffer{ VK_NULL_HANDLE };
	VmaAllocation vmaBufferAllocation{ VK_NULL_HANDLE };

	VkBufferCreateInfo bufferCreateInfo{
		.sType	= VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
		.size	= bufferSize,
		.usage	= extraFlags
	};
	SetConcurrentSharingMode(bufferCreateInfo);

	auto res = vmaCreateBuffer(*m_allocator, &bufferCreateInfo, &allocCreateInfo, &vkBuffer, &vmaBufferAllocation, nullptr);
	assert(res == VK_SUCCESS);

	if (type == DescriptorHeapType::Resource)
	{
		SetDebugName(*m_device, vkBuffer, "Descriptor Heap [Resource]");
	}
	else
	{
		SetDebugName(*m_device, vkBuffer, "Descriptor Heap [Sampler]");
	}

	uint64_t bufferDeviceAddress = GetBufferDeviceAddress(m_device->Get(), vkBuffer);

	auto buffer = Create<CVkBuffer>(m_device.get(), m_allocator.get(), vkBuffer, vmaBufferAllocation, bufferSize, bufferDeviceAddress);

	return buffer;
}


wil::com_ptr<CVkBuffer> Device::CreateDescriptorBuffer(DescriptorHeapType type, size_t sizeInBytes)
{
	VkBufferUsageFlags extraFlags = type == DescriptorHeapType::Resource ?
		VK_BUFFER_USAGE_RESOURCE_DESCRIPTOR_BUFFER_BIT_EXT :
		VK_BUFFER_USAGE_SAMPLER_DESCRIPTOR_BUFFER_BIT_EXT;
	extraFlags |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

	VkBufferCreateInfo bufferCreateInfo{
		.sType	= VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
		.size	= sizeInBytes,
		.usage	= extraFlags
	};
	SetConcurrentSharingMode(bufferCreateInfo);

	VmaAllocationCreateInfo allocCreateInfo{};
	const MemoryAccess memoryAccess = MemoryAccess::CpuWrite | MemoryAccess::GpuRead;
	allocCreateInfo.flags = GetMemoryFlags(memoryAccess);
	allocCreateInfo.usage = GetMemoryUsage(memoryAccess);

	VkBuffer vkBuffer{ VK_NULL_HANDLE };
	VmaAllocation vmaBufferAllocation{ VK_NULL_HANDLE };

	auto res = vmaCreateBuffer(*m_allocator, &bufferCreateInfo, &allocCreateInfo, &vkBuffer, &vmaBufferAllocation, nullptr);
	assert(res == VK_SUCCESS);

	SetDebugName(*m_device, vkBuffer, "Descriptor Buffer");

	uint64_t bufferDeviceAddress = GetBufferDeviceAddress(m_device->Get(), vkBuffer);

	auto buffer = Create<CVkBuffer>(m_device.get(), m_allocator.get(), vkBuffer, vmaBufferAllocation, sizeInBytes, bufferDeviceAddress);

	return buffer;
}


VkBuffer Device::GetPlaceholderDescriptorBuffer(DescriptorHeapType type)
{
	lock_guard lock(m_placeholderDescriptorBufferMutex);

	auto& buffer = m_placeholderDescriptorBuffers[(uint32_t)type];
	if (!buffer)
	{
		const size_t size = Math::AlignUp(m_caps.descriptorBuffer.descriptorSize.largest, m_caps.descriptorBuffer.descriptorBufferOffsetAlignment);
		buffer = CreateDescriptorBuffer(type, size);
	}

	return buffer->Get();
}


bool Device::UseDescriptorHeap() const
{
#if ALLOW_DESCRIPTOR_HEAP
	return GetVulkanDeviceManager()->GetSupportedFeatures().descriptorHeaps;
#endif
	return false;
}


bool Device::UseDeviceAddressCommands() const
{
#if ALLOW_DEVICE_ADDRESS_COMMANDS
	return GetVulkanDeviceManager()->GetSupportedFeatures().deviceAddressCommands;
#endif
	return false;
}


wil::com_ptr<CVkImage> Device::CreateImage(const ImageDesc& imageDesc)
{
	const bool isVolume = HasAnyFlag(imageDesc.resourceType, ResourceType::Texture3D);
	const bool isArray = HasAnyFlag(imageDesc.resourceType, ResourceType::TextureArray_Type);
	const bool isCubemap = HasAnyFlag(imageDesc.resourceType, ResourceType::TextureCube_Type);

	const uint32_t depth = isVolume ? imageDesc.arraySizeOrDepth : 1;
	const uint32_t arraySize = (isArray || isCubemap) ? imageDesc.arraySizeOrDepth : 1;

	VkImageCreateInfo imageCreateInfo{
		.sType			= VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
		.flags			= (VkImageCreateFlags)GetImageCreateFlags(imageDesc.resourceType),
		.imageType		= GetImageType(imageDesc.resourceType),
		.format			= FormatToVulkan(imageDesc.format),
		.extent = {
			.width	= (uint32_t)imageDesc.width,
			.height = imageDesc.height,
			.depth	= depth },
		.mipLevels		= imageDesc.numMips,
		.arrayLayers	= arraySize,
		.samples		= GetSampleCountFlags(imageDesc.numSamples),
		.tiling			= VK_IMAGE_TILING_OPTIMAL,
		.usage			= GetImageUsageFlags(imageDesc.imageUsage)
	};

	if (imageDesc.multiQueueAccess)
	{
		SetConcurrentSharingMode(imageCreateInfo);
	}

	// Remove storage flag if this format doesn't support it.
	// TODO - Make a table with all the format properties?
	VkFormatProperties properties = GetFormatProperties(m_device->GetPhysicalDevice(), imageDesc.format);
	if (!QueryOptimalTilingFeature(properties, VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT))
	{
		imageCreateInfo.usage &= ~VK_IMAGE_USAGE_STORAGE_BIT;
	}

	VmaAllocationCreateInfo imageAllocCreateInfo{};
	imageAllocCreateInfo.flags = GetMemoryFlags(imageDesc.memoryAccess);
	imageAllocCreateInfo.usage = GetMemoryUsage(imageDesc.memoryAccess);

	VkImage vkImage{ VK_NULL_HANDLE };
	VmaAllocation vmaAllocation{ VK_NULL_HANDLE };
	if (VK_SUCCEEDED(vmaCreateImage(*m_allocator, &imageCreateInfo, &imageAllocCreateInfo, &vkImage, &vmaAllocation, nullptr)))
	{
		SetDebugName(*m_device, vkImage, imageDesc.name);

		return Create<CVkImage>(m_device.get(), m_allocator.get(), vkImage, vmaAllocation);
	}
	else
	{
		LogError(LogVulkan) << "Failed to create VkImage.  Error code: " << res << std::endl;
	}

	return nullptr;
}


VkImageViewCreateInfo Device::GetImageViewCreateInfo(const ImageViewDesc& imageViewDesc)
{
	VkImageViewCreateInfo createInfo{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
	createInfo.viewType = GetImageViewType(imageViewDesc.resourceType, imageViewDesc.imageUsage);
	createInfo.format = FormatToVulkan(imageViewDesc.format);
	if (IsColorFormat(imageViewDesc.format))
	{
		createInfo.components.r = VK_COMPONENT_SWIZZLE_IDENTITY;
		createInfo.components.g = VK_COMPONENT_SWIZZLE_IDENTITY;
		createInfo.components.b = VK_COMPONENT_SWIZZLE_IDENTITY;
		createInfo.components.a = VK_COMPONENT_SWIZZLE_IDENTITY;
	}
	createInfo.subresourceRange = {};
	createInfo.subresourceRange.aspectMask = GetImageAspect(imageViewDesc.imageAspect);
	createInfo.subresourceRange.baseMipLevel = 0;
	createInfo.subresourceRange.levelCount = imageViewDesc.mipCount;
	createInfo.subresourceRange.baseArrayLayer = 0;
	createInfo.subresourceRange.layerCount = imageViewDesc.arraySize;
	createInfo.image = imageViewDesc.image->Get();

	return createInfo;
}


wil::com_ptr<CVkImageView> Device::CreateImageView(const ImageViewDesc& imageViewDesc)
{
	auto createInfo = GetImageViewCreateInfo(imageViewDesc);
	
	VkImageView vkImageView{ VK_NULL_HANDLE };
	if (VK_SUCCEEDED(vkCreateImageView(*m_device, &createInfo, nullptr, &vkImageView)))
	{
		SetDebugName(m_device->Get(), vkImageView, imageViewDesc.name);
		return Create<CVkImageView>(m_device.get(), imageViewDesc.image, vkImageView, createInfo);
	}
	else
	{
		LogWarning(LogVulkan) << "Failed to create VkImageView.  Error code: " << res << std::endl;
	}

	return nullptr;
}


wil::com_ptr<CVkShaderModule> Device::CreateShaderModule(Shader* shader)
{
	CVkShaderModule** shaderModuleRef = nullptr;

	size_t hashCode = shader->GetHash();

	bool firstCompile = false;
	{
		lock_guard<mutex> CS(m_shaderModuleMutex);
		auto iter = m_shaderModuleHashMap.find(hashCode);

		// Reserve space so the next inquiry will find that someone got here first.
		if (iter == m_shaderModuleHashMap.end())
		{
			shaderModuleRef = m_shaderModuleHashMap[hashCode].addressof();
			firstCompile = true;
		}
		else
		{
			shaderModuleRef = iter->second.addressof();
			assert(shaderModuleRef != nullptr);
		}
	}

	wil::com_ptr<CVkShaderModule> pShaderModule;

	if (firstCompile)
	{
		VkShaderModuleCreateInfo createInfo{
			.sType		= VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
			.codeSize	= shader->GetByteCodeSize(),
			.pCode		= reinterpret_cast<const uint32_t*>(shader->GetByteCode())
		};

		VkShaderModule vkShaderModule{ VK_NULL_HANDLE };
		vkCreateShaderModule(*m_device, &createInfo, nullptr, &vkShaderModule);

		pShaderModule = Create<CVkShaderModule>(m_device.get(), vkShaderModule);

		m_shaderModuleHashMap[hashCode] = pShaderModule.get();

		assert(*shaderModuleRef == pShaderModule);
	}
	else
	{
		while (*shaderModuleRef == nullptr)
		{
			this_thread::yield();
		}
		pShaderModule = *shaderModuleRef;
	}

	return pShaderModule;
}


wil::com_ptr<CVkPipelineCache> Device::CreatePipelineCache() const
{
	VkPipelineCacheCreateInfo createInfo{
		.sType				= VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO,
		.initialDataSize	= 0,
		.pInitialData		= nullptr
	};

	VkPipelineCache vkPipelineCache{ VK_NULL_HANDLE };
	if (VK_SUCCEEDED(vkCreatePipelineCache(*m_device, &createInfo, nullptr, &vkPipelineCache)))
	{
		return Create<CVkPipelineCache>(m_device.get(), vkPipelineCache);
	}
	else
	{
		LogError(LogVulkan) << "Failed to create VkPipelineCache.  Error code: " << res << endl;
	}

	return nullptr;
}


DescriptorSetLayoutPtr Device::CreateDescriptorSetLayout(const RootParameter& rootParameter)
{
	assert(rootParameter.parameterType == RootParameterType::Table);

	// Count descriptor bindings
	uint32_t numBindings = 0;
	for (const auto& range : rootParameter.table)
	{
		const bool isArray = HasAnyFlag(range.flags, DescriptorRangeFlags::Array | DescriptorRangeFlags::VariableSizedArray);
		numBindings += isArray ? 1 : range.numDescriptors;
	}

	vector<VkDescriptorSetLayoutBinding> bindings;
	vector<VkDescriptorBindingFlags> bindingFlags;
	bindings.reserve(numBindings);
	bindingFlags.reserve(numBindings);
	bool allowUpdateAfterSet = false;

	size_t hashCode = Utility::g_hashStart;

	uint32_t currentBinding[] = { 0, 0, 0, 0 };

	for (const auto& range : rootParameter.table)
	{
		const uint32_t baseBindingIndex = range.startRegister;

		VkDescriptorBindingFlags flags = 0;
		if (HasFlag(range.flags, DescriptorRangeFlags::PartiallyBound))
		{
			flags |= VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT;
		}

		uint32_t numDescriptors = 1;
		const bool isArray = HasAnyFlag(range.flags, DescriptorRangeFlags::Array | DescriptorRangeFlags::VariableSizedArray);

		if (isArray)
		{

		}
		else
		{
			numDescriptors = range.numDescriptors;
		}

		uint32_t currentBindingIndex = GetRegisterClass(range.descriptorType);

		for (uint32_t j = 0; j < numDescriptors; ++j)
		{
			VkDescriptorBindingFlags& bindFlags = bindingFlags.emplace_back();
			bindFlags = flags;

			VkDescriptorSetLayoutBinding& descriptorBinding = bindings.emplace_back();
			descriptorBinding = {};
			descriptorBinding.descriptorType = DescriptorTypeToVulkan(range.descriptorType);
			descriptorBinding.stageFlags = ShaderStageToVulkan(rootParameter.shaderVisibility);
			descriptorBinding.descriptorCount = isArray ? range.numDescriptors : 1;

			if (range.startRegister == APPEND_REGISTER)
			{
				descriptorBinding.binding = (currentBinding[currentBindingIndex]++) + j;
			}
			else
			{
				descriptorBinding.binding = range.startRegister + j;
				currentBinding[currentBindingIndex] = descriptorBinding.binding + 1;
			}

			descriptorBinding.binding += GetRegisterShift(range.descriptorType);

			hashCode = Utility::HashState(&bindFlags, 1, hashCode);
			hashCode = Utility::HashState(&descriptorBinding, 1, hashCode);
		}
	}

	VkDescriptorSetLayoutBindingFlagsCreateInfo bindingFlagsInfo{
		.sType			= VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO,
		.bindingCount	= (uint32_t)bindingFlags.size(),
		.pBindingFlags	= bindingFlags.data()
	};

	VkDescriptorSetLayoutCreateFlags layoutFlags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_DESCRIPTOR_BUFFER_BIT_EXT;

	if (allowUpdateAfterSet)
	{
		layoutFlags |= VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
	}

	VkDescriptorSetLayoutCreateInfo info{ 
		.sType			= VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
		.pNext			= &bindingFlagsInfo, // TODO: Check device for descriptorIndexing support
		.flags			= layoutFlags,
		.bindingCount	= (uint32_t)bindings.size(),
		.pBindings		= bindings.data()
	};
	
	hashCode = Utility::HashState(&info, 1, hashCode);

	VkDescriptorSetLayout vkSetLayout = VK_NULL_HANDLE;
	vkCreateDescriptorSetLayout(*m_device, &info, nullptr, &vkSetLayout);

	wil::com_ptr<CVkDescriptorSetLayout> setLayout = Create<CVkDescriptorSetLayout>(m_device.get(), vkSetLayout);

	auto descriptorSetLayout = std::make_shared<DescriptorSetLayout>();

	descriptorSetLayout->m_device = this;
	descriptorSetLayout->m_descriptorSetLayout = setLayout;
	descriptorSetLayout->m_hashcode = hashCode;

	// Get info for descriptor buffer binding
	{
		VkDeviceSize layoutSize{ 0 };
		vkGetDescriptorSetLayoutSizeEXT(*m_device, vkSetLayout, &layoutSize);
		
		// TODO: Cache these
		auto bindingTemplate = make_shared<DescriptorBindingTemplate>();

		for (const auto& binding : bindings)
		{
			VkDeviceSize offset{ 0 };
			vkGetDescriptorSetLayoutBindingOffsetEXT(*m_device, vkSetLayout, binding.binding, &offset);
			
			bindingTemplate->m_bindingInfoMap[binding.binding] = { offset, binding.descriptorType };
		}

		descriptorSetLayout->m_layoutSize = Math::AlignUp(layoutSize, m_caps.descriptorBuffer.descriptorBufferOffsetAlignment);
		descriptorSetLayout->m_bindingTemplate = bindingTemplate;
	}

	return descriptorSetLayout;
}


DescriptorSetLayoutPtr Device::GetOrCreatePlaceholderDescriptorSetLayout()
{
	lock_guard lock(m_placeholderDescriptorSetLayoutMutex);

	if (!m_placeholderDescriptorSetLayout)
	{
		VkDescriptorSetLayoutCreateInfo info{
			.sType			= VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
			.pNext			= nullptr,
			.flags			= VK_DESCRIPTOR_SET_LAYOUT_CREATE_DESCRIPTOR_BUFFER_BIT_EXT,
			.bindingCount	= 0,
			.pBindings		= nullptr
		};

		size_t hashCode = Utility::g_hashStart;
		hashCode = Utility::HashState(&info, 1, hashCode);

		VkDescriptorSetLayout vkSetLayout = VK_NULL_HANDLE;
		vkCreateDescriptorSetLayout(*m_device, &info, nullptr, &vkSetLayout);

		wil::com_ptr<CVkDescriptorSetLayout> setLayout = Create<CVkDescriptorSetLayout>(m_device.get(), vkSetLayout);

		m_placeholderDescriptorSetLayout = std::make_shared<DescriptorSetLayout>();

		m_placeholderDescriptorSetLayout->m_device = this;
		m_placeholderDescriptorSetLayout->m_descriptorSetLayout = setLayout;
		m_placeholderDescriptorSetLayout->m_hashcode = hashCode;
	}

	return m_placeholderDescriptorSetLayout;
}


TexturePtr Device::CreateTextureSimple(TextureDimension dimension, const TextureDesc& textureDesc)
{
	const size_t height = dimension == TextureDimension::Texture1D ? 1 : textureDesc.height;
	const size_t depth = dimension == TextureDimension::Texture3D ? textureDesc.depth : 1;

	assert(textureDesc.dataSize != 0);
	assert(textureDesc.data != nullptr);

	TextureInitializer texInit{
		.format				= textureDesc.format,
		.dimension			= dimension,
		.width				= textureDesc.width,
		.height				= (uint32_t)height,
		.arraySizeOrDepth	= (uint32_t)depth,
		.numMips			= textureDesc.numMips
	};
	texInit.subResourceData.push_back(TextureSubresourceData{});

	size_t skipMip = 0;
	FillTextureInitializer(
		textureDesc.width,
		height,
		depth,
		textureDesc.numMips,
		1, // arraySize
		textureDesc.format,
		0, // maxSize
		textureDesc.dataSize,
		textureDesc.data,
		skipMip,
		texInit);

	TexturePtr texture = CreateUninitializedTexture(textureDesc.name, textureDesc.name);
	InitializeTexture(texture.Get(), texInit);

	return texture;
}


RootSignaturePtr Device::CreateRootSignatureForDescriptorBuffer(const RootSignatureDesc& rootSignatureDesc)
{
	vector<VkDescriptorSetLayout> vkDescriptorSetLayouts;
	vector<DescriptorSetLayoutPtr> descriptorSetLayouts;
	vector<VkPushConstantRange> vkPushConstantRanges;
	uint32_t pushConstantOffset{ 0 };

	vkDescriptorSetLayouts.resize(rootSignatureDesc.rootParameters.size());
	descriptorSetLayouts.resize(rootSignatureDesc.rootParameters.size());

	// Push descriptors
	uint32_t pushDescriptorSetIndex = (uint32_t)-1;
	vector<pair<uint32_t, RootParameter>> pushDescriptorRootParameters;
	unordered_map<uint32_t, uint32_t> pushDescriptorBindingMap;

	size_t hashCode = Utility::g_hashStart;
	size_t resourceDescriptorSetLayoutSize = 0;
	size_t samplerDescriptorSetLayoutSize = 0;

	uint32_t rootParamIndex = 0;
	for (const auto& rootParameter : rootSignatureDesc.rootParameters)
	{
		VkShaderStageFlags shaderStageFlags = ShaderStageToVulkan(rootParameter.shaderVisibility);

		uint32_t offset = 0;

		DescriptorSetLayoutPtr descriptorSetLayout;

		// Push constants
		if (rootParameter.parameterType == RootParameterType::RootConstants)
		{
			VkPushConstantRange& vkPushConstantRange = vkPushConstantRanges.emplace_back();
			vkPushConstantRange.offset = pushConstantOffset;
			vkPushConstantRange.size = rootParameter.num32BitConstants * 4;
			vkPushConstantRange.stageFlags = shaderStageFlags;
			pushConstantOffset += rootParameter.num32BitConstants * 4;

			hashCode = Utility::HashState(&vkPushConstantRange, 1, hashCode);

			auto emptySetLayout = GetOrCreatePlaceholderDescriptorSetLayout();
			vkDescriptorSetLayouts[rootParamIndex] = emptySetLayout->GetDescriptorSetLayout()->Get();
			descriptorSetLayouts[rootParamIndex] = emptySetLayout;
		}
		// Push descriptors
		else if (IsRootDescriptorType(rootParameter.parameterType))
		{
			if (pushDescriptorSetIndex == (uint32_t)-1)
			{
				pushDescriptorSetIndex = rootParamIndex;
			}

			pushDescriptorRootParameters.push_back(make_pair(rootParamIndex, rootParameter));

			pushDescriptorBindingMap[rootParamIndex] = rootParameter.startRegister;

			auto emptySetLayout = GetOrCreatePlaceholderDescriptorSetLayout();
			vkDescriptorSetLayouts[rootParamIndex] = emptySetLayout->GetDescriptorSetLayout()->Get();
			descriptorSetLayouts[rootParamIndex] = emptySetLayout;
		}
		// Regular descriptor sets
		else if (rootParameter.parameterType == RootParameterType::Table)
		{
			descriptorSetLayout = CreateDescriptorSetLayout(rootParameter);

			hashCode = Utility::HashMerge(hashCode, descriptorSetLayout->GetHashCode());
			if (rootParameter.IsSamplerTable())
			{
				samplerDescriptorSetLayoutSize += descriptorSetLayout->GetDescriptorSetSize();
			}
			else
			{
				resourceDescriptorSetLayoutSize += descriptorSetLayout->GetDescriptorSetSize();
			}


			vkDescriptorSetLayouts[rootParamIndex] = descriptorSetLayout->GetDescriptorSetLayout()->Get();
			descriptorSetLayouts[rootParamIndex] = descriptorSetLayout;
		}

		++rootParamIndex;
	}

	// Setup static samplers
	vector<SamplerPtr> samplers;
	uint32_t staticSamplerDescriptorSetIndex = ~0u;
	if (!rootSignatureDesc.staticSamplers.empty())
	{
		vector<VkSampler> vkSamplers;
		vector<VkDescriptorSetLayoutBinding> vkLayoutBindings;

		// First, loop over the StaticSamplerDescs to create the Samplers and store off the 
		// internal VkSamplers, which we need to populate the VkDescriptorSetLayoutBindings
		// in the second pass
		for (const auto& staticSamplerDesc : rootSignatureDesc.staticSamplers)
		{
			auto sampler = CreateSampler(staticSamplerDesc.samplerDesc);
			samplers.push_back(sampler);

			Sampler* samplerVK = (Sampler*)sampler.get();

			vkSamplers.push_back(samplerVK->GetSampler());
		}

		// Now, loop over the StaticSamplerDescs again to create the VkDescriptorSetLayoutBindings
		uint32_t currentBinding = 0;
		for (const auto& staticSamplerDesc : rootSignatureDesc.staticSamplers)
		{
			VkDescriptorSetLayoutBinding vkBinding{
				.descriptorType			= VK_DESCRIPTOR_TYPE_SAMPLER,
				.descriptorCount		= 1,
				.stageFlags				= VK_SHADER_STAGE_ALL,
				.pImmutableSamplers		= &vkSamplers[currentBinding]
			};

			if (staticSamplerDesc.shaderRegister == APPEND_REGISTER)
			{
				vkBinding.binding = currentBinding++;
			}
			else
			{
				vkBinding.binding = staticSamplerDesc.shaderRegister;
				currentBinding = vkBinding.binding + 1;
			}

			vkBinding.binding += GetRegisterShift(DescriptorType::Sampler);

			vkLayoutBindings.push_back(vkBinding);

			hashCode = Utility::HashState(&vkBinding, 1, hashCode);
		}

		// Create the descriptor set layout for the static samplers
		VkDescriptorSetLayoutCreateInfo createInfo{
			.sType			= VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
			.flags			= VK_DESCRIPTOR_SET_LAYOUT_CREATE_DESCRIPTOR_BUFFER_BIT_EXT | VK_DESCRIPTOR_SET_LAYOUT_CREATE_EMBEDDED_IMMUTABLE_SAMPLERS_BIT_EXT,
			.bindingCount	= (uint32_t)vkLayoutBindings.size(),
			.pBindings		= vkLayoutBindings.data()
		};

		VkDescriptorSetLayout vkDescriptorSetLayout{ VK_NULL_HANDLE };
		vkCreateDescriptorSetLayout(*m_device, &createInfo, nullptr, &vkDescriptorSetLayout);
		vkDescriptorSetLayouts.push_back(vkDescriptorSetLayout);

		staticSamplerDescriptorSetIndex = (uint32_t)descriptorSetLayouts.size();

		auto descriptorSetLayout = make_shared<DescriptorSetLayout>();
		descriptorSetLayout->m_descriptorSetLayout = Create<CVkDescriptorSetLayout>(m_device.get(), vkDescriptorSetLayout);
		descriptorSetLayouts.push_back(descriptorSetLayout);
	}

	// Setup push descriptor set
	if (!pushDescriptorRootParameters.empty())
	{
		assert(pushDescriptorSetIndex != (uint32_t)-1);

		vector<VkDescriptorSetLayoutBinding> vkLayoutBindings;

		for (const auto& rootParameterPair : pushDescriptorRootParameters)
		{
			uint32_t rootIndex = rootParameterPair.first;
			const auto& rootParameter = rootParameterPair.second;

			const uint32_t regShift = GetRegisterShift(rootParameter.parameterType);

			VkDescriptorType descriptorType = rootParameter.isAccelerationStructure ?
				VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR :
				RootParameterTypeToVulkanDescriptorType(rootParameter.parameterType);

			VkDescriptorSetLayoutBinding vkBinding{
				.binding				= regShift + rootParameter.startRegister,
				.descriptorType			= descriptorType,
				.descriptorCount		= 1,
				.stageFlags				= ShaderStageToVulkan(rootParameter.shaderVisibility),
				.pImmutableSamplers		= nullptr
			};
			vkLayoutBindings.push_back(vkBinding);

			hashCode = Utility::HashState(&vkBinding, 1, hashCode);
		}

		// Create the descriptor set layout for the push descriptors
		VkDescriptorSetLayoutCreateInfo createInfo{
			.sType			= VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
			.flags			= VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT | VK_DESCRIPTOR_SET_LAYOUT_CREATE_DESCRIPTOR_BUFFER_BIT_EXT,
			.bindingCount	= (uint32_t)vkLayoutBindings.size(),
			.pBindings		= vkLayoutBindings.data()
		};

		VkDescriptorSetLayout vkDescriptorSetLayout{ VK_NULL_HANDLE };
		vkCreateDescriptorSetLayout(*m_device, &createInfo, nullptr, &vkDescriptorSetLayout);

		vkDescriptorSetLayouts[pushDescriptorSetIndex] = vkDescriptorSetLayout;

		auto descriptorSetLayout = make_shared<DescriptorSetLayout>();
		descriptorSetLayout->m_descriptorSetLayout = Create<CVkDescriptorSetLayout>(m_device.get(), vkDescriptorSetLayout);
		descriptorSetLayouts[pushDescriptorSetIndex] = descriptorSetLayout;
	}

	// Finally, create the VkPipelineLayout
	CVkPipelineLayout** pipelineLayoutRef = nullptr;
	bool firstCompile = false;
	{
		lock_guard<mutex> CS(m_pipelineLayoutMutex);

		auto iter = m_pipelineLayoutHashMap.find(hashCode);

		// Reserve space so the next inquiry will find that someone got here first.
		if (iter == m_pipelineLayoutHashMap.end())
		{
			pipelineLayoutRef = m_pipelineLayoutHashMap[hashCode].addressof();
			firstCompile = true;
		}
		else
		{
			pipelineLayoutRef = iter->second.addressof();
		}
	}

	wil::com_ptr<CVkPipelineLayout> pPipelineLayout;

	if (firstCompile)
	{
		VkPipelineLayoutCreateInfo createInfo{
			.sType						= VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
			.setLayoutCount				= (uint32_t)vkDescriptorSetLayouts.size(),
			.pSetLayouts				= vkDescriptorSetLayouts.data(),
			.pushConstantRangeCount		= (uint32_t)vkPushConstantRanges.size(),
			.pPushConstantRanges		= vkPushConstantRanges.data()
		};

		VkPipelineLayout vkPipelineLayout{ VK_NULL_HANDLE };
		vkCreatePipelineLayout(*m_device, &createInfo, nullptr, &vkPipelineLayout);

		pPipelineLayout = Create<CVkPipelineLayout>(m_device.get(), vkPipelineLayout);

		m_pipelineLayoutHashMap[hashCode] = pPipelineLayout;

		assert(*pipelineLayoutRef == pPipelineLayout);
	}
	else
	{
		while (*pipelineLayoutRef == nullptr)
		{
			this_thread::yield();
		}
		pPipelineLayout = *pipelineLayoutRef;
	}

	auto rootSignature = std::make_shared<BufferRootSignature>();

	rootSignature->m_device = this;
	rootSignature->m_desc = rootSignatureDesc;
	rootSignature->m_pipelineLayout = pPipelineLayout;
	rootSignature->m_descriptorSetLayouts = descriptorSetLayouts;
	rootSignature->m_staticSamplers = samplers;
	rootSignature->m_staticSamplerDescriptorSetIndex = staticSamplerDescriptorSetIndex;
	rootSignature->m_pushDescriptorSetIndex = pushDescriptorSetIndex;
	rootSignature->m_pushDescriptorBindingMap = pushDescriptorBindingMap;
	rootSignature->m_resourceDescriptorSetLayoutSize = resourceDescriptorSetLayoutSize;
	rootSignature->m_samplerDescriptorSetLayoutSize = samplerDescriptorSetLayoutSize;

	return rootSignature;
}


static uint32_t ComputePushDataLayout(PushDataLayout& layout, const RootSignatureDesc& rootSignatureDesc)
{
	// Initialize layout
	layout.clear();
	for (size_t i = 0; i < rootSignatureDesc.rootParameters.size(); ++i)
	{
		layout.push_back({ PushDataEntry{} });
	}

	uint32_t i = 0;
	uint16_t offset = 0;

	// Process root constants
	for (const auto& rootParameter : rootSignatureDesc.rootParameters)
	{
		if (rootParameter.parameterType == RootParameterType::RootConstants)
		{
			uint16_t size = rootParameter.num32BitConstants * 4;
			PushDataEntry entry{ .offset = offset, .size = size };
			offset += size;

			layout[i] = { entry };
		}
		++i;
	}

	// Root descriptors (i.e. push addresses) have to be 8-byte aligned
	offset = Math::AlignUp(offset, 8);

	// Process root descriptors
	i = 0;
	for (const auto& rootParameter : rootSignatureDesc.rootParameters)
	{
		if (IsRootDescriptorType(rootParameter.parameterType))
		{
			uint16_t size = (uint16_t)sizeof(uint64_t);
			PushDataEntry entry{ .offset = offset, .size = size };
			offset += size;

			layout[i] = { entry };
		}
		++i;
	}

	// Process tables
	i = 0;
	for (const auto& rootParameter : rootSignatureDesc.rootParameters)
	{
		if (rootParameter.parameterType == RootParameterType::Table)
		{
			vector<PushDataEntry> entries;
			for (const auto& range : rootParameter.table)
			{
				uint16_t size = (uint16_t)sizeof(uint32_t);
				PushDataEntry entry{ .offset = offset, .size = size };
				offset += size;

				entries.push_back(entry);
			}

			layout[i] = entries;
		}
		++i;
	}

	// Compute total size of push data
	uint32_t pushDataSize = 0;
	uint16_t maxOffset = 0;
	for (const auto& entries : layout)
	{
		for (const auto& entry : entries)
		{
			if (entry.offset >= maxOffset)
			{
				maxOffset = entry.offset;
				pushDataSize = maxOffset + entry.size;
			}
		}
	}

	return pushDataSize;
}


static void ProcessRootBuffers(ShaderSetAndBindingMapping& shaderSetAndBindingMapping, const RootParameter& rootParameter, const uint32_t index, const PushDataLayout& pushDataLayout)
{
	VkSpirvResourceTypeFlagsEXT spirvType{};
	switch (rootParameter.parameterType)
	{
	case RootParameterType::RootCBV: spirvType = VK_SPIRV_RESOURCE_TYPE_UNIFORM_BUFFER_BIT_EXT; break;
#if APPLY_WORKAROUND_DXC_8492
	case RootParameterType::RootSRV: spirvType = VK_SPIRV_RESOURCE_TYPE_ALL_EXT; break;
#else
	case RootParameterType::RootSRV: spirvType = VK_SPIRV_RESOURCE_TYPE_READ_ONLY_STORAGE_BUFFER_BIT_EXT; break;
#endif
	case RootParameterType::RootUAV: spirvType = VK_SPIRV_RESOURCE_TYPE_READ_WRITE_STORAGE_BUFFER_BIT_EXT; break;
	}

	const uint32_t binding = rootParameter.startRegister + GetRegisterShift(rootParameter.parameterType);
	const uint32_t pushDataOffset = pushDataLayout[index][0].offset;

	VkDescriptorSetAndBindingMappingEXT setAndBindingMapping {
		.sType			= VK_STRUCTURE_TYPE_DESCRIPTOR_SET_AND_BINDING_MAPPING_EXT,
		.descriptorSet	= index,
		.firstBinding	= binding,
		.bindingCount	= 1,
		.resourceMask	= spirvType,
		.source			= VK_DESCRIPTOR_MAPPING_SOURCE_PUSH_ADDRESS_EXT,
		.sourceData = {	.pushAddressOffset = pushDataOffset	}
	};

	shaderSetAndBindingMapping.Add(setAndBindingMapping, rootParameter.shaderVisibility);
}


static void ProcessTable(const DeviceCaps& caps, const IDescriptorHeapVK* descriptorHeap, ShaderSetAndBindingMapping& shaderSetAndBindingMapping, const RootParameter& rootParameter, const uint32_t index, const PushDataLayout& pushDataLayout)
{
	uint32_t rangeIndex = 0;
	uint32_t heapIndexStride = 0;
	uint32_t heapArrayStride = 0;

	uint32_t imageDescriptorOffset = 0;
	uint32_t bufferDescriptorOffset = descriptorHeap->GetBufferDescriptorOffset();
	uint32_t heapOffset{ 0 };

	for (const auto& range : rootParameter.table)
	{
		const uint32_t binding = range.startRegister + GetRegisterShift(range.descriptorType);

		const VkSpirvResourceTypeFlagsEXT spirvType = GetSpirvResourceType(range.descriptorType);

		// Stride of this descriptor type in the heap
		if (rootParameter.IsSamplerTable())
		{
			heapIndexStride = (uint32_t)caps.descriptorHeap.samplerDescriptorSize;
			heapArrayStride = (uint32_t)caps.descriptorHeap.samplerDescriptorSize;
			heapOffset = 0;
		}
		else if (IsImageDescriptorType(range.descriptorType))
		{
			heapIndexStride = (uint32_t)caps.descriptorHeap.imageDescriptorSize;
			heapArrayStride = (uint32_t)caps.descriptorHeap.imageDescriptorSize;
			heapOffset = imageDescriptorOffset;
		}
		else
		{
			heapIndexStride = (uint32_t)caps.descriptorHeap.bufferDescriptorSize;
			heapArrayStride = (uint32_t)caps.descriptorHeap.bufferDescriptorSize;
			heapOffset = bufferDescriptorOffset;
		}

		VkDescriptorSetAndBindingMappingEXT setAndBindingMapping{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_AND_BINDING_MAPPING_EXT };
		setAndBindingMapping.descriptorSet			= index;
		setAndBindingMapping.firstBinding			= binding;
		setAndBindingMapping.bindingCount			= range.numDescriptors;
		setAndBindingMapping.resourceMask			= spirvType;
		setAndBindingMapping.source					= VK_DESCRIPTOR_MAPPING_SOURCE_HEAP_WITH_PUSH_INDEX_EXT;
		setAndBindingMapping.sourceData.pushIndex	= {};
		setAndBindingMapping.sourceData.pushIndex.heapOffset = heapOffset;
		setAndBindingMapping.sourceData.pushIndex.pushOffset = pushDataLayout[index][rangeIndex].offset;
		setAndBindingMapping.sourceData.pushIndex.heapIndexStride = heapIndexStride;
		setAndBindingMapping.sourceData.pushIndex.heapArrayStride = heapArrayStride;
		
		shaderSetAndBindingMapping.Add(setAndBindingMapping, rootParameter.shaderVisibility);

		++rangeIndex;
	}
}


static void ComputeShaderSetAndBindingMappings(const DeviceCaps& caps, const IDescriptorHeapVK* descriptorHeap, ShaderSetAndBindingMapping& shaderSetAndBindingMapping, const PushDataLayout& pushDataLayout, const RootSignatureDesc& rootSignatureDesc)
{ 
	uint32_t index = 0;
	for (const auto& rootParameter : rootSignatureDesc.rootParameters)
	{
		// Note: We don't need to process RootConstants.  These are packed first in push data, and don't
		// need a VkDescriptorSetAndBindingMappingEXT entry, because they don't interact with the
		// descriptor heap.
		switch (rootParameter.parameterType)
		{
		case RootParameterType::RootCBV:
		case RootParameterType::RootSRV:
		case RootParameterType::RootUAV:
			ProcessRootBuffers(shaderSetAndBindingMapping, rootParameter, index, pushDataLayout);
			break;

		case RootParameterType::Table:
			ProcessTable(caps, descriptorHeap, shaderSetAndBindingMapping, rootParameter, index, pushDataLayout);
			break;
		}

		++index;
	}

	// Process static samplers
	for (const auto& staticSampler : rootSignatureDesc.staticSamplers)
	{
		VkSamplerCreateInfo createInfo = FillSamplerCreateInfo(staticSampler.samplerDesc);
		shaderSetAndBindingMapping.staticSamplers.push_back(createInfo);
	}

	uint32_t staticSamplerIndex = 0;
	uint32_t currentRegister = 0;
	for (const auto& staticSampler : rootSignatureDesc.staticSamplers)
	{
		VkDescriptorSetAndBindingMappingEXT setAndBindingMapping{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_AND_BINDING_MAPPING_EXT };
		setAndBindingMapping.descriptorSet = index;
		if (staticSampler.shaderRegister == APPEND_REGISTER)
		{
			uint32_t temp = currentRegister++;
			setAndBindingMapping.firstBinding = temp + GetRegisterShift(DescriptorType::Sampler);
		}
		else
		{
			setAndBindingMapping.firstBinding = staticSampler.shaderRegister;
			currentRegister = staticSampler.shaderRegister + 1;
		}
		setAndBindingMapping.bindingCount = 1;
		setAndBindingMapping.resourceMask = VK_SPIRV_RESOURCE_TYPE_SAMPLER_BIT_EXT;
		setAndBindingMapping.source = VK_DESCRIPTOR_MAPPING_SOURCE_HEAP_WITH_CONSTANT_OFFSET_EXT;
		setAndBindingMapping.sourceData.constantOffset = {};
		setAndBindingMapping.sourceData.constantOffset.pEmbeddedSampler = &shaderSetAndBindingMapping.staticSamplers[staticSamplerIndex];

		shaderSetAndBindingMapping.Add(setAndBindingMapping, staticSampler.shaderStage);
	}

	shaderSetAndBindingMapping.Finalize();
}


RootSignaturePtr Device::CreateRootSignatureForDescriptorHeap(const IDescriptorHeapVK* descriptorHeap, const RootSignatureDesc& rootSignatureDesc)
{
	auto rootSignature = std::make_shared<HeapRootSignature>();

	rootSignature->m_device = this;
	rootSignature->m_desc = rootSignatureDesc;

	// Compute push data layout
	uint32_t pushDataSize = ComputePushDataLayout(rootSignature->m_pushDataLayout, rootSignatureDesc);
	assert(pushDataSize <= m_caps.descriptorHeap.maxPushDataSize);
	rootSignature->m_pushDataSize = pushDataSize;

	// Compute shader set and binding mappings
	ComputeShaderSetAndBindingMappings(m_caps, descriptorHeap, rootSignature->m_shaderSetAndBindingMapping, rootSignature->m_pushDataLayout, rootSignatureDesc);

	// Setup register offset maps
	for (const auto& rootParameter : rootSignatureDesc.rootParameters)
	{
		if (rootParameter.parameterType == RootParameterType::Table)
		{
			bool canUseCompactMap = true;
			for (const auto& range : rootParameter.table)
			{
				if (range.startRegister + range.numDescriptors >= 32)
				{
					canUseCompactMap = false;
					break;
				}
			}

			HeapDescriptorBindingMapPtr registerOffsetMap;
			if (canUseCompactMap)
			{
				registerOffsetMap = make_shared<HeapDescriptorBindingMapCompact>();
			}
			else
			{
				registerOffsetMap = make_shared<HeapDescriptorBindingMapGeneral>();
			}

			for (const auto& range : rootParameter.table)
			{
				uint32_t offset = 0;
				for (uint32_t i = 0; i < range.numDescriptors; ++i)
				{
					if (IsDescriptorTypeSRV(range.descriptorType))
					{
						registerOffsetMap->SetRegisterOffsetSRV(i + range.startRegister, offset);
					}
					else if (IsDescriptorTypeUAV(range.descriptorType))
					{
						registerOffsetMap->SetRegisterOffsetUAV(i + range.startRegister, offset);
					}
					else if (range.descriptorType == DescriptorType::ConstantBuffer)
					{
						registerOffsetMap->SetRegisterOffsetCBV(i + range.startRegister, offset);
					}
					else if (range.descriptorType == DescriptorType::RayTracingAccelStruct)
					{
						registerOffsetMap->SetRegisterOffsetSRV(i + range.startRegister, offset);
					}
					else
					{
						assert(range.descriptorType == DescriptorType::Sampler);
						registerOffsetMap->SetRegisterOffsetSampler(i + range.startRegister, offset);
					}
					++offset;
				}
			}

			rootSignature->m_registerOffsetMaps.push_back(registerOffsetMap);
		}
		else
		{
			rootSignature->m_registerOffsetMaps.push_back(nullptr);
		}
	}

	return rootSignature;
}


wil::com_ptr<CVkBuffer> Device::CreateAccelerationStructureBuffer(const VkAccelerationStructureBuildSizesInfoKHR& buildSizesInfo)
{
	VkBufferUsageFlags extraFlags = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
		VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR;

	VkBufferCreateInfo bufferCreateInfo{
		.sType	= VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
		.size	= buildSizesInfo.accelerationStructureSize,
		.usage	= extraFlags
	};
	SetConcurrentSharingMode(bufferCreateInfo);

	VmaAllocationCreateInfo allocCreateInfo{};
	const MemoryAccess memoryAccess = MemoryAccess::GpuReadWrite;
	allocCreateInfo.flags = GetMemoryFlags(memoryAccess);
	allocCreateInfo.usage = GetMemoryUsage(memoryAccess);

	VkBuffer vkBuffer{ VK_NULL_HANDLE };
	VmaAllocation vmaBufferAllocation{ VK_NULL_HANDLE };

	auto res = vmaCreateBuffer(*m_allocator, &bufferCreateInfo, &allocCreateInfo, &vkBuffer, &vmaBufferAllocation, nullptr);
	assert(res == VK_SUCCESS);

	SetDebugName(*m_device, vkBuffer, "Acceleration Structure Buffer");

	uint64_t bufferDeviceAddress = GetBufferDeviceAddress(m_device->Get(), vkBuffer);

	auto buffer = Create<CVkBuffer>(m_device.get(), m_allocator.get(), vkBuffer, vmaBufferAllocation, buildSizesInfo.accelerationStructureSize, bufferDeviceAddress);

	return buffer;
}


wil::com_ptr<CVkBuffer> Device::CreateRayTracingScratchBuffer(const VkAccelerationStructureBuildSizesInfoKHR& buildSizesInfo)
{
	VkBufferUsageFlags extraFlags = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
		VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;

	VkBufferCreateInfo bufferCreateInfo{
		.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
		.size = buildSizesInfo.buildScratchSize,
		.usage = extraFlags
	};
	SetConcurrentSharingMode(bufferCreateInfo);

	VmaAllocationCreateInfo allocCreateInfo{
		.minAlignment = m_caps.memoryAlignment.scratchBufferOffset
	};
	const MemoryAccess memoryAccess = MemoryAccess::GpuReadWrite;
	allocCreateInfo.flags = GetMemoryFlags(memoryAccess);
	allocCreateInfo.usage = GetMemoryUsage(memoryAccess);

	VkBuffer vkBuffer{ VK_NULL_HANDLE };
	VmaAllocation vmaBufferAllocation{ VK_NULL_HANDLE };

	auto res = vmaCreateBuffer(*m_allocator, &bufferCreateInfo, &allocCreateInfo, &vkBuffer, &vmaBufferAllocation, nullptr);
	assert(res == VK_SUCCESS);

	SetDebugName(*m_device, vkBuffer, "Ray Tracing Scratch Buffer");

	uint64_t bufferDeviceAddress = GetBufferDeviceAddress(m_device->Get(), vkBuffer);

	auto buffer = Create<CVkBuffer>(m_device.get(), m_allocator.get(), vkBuffer, vmaBufferAllocation, buildSizesInfo.accelerationStructureSize, bufferDeviceAddress);

	return buffer;
}


wil::com_ptr<CVkBuffer> Device::CreateRayTracingInstanceBuffer(size_t sizeInBytes, const void* initialData, const std::string& name)
{
	VkBufferUsageFlags extraFlags = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
		VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;

	VkBufferCreateInfo bufferCreateInfo{
		.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
		.size = sizeInBytes,
		.usage = extraFlags
	};
	SetConcurrentSharingMode(bufferCreateInfo);

	VmaAllocationCreateInfo allocCreateInfo{};
	const MemoryAccess memoryAccess = MemoryAccess::GpuRead | MemoryAccess::CpuWrite;
	allocCreateInfo.flags = GetMemoryFlags(memoryAccess);
	allocCreateInfo.usage = GetMemoryUsage(memoryAccess);

	VkBuffer vkBuffer{ VK_NULL_HANDLE };
	VmaAllocation vmaBufferAllocation{ VK_NULL_HANDLE };

	auto res = vmaCreateBuffer(*m_allocator, &bufferCreateInfo, &allocCreateInfo, &vkBuffer, &vmaBufferAllocation, nullptr);
	assert(res == VK_SUCCESS);

	SetDebugName(*m_device, vkBuffer, name);

	uint64_t bufferDeviceAddress = GetBufferDeviceAddress(m_device->Get(), vkBuffer);

	auto buffer = Create<CVkBuffer>(m_device.get(), m_allocator.get(), vkBuffer, vmaBufferAllocation, sizeInBytes, bufferDeviceAddress);

	void* ptr = nullptr;
	vmaMapMemory(*m_allocator, vmaBufferAllocation, &ptr);
	memcpy(ptr, initialData, sizeInBytes);
	vmaUnmapMemory(*m_allocator, vmaBufferAllocation);

	return buffer;
}


Device* GetVulkanDevice()
{
	assert(g_vulkanDevice != nullptr);

	return g_vulkanDevice;
}

} // namespace Luna::VK