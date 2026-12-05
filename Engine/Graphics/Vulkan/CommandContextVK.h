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

#include "Graphics\CommandContext.h"
#include "Graphics\Vulkan\VulkanCommon.h"
#include "Graphics\Vulkan\DynamicDescriptorHeapVK.h"
#include "Graphics\Vulkan\LinearAllocatorVK.h"

using namespace Microsoft::WRL;


namespace Luna::VK
{

// Forward declarations
class BufferRootSignature;
class ColorBuffer;
class ComputeContext;
class DepthBuffer;
class GpuBuffer;
class GraphicsContext;
class HeapRootSignature;


struct TextureBarrier
{
	VkImage image{ VK_NULL_HANDLE };
	VkFormat format{ VK_FORMAT_UNDEFINED };
	VkImageAspectFlags imageAspect{ 0 };
	ResourceState beforeState{ ResourceState::Undefined };
	ResourceState afterState{ ResourceState::Undefined };
	uint32_t numMips{ 1 };
	uint32_t mipLevel{ 0 };
	uint32_t arraySizeOrDepth{ 1 };
	uint32_t arraySlice{ 0 };
	bool bWholeTexture{ false };
	bool bUAVBarrier{ false };
};


struct BufferBarrier
{
	VkBuffer buffer{ VK_NULL_HANDLE };
	ResourceState beforeState{ ResourceState::Undefined };
	ResourceState afterState{ ResourceState::Undefined };
	size_t size{ 0 };
	bool bUAVBarrier{ false };
};


class CommandContextVK final : public ICommandContext
{
	friend class DynamicDescriptorHeap;

public:
	CommandContextVK(CVkDevice* device, CommandListType type);
	~CommandContextVK() = default;

	void SetId(const std::string& id) override { m_id = id; }
	CommandListType GetType() const override { return m_commandListType; }

	// Debug events and markers
	void BeginEvent(const char* label) override;
	void EndEvent() override;
	void SetMarker(const char* label) override;

	void Reset() override;
	void Initialize() override;

	void BeginFrame() override;

	uint64_t Flush(bool bWaitForCompletion) override;
	uint64_t Finish(bool bWaitForCompletion) override;

	void CopyColorBuffer(IColorBuffer* dest, IColorBuffer* src) override;

	void TransitionResource(IColorBuffer* colorBuffer, ResourceState newState, bool bFlushImmediate) override;
	void TransitionResource(IDepthBuffer* depthBuffer, ResourceState newSTate, bool bFlushImmediate) override;
	void TransitionResource(IGpuBuffer* gpuBuffer, ResourceState newState, bool bFlushImmediate) override;
	void TransitionResource(ITexture* texture, ResourceState newState, bool bFlushImmediate) override;
	void InsertUAVBarrier(const IColorBuffer* colorBuffer, bool bFlushImmediate) override;
	void InsertUAVBarrier(const IGpuBuffer* gpuBuffer, bool bFlushImmediate) override;
	void FlushResourceBarriers() override;

	DynAlloc ReserveUploadMemory(size_t sizeInBytes) override;

	void ClearUAV(IGpuBuffer* gpuBuffer) override;
	//void ClearUAV(IColorBuffer* colorBuffer) override;
	void ClearColor(IColorBuffer* colorBuffer) override;
	void ClearColor(IColorBuffer* colorBuffer, Color clearColor) override;
	void ClearDepth(IDepthBuffer* depthBuffer) override;
	void ClearStencil(IDepthBuffer* depthBuffer) override;
	void ClearDepthAndStencil(IDepthBuffer* depthBuffer) override;

	void BeginRendering(uint32_t width, uint32_t height) override;
	void BeginRendering(const IColorBuffer* colorBuffer) override;
	void BeginRendering(const IColorBuffer* colorBuffer, const IDepthBuffer* depthBuffer, DepthStencilAspect depthStencilAspect) override;
	void BeginRendering(const IDepthBuffer* depthBuffer, DepthStencilAspect depthStencilAspect) override;
	void BeginRendering(std::span<const IColorBuffer*> colorBuffers) override;
	void BeginRendering(std::span<const IColorBuffer*> colorBuffers, const IDepthBuffer* depthBuffer, DepthStencilAspect depthStencilAspect) override;
	void EndRendering() override;

	void BeginQuery(const IQueryHeap* queryHeap, uint32_t heapIndex) override;
	void EndQuery(const IQueryHeap* queryHeap, uint32_t heapIndex) override;
	void ResolveQueries(const IQueryHeap* queryHeap, uint32_t startIndex, uint32_t numQueries, const IGpuBuffer* destBuffer, uint64_t destBufferOffset) override;
	void ResetQueries(const IQueryHeap* queryHeap, uint32_t startIndex, uint32_t numQueries) override;

