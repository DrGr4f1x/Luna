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

#include "Graphics\Device.h"
#include "Graphics\DeviceCaps.h"
#include "Graphics\Vulkan\VulkanCommon.h"
#include "Graphics\Vulkan\DescriptorSetLayoutVK.h"
#include "Graphics\Vulkan\RootSignatureVK.h"


namespace Luna
{

// Forward declarations
class Shader;

} // namespace Luna


namespace Luna::VK
{

// Forward declarations
class DescriptorHeap;
class DescriptorHeapBase;


struct DescriptorSetDesc
{
	DescriptorSetLayoutPtr descriptorSetLayout;
	RootParameter rootParameter{};
};


class Device : public IDevice
{
public:
	Device(CVkDevice* device, CVmaAllocator* allocator, const Luna::DeviceCaps& caps);

	const Luna::DeviceCaps& GetDeviceCaps() const override { return m_caps; }

	DescriptorHeapPtr CreateDescriptorHeap(const DescriptorHeapDesc& descriptorHeapDesc) override;
	DescriptorPilePtr CreateDescriptorPile(const DescriptorHeapDesc& descriptorHeapDesc, uint32_t reserve = 0) override;

	ColorBufferPtr CreateColorBuffer(const ColorBufferDesc& colorBufferDesc) override;
	DepthBufferPtr CreateDepthBuffer(const DepthBufferDesc& depthBufferDesc) override;
	GpuBufferPtr CreateGpuBuffer(const GpuBufferDesc& gpuBufferDesc) override;

	RootSignaturePtr CreateRootSignature(const RootSignatureDesc& rootSignatureDesc) override;

	GraphicsPipelinePtr CreateGraphicsPipeline(const GraphicsPipelineDesc& pipelineDesc) override;
	ComputePipelinePtr CreateComputePipeline(const ComputePipelineDesc& pipelineDesc) override;
	MeshletPipelinePtr CreateMeshletPipeline(const MeshletPipelineDesc& pipelineDesc) override;

	QueryHeapPtr CreateQueryHeap(const QueryHeapDesc& queryHeapDesc) override;

	SamplerPtr CreateSampler(const SamplerDesc& samplerDesc) override;

	TexturePtr CreateTexture1D(const TextureDesc& textureDesc) override;
	TexturePtr CreateTexture2D(const TextureDesc& textureDesc) override;
	TexturePtr CreateTexture3D(const TextureDesc& textureDesc) override;

	GpuBufferPtr CreateTransformBuffer(std::span<Math::Matrix4> transforms) override;
	GpuBufferPtr CreateBLAS(const RayTracingGeometryDesc& geometryDesc) override;
	GpuBufferPtr CreateBLAS(std::span<RayTracingGeometryDesc> geometryDescs, RayTracingAccelerationStructureFlags buildFlags) override;
	GpuBufferPtr CreateTLAS(const RayTracingTLASDesc& tlasDesc) override;

	RayTracingPipelinePtr CreateRayTracingPipeline(const RayTracingPipelineDesc& pipelineDesc) override;

	ShaderBindingTablePtr CreateShaderBindingTable(const ShaderBindingTableDesc& sbtDesc, RayTracingPipelinePtr pipeline) override;

	ITexture* CreateUninitializedTexture(const std::string& name, const std::string& mapKey) override;
	bool InitializeTexture(ITexture* texture, const TextureInitializer& texInit) override;

	ColorBufferPtr CreateColorBufferFromSwapChainImage(CVkImage* swapChainImage, uint32_t width, uint32_t height, Format format, uint32_t imageIndex);

	wil::com_ptr<CVkBuffer> CreateDescriptorHeapBuffer(DescriptorHeapType type, size_t sizeInBytes);
	wil::com_ptr<CVkBuffer> CreateDescriptorBuffer(DescriptorHeapType type, size_t sizeInBytes);

	// Small descriptor buffer bound to otherwise-empty descriptor buffer binding slots (descriptor buffer path only)
	VkBuffer GetPlaceholderDescriptorBuffer(DescriptorHeapType type);

	// Sampler heap bound when the application hasn't bound one, so embedded (static) samplers have a home
	// (descriptor heap path only)
	const DescriptorHeap* GetDefaultSamplerHeap();

