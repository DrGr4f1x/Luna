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

#include "DynamicDescriptorHeapVK.h"

#include "CommandContextVK.h"
#include "DescriptorVK.h"
#include "DeviceManagerVK.h"
#include "DeviceVK.h"
#include "RootSignatureVK.h"

using namespace std;


namespace Luna::VK
{

std::mutex DynamicDescriptorBuffer::sm_mutex;
std::vector<std::unique_ptr<DynamicDescriptorBuffer::PooledBuffer>> DynamicDescriptorBuffer::sm_descriptorBufferPool[2];
std::queue<std::pair<uint64_t, DynamicDescriptorBuffer::PooledBuffer*>> DynamicDescriptorBuffer::sm_retiredDescriptorBuffers[2];
std::queue<DynamicDescriptorBuffer::PooledBuffer*> DynamicDescriptorBuffer::sm_availableDescriptorBuffers[2];


static size_t GetDescriptorSize(DescriptorHeapType bufferType)
{
	auto device = GetVulkanDevice();

	return (bufferType == DescriptorHeapType::Resource) ?
		device->GetDeviceCaps().descriptorBuffer.descriptorSize.largest :
		device->GetDeviceCaps().descriptorBuffer.descriptorSize.sampler;
}


DynamicDescriptorBuffer::DynamicDescriptorBuffer(CommandContextVK& owningContext, DescriptorHeapType bufferType)
	: m_owningContext{ owningContext }
	, m_bufferType{ bufferType }
{
	m_offsetAlignment = GetVulkanDevice()->GetDeviceCaps().descriptorBuffer.descriptorBufferOffsetAlignment;
	m_bindingSlot = CommandContextVK::GetDynamicDescriptorBufferSlot(bufferType);

	const size_t descriptorSize = GetDescriptorSize(bufferType);
	const size_t descriptorCacheMemorySize = sm_numCachedDescriptors * descriptorSize;

	// Alignment for _aligned_malloc must be a non-zero power of 2.  The caps are zero when the descriptor
	// buffer extension isn't in use; the cache is never touched in that case.
	const size_t cacheAlignment = std::max<size_t>(m_offsetAlignment, 16);

	m_graphicsCache.descriptorMemory = (std::byte*)_aligned_malloc(std::max<size_t>(descriptorCacheMemorySize, 1), cacheAlignment);
	m_computeCache.descriptorMemory = (std::byte*)_aligned_malloc(std::max<size_t>(descriptorCacheMemorySize, 1), cacheAlignment);

	m_graphicsCache.allocatedSize = descriptorCacheMemorySize;
	m_computeCache.allocatedSize = descriptorCacheMemorySize;

	ZeroMemory(m_graphicsCache.descriptorMemory, descriptorCacheMemorySize);
	ZeroMemory(m_computeCache.descriptorMemory, descriptorCacheMemorySize);

	m_graphicsCache.Clear();
	m_computeCache.Clear();
}


DynamicDescriptorBuffer::~DynamicDescriptorBuffer()
{
	_aligned_free(m_graphicsCache.descriptorMemory);
	_aligned_free(m_computeCache.descriptorMemory);
}


void DynamicDescriptorBuffer::DestroyAll()
{
	lock_guard<mutex> CS(sm_mutex);

	for (uint32_t i = 0; i < 2; ++i)
	{
		for (auto& pooledBuffer : sm_descriptorBufferPool[i])
		{
			vmaUnmapMemory(pooledBuffer->buffer->GetAllocator(), pooledBuffer->buffer->GetAllocation());
		}
		sm_descriptorBufferPool[i].clear();
		sm_retiredDescriptorBuffers[i] = {};
		sm_availableDescriptorBuffers[i] = {};
	}
}


void DynamicDescriptorBuffer::CleanupUsedBuffers(uint64_t fenceValue)
{
	RetireCurrentBuffer();
	RetireUsedBuffers(fenceValue);
	m_graphicsCache.Clear();
	m_computeCache.Clear();
}


void DynamicDescriptorBuffer::ParseRootSignature(const BufferRootSignature& rootSignature, bool graphicsPipe)
{
	auto& descriptorCache = graphicsPipe ? m_graphicsCache : m_computeCache;

	const bool isSamplerBuffer = m_bufferType == DescriptorHeapType::Sampler;

	descriptorCache.Clear();

	descriptorCache.pipelineLayout = rootSignature.GetPipelineLayout();

	size_t totalSize = 0;

	const uint32_t numRootParameters = rootSignature.GetNumRootParameters();
	for (uint32_t i = 0; i < numRootParameters; ++i)
	{
		const auto& rootParameter = rootSignature.GetRootParameter(i);

		if (rootParameter.parameterType == RootParameterType::Table && isSamplerBuffer == rootParameter.IsSamplerTable())
		{
			descriptorCache.descriptorSetLayouts[i] = rootSignature.GetDescriptorSetLayout(i);

			const size_t descriptorSetLayoutSize = descriptorCache.descriptorSetLayouts[i]->GetDescriptorSetSize();
			descriptorCache.Allocate(i, descriptorSetLayoutSize, m_offsetAlignment);

			descriptorCache.tableSizes[i] = descriptorSetLayoutSize;
			totalSize += descriptorSetLayoutSize;

			descriptorCache.activeTables[descriptorCache.numActiveTables] = (uint8_t)i;
			descriptorCache.numActiveTables++;
		}
	}

	assert(totalSize == (isSamplerBuffer ? rootSignature.GetSamplerDescriptorSetLayoutSize() : rootSignature.GetResourceDescriptorSetLayoutSize()));
	(void)totalSize;
}


void DynamicDescriptorBuffer::SetDescriptor(bool graphicsPipe, uint32_t rootIndex, uint32_t binding, uint32_t arrayIndex, const Descriptor* descriptor)
{
	auto& descriptorCache = graphicsPipe ? m_graphicsCache : m_computeCache;
	descriptorCache.SetDescriptor(rootIndex, binding, arrayIndex, descriptor);
}


bool DynamicDescriptorBuffer::HasDirtyDescriptors(bool graphicsPipe) const
{
	const auto& descriptorCache = graphicsPipe ? m_graphicsCache : m_computeCache;
	return descriptorCache.HasDirtyData();
}


void DynamicDescriptorBuffer::UpdateAndBindDescriptorSets(VkCommandBuffer commandBuffer, bool graphicsPipe)
{
	auto& descriptorCache = graphicsPipe ? m_graphicsCache : m_computeCache;

	const size_t dirtySize = descriptorCache.GetRequiredSize(true);
	if (dirtySize == 0)
	{
		return;
	}

	// If we don't have enough space to hold the dirty descriptors, acquire a new buffer
	if (!HasSpace(dirtySize))
	{
		RetireCurrentBuffer();

		m_currentBuffer = RequestDescriptorBuffer(m_bufferType);
		m_bufferSize = GetBufferSize(m_bufferType);

		// The offsets of every bound set (both pipes) refer to the old buffer, so they all have to be
		// copied into the new buffer and bound again.
		UnbindAllValid();

		assert(HasSpace(descriptorCache.GetRequiredSize(true)));
	}

	// Copy dirty descriptor sets into the buffer
	CopyDescriptors(descriptorCache);

	// Bind the descriptor buffer (no-op if it's already bound)
	m_owningContext.SetDynamicDescriptorBuffer(m_bindingSlot, m_currentBuffer->buffer->Get());

	// Bind the descriptor set offsets
	BindDescriptorSetOffsets(commandBuffer, descriptorCache, graphicsPipe);
}


void DynamicDescriptorBuffer::UnbindAllValid()
{
	m_graphicsCache.MarkActiveTablesDirty();
	m_computeCache.MarkActiveTablesDirty();
}


/* static */ DynamicDescriptorBuffer::PooledBuffer* DynamicDescriptorBuffer::RequestDescriptorBuffer(DescriptorHeapType bufferType)
{
	lock_guard<mutex> CS(sm_mutex);

	uint32_t idx = bufferType == DescriptorHeapType::Sampler ? 1 : 0;

	while (!sm_retiredDescriptorBuffers[idx].empty() && GetVulkanDeviceManager()->IsFenceComplete(sm_retiredDescriptorBuffers[idx].front().first))
	{
		sm_availableDescriptorBuffers[idx].push(sm_retiredDescriptorBuffers[idx].front().second);
		sm_retiredDescriptorBuffers[idx].pop();
	}

	if (!sm_availableDescriptorBuffers[idx].empty())
	{
		PooledBuffer* pooledBuffer = sm_availableDescriptorBuffers[idx].front();
		sm_availableDescriptorBuffers[idx].pop();
		return pooledBuffer;
	}
	else
	{
		auto device = GetVulkanDevice();

		auto pooledBuffer = make_unique<PooledBuffer>();
		pooledBuffer->buffer = device->CreateDescriptorBuffer(bufferType, GetBufferSize(bufferType));

		// Keep the buffer persistently mapped
		ThrowIfFailed(vmaMapMemory(pooledBuffer->buffer->GetAllocator(), pooledBuffer->buffer->GetAllocation(), (void**)&pooledBuffer->mappedMemory));

		sm_descriptorBufferPool[idx].emplace_back(std::move(pooledBuffer));
		return sm_descriptorBufferPool[idx].back().get();
	}
}


/* static */ void DynamicDescriptorBuffer::DiscardDescriptorBuffers(DescriptorHeapType bufferType, uint64_t fenceValue, const vector<PooledBuffer*>& usedBuffers)
{
	const uint32_t idx = bufferType == DescriptorHeapType::Sampler ? 1 : 0;

	lock_guard<mutex> CS(sm_mutex);

	for (auto iter = usedBuffers.begin(); iter != usedBuffers.end(); ++iter)
	{
		sm_retiredDescriptorBuffers[idx].push(make_pair(fenceValue, *iter));
	}
}


void DynamicDescriptorBuffer::RetireCurrentBuffer()
{
	if (m_currentBuffer != nullptr)
	{
		m_retiredBuffers.push_back(m_currentBuffer);
		m_currentBuffer = nullptr;
	}
	m_currentOffset = 0;
	m_bufferSize = 0;
}


void DynamicDescriptorBuffer::RetireUsedBuffers(uint64_t fenceValue)
{
	if (!m_retiredBuffers.empty())
	{
		DiscardDescriptorBuffers(m_bufferType, fenceValue, m_retiredBuffers);
		m_retiredBuffers.clear();
	}
}


size_t DynamicDescriptorBuffer::GetBufferSize(DescriptorHeapType bufferType)
{
	const size_t descriptorSize = GetDescriptorSize(bufferType);

	const size_t numDescriptors = (bufferType == DescriptorHeapType::Resource) ?
		sm_numResourceDescriptors :
		sm_numSamplerDescriptors;

	return descriptorSize * numDescriptors;
}


void DynamicDescriptorBuffer::DescriptorCache::SetDescriptor(uint32_t rootIndex, uint32_t binding, uint32_t arrayIndex, const Descriptor* descriptor)
{
	assert(descriptorSetLayouts[rootIndex] != nullptr);
	assert(tableAllocations[rootIndex].mem != nullptr);

	size_t offset = descriptorSetLayouts[rootIndex]->GetBindingOffset(binding) + arrayIndex * descriptor->GetRawDescriptorSize();
	assert(offset + descriptor->GetRawDescriptorSize() <= tableSizes[rootIndex]);

	descriptor->CopyRawDescriptor((void*)(tableAllocations[rootIndex].mem + offset));

	hasActiveData[rootIndex] = true;
	hasDirtyData[rootIndex] = true;
}


void DynamicDescriptorBuffer::DescriptorCache::Allocate(uint32_t rootIndex, size_t requiredSize, size_t offsetAlignment)
{
	size_t alignedSize = Math::AlignUp(requiredSize, offsetAlignment);
	assert(freeSpace >= alignedSize);

	std::byte* allocation = descriptorMemory + currentOffset;
	currentOffset += alignedSize;

	freeSpace -= alignedSize;

	// Start from a clean table, so unset descriptors don't hold stale data from a previous root signature
	ZeroMemory(allocation, alignedSize);

	tableAllocations[rootIndex] = DescriptorAllocation{
		.mem			= allocation,
		.offsetInBytes	= (size_t)(allocation - descriptorMemory),
		.offsetInItems	= 0
	};
}


void DynamicDescriptorBuffer::DescriptorCache::Clear()
{
	for (uint32_t i = 0; i < MaxRootParameters; ++i)
	{
		tableAllocations[i].mem = nullptr;
		tableAllocations[i].offsetInBytes = 0;
		tableAllocations[i].offsetInItems = 0;

		hasActiveData[i] = false;
		hasDirtyData[i] = false;

		bindingOffsets[i] = (size_t)-1;

		tableSizes[i] = 0;

		descriptorSetLayouts[i] = nullptr;
		activeTables[i] = ~((uint8_t)0);
	}
	currentOffset = 0;
	freeSpace = allocatedSize;
	pipelineLayout = VK_NULL_HANDLE;
	numActiveTables = 0;
}


size_t DynamicDescriptorBuffer::DescriptorCache::GetRequiredSize(bool dirtyOnly) const
{
	size_t size = 0;
	for (uint8_t i = 0; i < numActiveTables; ++i)
	{
		const uint8_t rootIndex = activeTables[i];
		if (hasActiveData[rootIndex] && (!dirtyOnly || hasDirtyData[rootIndex]))
		{
			size += tableSizes[rootIndex];
		}
	}
	return size;
}


bool DynamicDescriptorBuffer::DescriptorCache::HasDirtyData() const
{
	for (uint8_t i = 0; i < numActiveTables; ++i)
	{
		if (hasDirtyData[activeTables[i]])
		{
			return true;
		}
	}
	return false;
}


void DynamicDescriptorBuffer::DescriptorCache::MarkActiveTablesDirty()
{
	for (uint8_t i = 0; i < numActiveTables; ++i)
	{
		const uint8_t rootIndex = activeTables[i];
		hasDirtyData[rootIndex] = hasActiveData[rootIndex];
	}
}


void DynamicDescriptorBuffer::CopyDescriptors(DynamicDescriptorBuffer::DescriptorCache& descriptorCache)
{
	size_t offset = m_currentOffset;

	for (uint8_t i = 0; i < descriptorCache.numActiveTables; ++i)
	{
		const uint8_t rootIndex = descriptorCache.activeTables[i];

		if (descriptorCache.hasDirtyData[rootIndex])
		{
			// Table sizes are multiples of descriptorBufferOffsetAlignment, so offset stays aligned
			const size_t tableSize = descriptorCache.tableSizes[rootIndex];
			memcpy(m_currentBuffer->mappedMemory + offset, descriptorCache.tableAllocations[rootIndex].mem, tableSize);
			descriptorCache.bindingOffsets[rootIndex] = offset;
			offset += tableSize;
		}
	}

	assert(offset <= m_bufferSize);
	m_currentOffset = offset;
}


void DynamicDescriptorBuffer::BindDescriptorSetOffsets(VkCommandBuffer commandBuffer, DynamicDescriptorBuffer::DescriptorCache& descriptorCache, bool graphicsPipe)
{
	const VkPipelineBindPoint bindPoint = graphicsPipe ? VK_PIPELINE_BIND_POINT_GRAPHICS : VK_PIPELINE_BIND_POINT_COMPUTE;

	// Bind runs of consecutive dirty sets with a single call
	std::array<uint32_t, MaxRootParameters> bufferIndices;
	std::array<VkDeviceSize, MaxRootParameters> offsets;
	uint32_t firstSet = 0;
	uint32_t setCount = 0;

	auto flush = [&]()
		{
			if (setCount > 0)
			{
				vkCmdSetDescriptorBufferOffsetsEXT(
					commandBuffer,
					bindPoint,
					descriptorCache.pipelineLayout,
					firstSet,
					setCount,
					bufferIndices.data(),
					offsets.data());
				setCount = 0;
			}
		};

	for (uint8_t i = 0; i < descriptorCache.numActiveTables; ++i)
	{
		const uint8_t rootIndex = descriptorCache.activeTables[i];

		if (descriptorCache.hasDirtyData[rootIndex])
		{
			if (setCount > 0 && rootIndex != firstSet + setCount)
			{
				flush();
			}

			if (setCount == 0)
			{
				firstSet = rootIndex;
			}

			bufferIndices[setCount] = m_bindingSlot;
			offsets[setCount] = descriptorCache.bindingOffsets[rootIndex];
			++setCount;

			descriptorCache.hasDirtyData[rootIndex] = false;
		}
	}

	flush();
}


//
// DynamicDescriptorHeap
//

DynamicDescriptorHeap::DynamicDescriptorHeap(CommandContextVK& owningContext)
	: m_owningContext{ owningContext }
{
	const auto& caps = GetVulkanDevice()->GetDeviceCaps();
	m_descriptorSizes[(uint32_t)DescriptorClass::Image] = caps.descriptorHeap.imageDescriptorSize;
	m_descriptorSizes[(uint32_t)DescriptorClass::Buffer] = caps.descriptorHeap.bufferDescriptorSize;
	m_descriptorSizes[(uint32_t)DescriptorClass::Sampler] = caps.descriptorHeap.samplerDescriptorSize;
}


void DynamicDescriptorHeap::CleanupUsedPages(uint64_t fenceValue)
{
	RetireCurrentPages();

	for (auto& retired : m_retiredPages)
	{
		for (uint32_t i = 0; i < 3; ++i)
		{
			if (!retired.pageIndices[i].empty())
			{
				retired.heap->DiscardDynamicPages((DescriptorClass)i, fenceValue, retired.pageIndices[i]);
			}
		}
	}
	m_retiredPages.clear();

	m_currentHeap = nullptr;
	m_graphicsCache.Clear();
	m_computeCache.Clear();
}


void DynamicDescriptorHeap::ParseRootSignature(const HeapRootSignature& rootSignature, bool graphicsPipe)
{
	auto& cache = graphicsPipe ? m_graphicsCache : m_computeCache;

	cache.Clear();

	uint32_t numDescriptors = 0;

	const uint32_t numRootParameters = rootSignature.GetNumRootParameters();
	assert(numRootParameters <= 32);

	for (uint32_t rootIndex = 0; rootIndex < numRootParameters; ++rootIndex)
	{
		const auto& rootParameter = rootSignature.GetRootParameter(rootIndex);
		if (rootParameter.parameterType != RootParameterType::Table)
		{
			continue;
		}

		cache.tableBitmap |= (1u << rootIndex);

		TableCache& table = cache.tables[rootIndex];
		table.firstRange = (uint32_t)cache.ranges.size();
		table.numRanges = (uint32_t)rootParameter.table.size();

		uint32_t rangeIndex = 0;
		for (const auto& range : rootParameter.table)
		{
			cache.ranges.push_back(RangeCache{
				.descriptorClass	= GetDescriptorClass(range.descriptorType),
				.registerType		= GetDescriptorRegisterType(range.descriptorType),
				.startRegister		= range.startRegister,
				.numDescriptors		= range.numDescriptors,
				.pushOffset			= rootSignature.GetPushDataEntry(rootIndex, rangeIndex).offset,
				.firstDescriptor	= numDescriptors,
				.numAssigned		= 0
				});

			numDescriptors += range.numDescriptors;
			++rangeIndex;
		}
	}

	cache.descriptors.assign(numDescriptors, nullptr);

	if (cache.tableBitmap != 0)
	{
		const auto& descriptorHeap = rootSignature.GetDescriptorHeap();
		assert(descriptorHeap);
		assert(((IDescriptorHeapVK*)descriptorHeap.get())->GetDescriptorManagement() == DescriptorManagement::Heap);
		cache.heap = (DescriptorHeap*)descriptorHeap.get();
	}
}


void DynamicDescriptorHeap::SetDescriptor(bool graphicsPipe, uint32_t rootIndex, DescriptorRegisterType registerType, uint32_t shaderRegister, const Descriptor* descriptor)
{
	auto& cache = graphicsPipe ? m_graphicsCache : m_computeCache;

	assert_msg((cache.tableBitmap & (1u << rootIndex)) != 0, "Root parameter is not a descriptor table");

	const TableCache& table = cache.tables[rootIndex];
	for (uint32_t i = 0; i < table.numRanges; ++i)
	{
		RangeCache& range = cache.ranges[table.firstRange + i];
		if (range.registerType == registerType && shaderRegister >= range.startRegister && shaderRegister < range.startRegister + range.numDescriptors)
		{
			const uint32_t offset = shaderRegister - range.startRegister;
			cache.descriptors[range.firstDescriptor + offset] = descriptor;
			range.numAssigned = std::max(range.numAssigned, offset + 1);

			cache.validBitmap |= (1u << rootIndex);
			cache.staleBitmap |= (1u << rootIndex);
			return;
		}
	}

	assert_msg(false, "Register not found in descriptor table");
}


void DynamicDescriptorHeap::CommitStagedTables(bool graphicsPipe)
{
	auto& cache = graphicsPipe ? m_graphicsCache : m_computeCache;

	if (cache.validBitmap == 0)
	{
		return;
	}

	// The tables are uploaded into the heap the root signature was created for.  If this context's current
	// pages belong to a different heap, the tables committed so far point into that heap and must be
	// uploaded again.
	if (cache.heap != m_currentHeap)
	{
		RetireCurrentPages();
		m_currentHeap = cache.heap;
		UnbindAllValid();
	}

	// Make sure the heap is bound.  This is a no-op unless the application bound a different heap.
	if (!m_owningContext.IsDescriptorHeapBound(cache.heap))
	{
		m_owningContext.BindDescriptorHeap(cache.heap);
	}

	uint32_t staleParams = cache.staleBitmap;
	cache.staleBitmap = 0;

	unsigned long rootIndex;
	while (_BitScanForward(&rootIndex, staleParams))
	{
		staleParams ^= (1u << rootIndex);

		const TableCache& table = cache.tables[rootIndex];
		for (uint32_t i = 0; i < table.numRanges; ++i)
		{
			const RangeCache& range = cache.ranges[table.firstRange + i];

			// Ranges with no descriptors set keep their current push data value, e.g. from a descriptor set
			if (range.numAssigned == 0)
			{
				continue;
			}

			uint32_t heapIndex = 0;
			std::byte* mem = nullptr;
			if (!Allocate(range.descriptorClass, range.numAssigned, heapIndex, mem))
			{
				continue;
			}

			// Unset descriptors in the range are left as-is, as in DX12
			const size_t descriptorSize = m_descriptorSizes[(uint32_t)range.descriptorClass];
			const Descriptor* const* descriptors = &cache.descriptors[range.firstDescriptor];
			for (uint32_t j = 0; j < range.numAssigned; ++j)
			{
				if (descriptors[j] != nullptr)
				{
					assert(descriptors[j]->GetRawDescriptorSize() <= descriptorSize);
					descriptors[j]->CopyRawDescriptor(mem + j * descriptorSize);
				}
			}

			m_owningContext.SetPushData(range.pushOffset, &heapIndex, sizeof(heapIndex));
		}
	}
}


void DynamicDescriptorHeap::UnbindAllValid()
{
	m_graphicsCache.staleBitmap = m_graphicsCache.validBitmap;
	m_computeCache.staleBitmap = m_computeCache.validBitmap;
}


void DynamicDescriptorHeap::DescriptorCache::Clear()
{
	heap = nullptr;
	tableBitmap = 0;
	validBitmap = 0;
	staleBitmap = 0;
	tables.fill(TableCache{});
	ranges.clear();
	descriptors.clear();
}


bool DynamicDescriptorHeap::Allocate(DescriptorClass descriptorClass, uint32_t count, uint32_t& heapIndex, std::byte*& mem)
{
	assert(m_currentHeap != nullptr);

	const uint32_t pageSize = DescriptorHeap::GetDynamicPageSize(descriptorClass);
	if (count > pageSize)
	{
		LogError(LogVulkan) << format("Dynamic descriptor range of {} descriptors is larger than a dynamic descriptor page ({} descriptors)",
			count, pageSize) << endl;
		return false;
	}

	PageState& pageState = m_currentPages[(uint32_t)descriptorClass];

	if (pageState.page.mem == nullptr || pageState.numUsed + count > pageState.page.numDescriptors)
	{
		if (pageState.page.mem != nullptr)
		{
			RetirePage(descriptorClass, pageState.page.pageIndex);
		}

		pageState.page = m_currentHeap->RequestDynamicPage(descriptorClass);
		pageState.numUsed = 0;

		if (pageState.page.mem == nullptr)
		{
			return false;
		}
	}

	heapIndex = pageState.page.firstIndex + pageState.numUsed;
	mem = pageState.page.mem + pageState.numUsed * m_descriptorSizes[(uint32_t)descriptorClass];
	pageState.numUsed += count;

	return true;
}


void DynamicDescriptorHeap::RetireCurrentPages()
{
	for (uint32_t i = 0; i < 3; ++i)
	{
		PageState& pageState = m_currentPages[i];
		if (pageState.page.mem != nullptr)
	{
			RetirePage((DescriptorClass)i, pageState.page.pageIndex);
		}
		pageState = PageState{};
	}
}


void DynamicDescriptorHeap::RetirePage(DescriptorClass descriptorClass, uint32_t pageIndex)
{
	assert(m_currentHeap != nullptr);

	auto it = std::find_if(m_retiredPages.begin(), m_retiredPages.end(), [this](const RetiredPages& retired) { return retired.heap == m_currentHeap; });
	if (it == m_retiredPages.end())
	{
		it = m_retiredPages.insert(m_retiredPages.end(), RetiredPages{ .heap = m_currentHeap });
	}

	it->pageIndices[(uint32_t)descriptorClass].push_back(pageIndex);
}

} // namespace Luna::VK