	void SetRootSignature(CommandListType type, const IRootSignature* rootSignature) override;
	void SetGraphicsPipeline(const IGraphicsPipeline* graphicsPipeline) override;
	void SetComputePipeline(const IComputePipeline* computePipeline) override;
	void SetMeshletPipeline(const IMeshletPipeline* meshletPipeline) override;
	void SetRayTracingPipeline(const IRayTracingPipeline* rayTracingPipeline) override;

	void SetViewport(float x, float y, float w, float h, float minDepth = 0.0f, float maxDepth = 1.0f) override;
	void SetScissor(uint32_t left, uint32_t top, uint32_t right, uint32_t bottom) override;
	void SetStencilRef(uint32_t stencilRef) override;
	void SetBlendFactor(Color blendFactor) override;
	void SetPrimitiveTopology(PrimitiveTopology topology) override;
	void SetDepthBias(float depthBiasConstantFactor, float depthBiasClamp, float depthBiasSlopeFactor) override;
	void SetShadingRate(ShadingRate shadingRate, const ShadingRateCombiner shadingRateCombiners[2]) override;

	// Descriptor heaps
	void BindDescriptorHeap(IDescriptorHeap* descriptorHeap);

	// Push constants
	void SetConstantArray(CommandListType type, uint32_t rootIndex, uint32_t numConstants, const void* constants, uint32_t offset) override;
	void SetConstant(CommandListType type, uint32_t rootIndex, uint32_t offset, DWParam val) override;
	void SetConstants(CommandListType type, uint32_t rootIndex, DWParam x) override;
	void SetConstants(CommandListType type, uint32_t rootIndex, DWParam x, DWParam y) override;
	void SetConstants(CommandListType type, uint32_t rootIndex, DWParam x, DWParam y, DWParam z) override;
	void SetConstants(CommandListType type, uint32_t rootIndex, DWParam x, DWParam y, DWParam z, DWParam w) override;

	// Push descriptors
	void SetRootCBV(CommandListType type, uint32_t rootIndex, const IGpuBuffer* gpuBuffer, size_t offsetInBytes) override;
	void SetRootSRV(CommandListType type, uint32_t rootIndex, const IGpuBuffer* gpuBuffer, size_t offsetInBytes) override;
	void SetRootUAV(CommandListType type, uint32_t rootIndex, const IGpuBuffer* gpuBuffer, size_t offsetInBytes) override;

	// Descriptor tables
	void SetDescriptors(CommandListType type, uint32_t rootIndex, IDescriptorSet* descriptorSet) override;
	void SetResources(CommandListType type, ResourceSet& resourceSet) override;

	// Dynamic SRVs, using DynamicDescriptorHeap
	void SetSRV(CommandListType type, uint32_t rootIndex, uint32_t srvRegister, const IColorBuffer* colorBuffer) override;
	void SetSRV(CommandListType type, uint32_t rootIndex, uint32_t srvRegister, const IDepthBuffer* depthBuffer, bool depthSrv) override;
	void SetSRV(CommandListType type, uint32_t rootIndex, uint32_t srvRegister, const IGpuBuffer* gpuBuffer) override;
	void SetSRV(CommandListType type, uint32_t rootIndex, uint32_t srvRegister, const ITexture* texture) override;

	// Dynamic UAVs, using DynamicDescriptorHeap
	void SetUAV(CommandListType type, uint32_t rootIndex, uint32_t uavRegister, const IColorBuffer* colorBuffer) override;
	void SetUAV(CommandListType type, uint32_t rootIndex, uint32_t uavRegister, const IDepthBuffer* depthBuffer) override;
	void SetUAV(CommandListType type, uint32_t rootIndex, uint32_t uavRegister, const IGpuBuffer* gpuBuffer) override;

	// Dynamic CBV, using DynamicDescriptorHeap
	void SetCBV(CommandListType type, uint32_t rootIndex, uint32_t cbvRegister, const IGpuBuffer* gpuBuffer) override;

	// Dynamic sampler, using DynamicDescriptorHeap
	void SetSampler(CommandListType type, uint32_t rootIndex, uint32_t samplerRegister, const ISampler* sampler) override;

	void SetIndexBuffer(const IGpuBuffer* gpuBuffer) override;
	void SetVertexBuffer(uint32_t slot, const IGpuBuffer* gpuBuffer) override;
	void SetDynamicVertexBuffer(uint32_t slot, size_t numVertices, size_t vertexStride, DynAlloc dynAlloc) override;
	void SetDynamicVertexBuffer(uint32_t slot, size_t numVertices, size_t vertexStride, const void* data) override;
	void SetDynamicIndexBuffer(uint32_t indexCount, bool indexSize16Bit, DynAlloc dynAlloc) override;
	void SetDynamicIndexBuffer(uint32_t indexCount, bool indexSize16Bit, const void* data) override;