	// Byte stride between consecutive descriptors in a descriptor heap or descriptor buffer of this type
	size_t GetDescriptorStride(DescriptorHeapType type) const;

	VkDevice GetVulkanDevice() const { return m_device->Get(); }

	bool UseDescriptorHeap() const;
	bool UseDescriptorBuffer() const { return !UseDescriptorHeap(); }

	bool UseDeviceAddressCommands() const;

	// Queue families that resources can be used on.  Must be set before any resources are created.
	void SetQueueFamilyIndices(const std::vector<uint32_t>& queueFamilyIndices);

	// When the queues span more than one queue family, makes the resource VK_SHARING_MODE_CONCURRENT
	// across all of them, so it can be used on any queue without queue family ownership transfers.
	void SetConcurrentSharingMode(VkBufferCreateInfo& createInfo) const noexcept;
	void SetConcurrentSharingMode(VkImageCreateInfo& createInfo) const noexcept;

protected:
	wil::com_ptr<CVkImage> CreateImage(const ImageDesc& imageDesc);

	VkImageViewCreateInfo GetImageViewCreateInfo(const ImageViewDesc& imageViewDesc);
	wil::com_ptr<CVkImageView> CreateImageView(const ImageViewDesc& imageViewDesc);

	wil::com_ptr<CVkShaderModule> CreateShaderModule(Shader* shader);
	wil::com_ptr<CVkPipelineCache> CreatePipelineCache() const;

	DescriptorSetLayoutPtr CreateDescriptorSetLayout(const RootParameter& rootParameter);

	DescriptorSetLayoutPtr GetOrCreatePlaceholderDescriptorSetLayout();

	TexturePtr CreateTextureSimple(TextureDimension dimension, const TextureDesc& textureDesc);

	RootSignaturePtr CreateRootSignatureForDescriptorBuffer(const RootSignatureDesc& rootSignatureDesc);
	RootSignaturePtr CreateRootSignatureForDescriptorHeap(const RootSignatureDesc& rootSignatureDesc);

	std::shared_ptr<DescriptorHeapBase> CreateDescriptorHeapInternal(const DescriptorHeapDesc& descriptorHeapDesc);

	wil::com_ptr<CVkBuffer> CreateAccelerationStructureBuffer(const VkAccelerationStructureBuildSizesInfoKHR& buildSizesInfo);
	wil::com_ptr<CVkBuffer> CreateRayTracingScratchBuffer(const VkAccelerationStructureBuildSizesInfoKHR& buildSizesInfo);
	wil::com_ptr<CVkBuffer> CreateRayTracingInstanceBuffer(size_t sizeInBytes, const void* initialData, const std::string& name);

protected:
	wil::com_ptr<CVkDevice> m_device;
	wil::com_ptr<CVmaAllocator> m_allocator;

	// Device caps
	Luna::DeviceCaps m_caps{};

	// Unique queue family indices used by the graphics, compute, and copy queues
	std::vector<uint32_t> m_queueFamilyIndices;

	// Pipeline layout cache (RootSignature)
	std::mutex m_pipelineLayoutMutex;
	std::map<size_t, wil::com_ptr<CVkPipelineLayout>> m_pipelineLayoutHashMap;

	// Shader modules
	std::mutex m_shaderModuleMutex;
	std::map<size_t, wil::com_ptr<CVkShaderModule>> m_shaderModuleHashMap;

	// Pipeline cache
	wil::com_ptr<CVkPipelineCache> m_pipelineCache;

	// Sampler state cache
	std::mutex m_samplerMutex;
	std::unordered_map<size_t, wil::com_ptr<CVkSampler>> m_samplerMap;

	// Placeholder descriptor set layout, for gaps in pipeline layouts
	std::mutex m_placeholderDescriptorSetLayoutMutex;
	DescriptorSetLayoutPtr m_placeholderDescriptorSetLayout;

	// Placeholder descriptor buffers (resource, sampler)
	std::mutex m_placeholderDescriptorBufferMutex;
	std::array<wil::com_ptr<CVkBuffer>, 2> m_placeholderDescriptorBuffers;

	// Default sampler heap (descriptor heap path)
	std::mutex m_defaultSamplerHeapMutex;
	std::shared_ptr<DescriptorHeapBase> m_defaultSamplerHeap;
};


Device* GetVulkanDevice();

} // namespace Luna::VK