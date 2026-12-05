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

#include "Graphics\Vulkan\VulkanCommon.h"
#include "Graphics\RootSignature.h"
#include "Graphics\Vulkan\DescriptorAllocationVK.h"
#include "Graphics\Vulkan\DescriptorHeapVK.h"


namespace Luna::VK
{

// Forward declarations
class BufferRootSignature;
class CommandContextVK;
class Descriptor;
class DescriptorSetLayout;
class HeapRootSignature;


// Dynamic descriptors for the descriptor buffer (VK_EXT_descriptor_buffer) path.
//
// Descriptors are staged in a CPU-side copy of each descriptor set (one per table root parameter).
// Before a draw/dispatch, dirty sets are copied into a transient descriptor buffer and bound with
// vkCmdSetDescriptorBufferOffsetsEXT.  Transient buffers are recycled once the GPU is done with them.
class DynamicDescriptorBuffer
{
public:
	DynamicDescriptorBuffer(CommandContextVK& owningContext, DescriptorHeapType bufferType);
	~DynamicDescriptorBuffer();

	static void DestroyAll();

	void CleanupUsedBuffers(uint64_t fenceValue);

	void ParseRootSignature(const BufferRootSignature& rootSignature, bool graphicsPipe);

	// Stage a descriptor.  binding is the Vulkan binding index, i.e. the shader register plus the register shift.
	void SetDescriptor(bool graphicsPipe, uint32_t rootIndex, uint32_t binding, uint32_t arrayIndex, const Descriptor* descriptor);

	bool HasDirtyDescriptors(bool graphicsPipe) const;
	void UpdateAndBindDescriptorSets(VkCommandBuffer commandBuffer, bool graphicsPipe);

	// Mark every set that has descriptors as dirty, so it's copied and bound again before the next draw/dispatch.
	// Needed when the bound descriptor buffers or the command buffer change underneath us.
	void UnbindAllValid();

	// Descriptor buffer binding index used by this dynamic buffer
	uint32_t GetBindingSlot() const noexcept { return m_bindingSlot; }

private:
	struct PooledBuffer
	{
		wil::com_ptr<CVkBuffer> buffer;
		std::byte* mappedMemory{ nullptr };
	};

	// Static methods
	static PooledBuffer* RequestDescriptorBuffer(DescriptorHeapType bufferType);
	static void DiscardDescriptorBuffers(DescriptorHeapType bufferType, uint64_t fenceValueForReset, const std::vector<PooledBuffer*>& usedBuffers);
	static size_t GetBufferSize(DescriptorHeapType bufferType);

	bool HasSpace(size_t neededSpace) const noexcept
	{
		return (m_currentBuffer != nullptr && m_currentOffset + neededSpace <= m_bufferSize);
	}

	void RetireCurrentBuffer();
	void RetireUsedBuffers(uint64_t fenceValue);

private:
	// Static members
	static const size_t sm_numResourceDescriptors = (1 << 16);
	static const size_t sm_numSamplerDescriptors = (1 << 10);
	static const size_t sm_numCachedDescriptors = 32 * MaxRootParameters;
	static std::mutex sm_mutex;
	static std::vector<std::unique_ptr<PooledBuffer>> sm_descriptorBufferPool[2];
	static std::queue<std::pair<uint64_t, PooledBuffer*>> sm_retiredDescriptorBuffers[2];
	static std::queue<PooledBuffer*> sm_availableDescriptorBuffers[2];

	// Non-static members
	CommandContextVK& m_owningContext;
	const DescriptorHeapType m_bufferType;
	uint32_t m_bindingSlot{ 0 };

	PooledBuffer* m_currentBuffer{ nullptr };
	size_t m_currentOffset{ 0 };
	size_t m_bufferSize{ 0 };
	size_t m_offsetAlignment{ 0 };

	std::vector<PooledBuffer*> m_retiredBuffers;

	struct DescriptorCache
	{
		// Pointers to the cached descriptor memory for each table
		std::array<DescriptorAllocation, MaxRootParameters> tableAllocations;

		// Data flags
		std::array<bool, MaxRootParameters> hasActiveData;	// At least one descriptor has been set
		std::array<bool, MaxRootParameters> hasDirtyData;	// Needs to be copied and bound

		// Table sizes
		std::array<size_t, MaxRootParameters> tableSizes;

		// Table offsets in the current descriptor buffer
		std::array<size_t, MaxRootParameters> bindingOffsets;

		// Remap table
		std::array<uint8_t, MaxRootParameters> activeTables;
		uint8_t numActiveTables{ 0 };

		// Descriptor set layouts
		std::array<DescriptorSetLayout*, MaxRootParameters> descriptorSetLayouts;