	void DrawInstanced(uint32_t vertexCountPerInstance, uint32_t instanceCount,
		uint32_t startVertexLocation, uint32_t startInstanceLocation) override;
	void DrawIndexedInstanced(uint32_t indexCountPerInstance, uint32_t instanceCount, uint32_t startIndexLocation,
		int32_t baseVertexLocation, uint32_t startInstanceLocation) override;
	void DrawIndirect(const IGpuBuffer* argumentBuffer, uint64_t argumentBufferOffset) override;
	void DrawIndexedIndirect(const IGpuBuffer* argumentBuffer, uint64_t argumentBufferOffset) override;

	void DispatchMesh(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ) override;

	void DispatchRays(ShaderBindingTable* shaderBindingTable, uint32_t width, uint32_t height, uint32_t depth) override;

	void Resolve(const IColorBuffer* srcBuffer, const IColorBuffer* destBuffer, Format format) override;

	void Dispatch(uint32_t groupCountX = 1, uint32_t groupCountY = 1, uint32_t groupCountZ = 1) override;
	void Dispatch1D(uint32_t threadCountX, uint32_t groupSizeX = 64) override;
	void Dispatch2D(uint32_t threadCountX, uint32_t threadCountY, uint32_t groupSizeX = 8, uint32_t groupSizeY = 8) override;
	void Dispatch3D(uint32_t threadCountX, uint32_t threadCountY, uint32_t threadCountZ, uint32_t groupSizeX, uint32_t groupSizeY, uint32_t groupSizeZ) override;
	void DispatchIndirect(const IGpuBuffer* argumentBuffer, uint64_t argumentBufferOffset) override;

	// Platform-specific methods

	// Descriptor buffers.  Binding slots 0 and 1 hold the application's resource and sampler descriptor
	// buffers (BindDescriptorHeap).  When the device has enough descriptor buffer bindings, slots 2 and 3
	// hold the dynamic descriptor buffers, so they don't displace the application's buffers.
	void SetDescriptorBuffers(std::span<DescriptorHeapType> bufferTypes, std::span<VkBuffer> buffers);
	void SetDynamicDescriptorBuffer(uint32_t slot, VkBuffer descriptorBuffer);
	static uint32_t GetDynamicDescriptorBufferSlot(DescriptorHeapType bufferType);

	void SetDescriptorHeap(DescriptorHeapType heapType, VkBindHeapInfoEXT bindInfo);
	void SetDescriptorHeaps(std::span<DescriptorHeapType> heapTypes, std::span<VkBindHeapInfoEXT> bindInfos);
	bool IsDescriptorHeapBound(const IDescriptorHeapVK* descriptorHeap) const;

	VkCommandBuffer GetCommandBuffer() const noexcept { return m_commandBuffer; }

private:
	void ClearDepthAndStencil_Internal(IDepthBuffer* depthBuffer, VkImageAspectFlags flags);

	void InitializeBuffer_Internal(IGpuBuffer* destBuffer, const void* bufferData, size_t numBytes, size_t offset) override;
	void InitializeTexture_Internal(ITexture* texture, const TextureInitializer& texInit) override;
	void BuildAccelerationStructure_Internal(const RayTracingBuildInfoBase* buildInfo) override;
	void SetDescriptors_Internal(CommandListType type, uint32_t rootIndex, IDescriptorSet* descriptorSet);

	void BindDescriptorBuffers();
	void BindDescriptorHeaps(bool bindResourceHeap = true, bool bindSamplerHeap = true);

	void UpdateAndBindDynamicDescriptors(bool graphicsPipe);
	void SetDynamicDescriptor(CommandListType type, uint32_t rootIndex, DescriptorRegisterType registerType, uint32_t shaderRegister, const IDescriptor* descriptor);

	void SetRenderingArea(uint32_t width, uint32_t height);
	void SetRenderingArea(const ColorBuffer& colorBuffer);
	void SetRenderingArea(const DepthBuffer& depthBuffer);
	void BeginRenderingBlock();
	void ResetRenderTargets();

	void ParseRootSignature(CommandListType type);
	bool IsRootSignatureParsed(CommandListType type) const noexcept
	{
		return (type == CommandListType::Graphics) ? m_isGraphicsRootSignatureParsed : m_isComputeRootSignatureParsed;
	}

	void SetPushData(uint32_t offset, const void* data, size_t size);
	void CommitPushData();

	// Pre-draw, pre-dispatch
	void PreDraw();
	void PreDispatch();

	// Helper to set push data (descriptor heap) or push constants (descriptor buffer)
	void SetPushDataOrPushConstants(CommandListType type, uint32_t rootIndex, uint32_t offset, const void* data, uint32_t size);

	const IRootSignature* GetRootSignature(CommandListType type) const;

	size_t GetPendingBarrierCount() const noexcept { return m_textureBarriers.size() + m_bufferBarriers.size(); }

	VkPipelineBindPoint GetBindPoint(CommandListType type) const noexcept 
	{
		return type == CommandListType::Compute ? VK_PIPELINE_BIND_POINT_COMPUTE : VK_PIPELINE_BIND_POINT_GRAPHICS;
	}

	VkPipelineLayout GetPipelineLayout(CommandListType type) const noexcept 
	{ 
		return (type == CommandListType::Compute) ? m_computePipelineLayout : m_graphicsPipelineLayout; 
	}

	// Descriptor buffer
	void SetRootBufferForDescriptorBuffer(CommandListType type, const BufferRootSignature* rootSignature, uint32_t rootIndex, const GpuBuffer* gpuBuffer, size_t offsetInBytes);

	// Descriptor heap
	void SetRootBufferForDescriptorHeap(const HeapRootSignature* rootSignature, uint32_t rootIndex, const GpuBuffer* gpuBuffer, size_t offsetInBytes);

private:
	std::string m_id;
	wil::com_ptr<CVkDevice> m_device;
	CommandListType m_commandListType;

	// Dynamic descriptors (descriptor buffer path)
	DynamicDescriptorBuffer m_dynamicResourceDescriptorBuffer;
	DynamicDescriptorBuffer m_dynamicSamplerDescriptorBuffer;

	// Dynamic descriptors (descriptor heap path)
	DynamicDescriptorHeap m_dynamicDescriptorHeap;

	VkCommandBuffer m_commandBuffer{ VK_NULL_HANDLE };

	bool m_bInvertedViewport{ true };
	bool m_hasPendingDebugEvent{ false };
	bool m_isRendering{ false };

	// Resource barriers
	std::vector<TextureBarrier> m_textureBarriers;
	std::vector<BufferBarrier> m_bufferBarriers;
	std::vector<VkMemoryBarrier2> m_memoryBarriers;
	std::vector<VkBufferMemoryBarrier2> m_bufferMemoryBarriers;
	std::vector<VkImageMemoryBarrier2> m_imageMemoryBarriers;

	// Render target state
	std::array<VkRenderingAttachmentInfo, 8> m_rtvs;
	std::array<VkFormat, 8> m_rtvFormats;
	uint32_t m_numRtvs{ 0 };
	VkRenderingAttachmentInfo m_dsv;
	VkFormat m_dsvFormat{ VK_FORMAT_UNDEFINED };
	bool m_hasDsv{ false };
	VkRect2D m_renderingArea;

	// Pipeline state
	VkPipelineLayout m_graphicsPipelineLayout{ VK_NULL_HANDLE };
	VkPipelineLayout m_computePipelineLayout{ VK_NULL_HANDLE };
	VkPipeline m_graphicsPipeline{ VK_NULL_HANDLE };
	VkPipeline m_computePipeline{ VK_NULL_HANDLE };
	std::array<VkShaderStageFlags, MaxRootParameters> m_shaderStages;
	VkPrimitiveTopology m_primitiveTopology{ VK_PRIMITIVE_TOPOLOGY_MAX_ENUM };
	bool m_isRayTracingPipelineBound{ false };

	// Descriptor buffers, by binding slot (see SetDescriptorBuffers)
	static constexpr uint32_t MaxDescriptorBufferSlots{ 4 };
	VkBuffer m_currentDescriptorBuffers[MaxDescriptorBufferSlots];

	// Descriptor heaps
	bool m_useDescriptorHeaps{ false };
	VkBuffer m_currentDescriptorHeaps[2];
	VkBindHeapInfoEXT m_currentDescriptorHeapBindings[2];

	// Push data
	uint32_t m_maxPushDataSize{ 0 };

	std::unique_ptr<std::byte[]> m_pushData;
	uint32_t m_pushDataCurrentSize{ 0 };
	bool m_pushDataDirty{ false };

	// Device address commands
	bool m_useDeviceAddressCommands{ false };

	const IRootSignature* m_graphicsRootSignature{ nullptr };
	const IRootSignature* m_computeRootSignature{ nullptr };
	bool m_isComputeRootSignatureParsed{ false };
	bool m_isGraphicsRootSignatureParsed{ false };

	LinearAllocator m_cpuLinearAllocator;
};

} // namespace Luna::VK