		// Cached descriptor memory
		std::byte* descriptorMemory{ nullptr };
		size_t allocatedSize{ 0 };	// Total size in bytes of the descriptorMemory buffer
		size_t currentOffset{ 0 };	// Current offset into descriptorMemory buffer
		size_t freeSpace{ 0 };		// Remaining free space (allocatedSize - currentOffset)

		VkPipelineLayout pipelineLayout{ VK_NULL_HANDLE };

		void SetDescriptor(uint32_t rootIndex, uint32_t binding, uint32_t arrayIndex, const Descriptor* descriptor);

		void Allocate(uint32_t rootIndex, size_t requiredSize, size_t offsetAlignment);

		void Clear();

		// Total size of the tables that have descriptors (dirtyOnly: only those that are also dirty)
		size_t GetRequiredSize(bool dirtyOnly) const;
		bool HasDirtyData() const;
		void MarkActiveTablesDirty();
	};

	DescriptorCache m_graphicsCache;
	DescriptorCache m_computeCache;

private:
	void CopyDescriptors(DescriptorCache& descriptorCache);
	void BindDescriptorSetOffsets(VkCommandBuffer commandBuffer, DescriptorCache& descriptorCache, bool graphicsPipe);
};


// Dynamic descriptors for the descriptor heap (VK_EXT_descriptor_heap) path.  Port of the DX12
// DynamicDescriptorHeap.
//
// Descriptors are staged per descriptor table range.  Before a draw/dispatch, stale tables are copied
// into the dynamic region of the root signature's DescriptorHeap, and the push data index of each range
// is pointed at the copy.  Unlike the DX12 version, the descriptors live in the same heap as the
// application's static descriptors (each DescriptorHeap reserves a dynamic region, split into pages), so
// dynamic and static tables can be mixed freely and running out of space never requires a heap switch.
class DynamicDescriptorHeap
{
public:
	explicit DynamicDescriptorHeap(CommandContextVK& owningContext);

	void CleanupUsedPages(uint64_t fenceValue);

	// Deduce the cache layout needed to support the descriptor tables of the root signature
	void ParseRootSignature(const HeapRootSignature& rootSignature, bool graphicsPipe);

	// Stage a descriptor for the table at rootIndex
	void SetDescriptor(bool graphicsPipe, uint32_t rootIndex, DescriptorRegisterType registerType, uint32_t shaderRegister, const Descriptor* descriptor);

	// Copy stale tables into the descriptor heap and update their push data indices.  Also makes
	// sure the heap holding the tables is bound.
	void CommitStagedTables(bool graphicsPipe);

	// Mark all tables that have descriptors as stale, so they are uploaded again
	void UnbindAllValid();

private:
	struct RangeCache
	{
		DescriptorClass descriptorClass{ DescriptorClass::Image };
		DescriptorRegisterType registerType{ DescriptorRegisterType::SRV };
		uint32_t startRegister{ 0 };
		uint32_t numDescriptors{ 0 };
		uint32_t pushOffset{ 0 };
		uint32_t firstDescriptor{ 0 };	// Index of the range's first entry in DescriptorCache::descriptors
		uint32_t numAssigned{ 0 };		// One past the highest descriptor that has been set
	};

	struct TableCache
	{
		uint32_t firstRange{ 0 };
		uint32_t numRanges{ 0 };
	};

	struct DescriptorCache
	{
		DescriptorHeap* heap{ nullptr };
		uint32_t tableBitmap{ 0 };		// Table root parameters
		uint32_t validBitmap{ 0 };		// Tables with at least one descriptor set
		uint32_t staleBitmap{ 0 };		// Tables that must be uploaded before the next draw/dispatch
		std::array<TableCache, MaxRootParameters> tables;
		std::vector<RangeCache> ranges;
		std::vector<const Descriptor*> descriptors;

		void Clear();
	};

	struct PageState
	{
		DynamicDescriptorPage page;
		uint32_t numUsed{ 0 };
	};

	struct RetiredPages
	{
		DescriptorHeap* heap{ nullptr };
		std::array<std::vector<uint32_t>, 3> pageIndices;	// Indexed by DescriptorClass
	};

	bool Allocate(DescriptorClass descriptorClass, uint32_t count, uint32_t& heapIndex, std::byte*& mem);
	void RetireCurrentPages();
	void RetirePage(DescriptorClass descriptorClass, uint32_t pageIndex);

private:
	CommandContextVK& m_owningContext;

	// Heap that holds this context's current pages
	DescriptorHeap* m_currentHeap{ nullptr };
	std::array<PageState, 3> m_currentPages;
	std::array<size_t, 3> m_descriptorSizes{};
	std::vector<RetiredPages> m_retiredPages;

	DescriptorCache m_graphicsCache;
	DescriptorCache m_computeCache;
};

} // namespace Luna::VK