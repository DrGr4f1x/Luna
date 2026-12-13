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

#include "Graphics\Vulkan\VulkanCommon.h"


namespace Luna::VK
{

// Forward declarations
class BufferRootSignature;
class Device;


// Common state of the two Vulkan descriptor heap implementations: a host-visible, persistently mapped
// buffer holding Count() descriptors at a fixed stride.  Descriptor i lives at byte offset i * stride,
// except inside tables allocated with AllocateTable on a DescriptorBuffer (see below).
class DescriptorHeapBase : public IDescriptorPile
{
	friend class Device;

public:
	~DescriptorHeapBase() override;

	DescriptorHeapType GetType() const noexcept override { return m_type; }
	uint32_t Count() const noexcept override { return m_numDescriptors; }

	virtual DescriptorManagement GetDescriptorManagement() const noexcept = 0;

	VkBuffer GetBuffer() const noexcept;
	size_t GetStride() const noexcept { return m_stride; }
	VkDeviceSize GetOffset(uint32_t index) const noexcept { return (VkDeviceSize)index * m_stride; }

protected:
	void CopyRawDescriptor(size_t byteOffset, const IDescriptor* descriptor);

protected:
	Device* m_device{ nullptr };
	wil::com_ptr<CVkBuffer> m_buffer;
	std::byte* m_mappedMemory{ nullptr };
	size_t m_sizeInBytes{ 0 };				// Usable size, excluding any reserved range
	DescriptorHeapType m_type{ DescriptorHeapType::Resource };
	uint32_t m_numDescriptors{ 0 };
	size_t m_stride{ 0 };
};


// VK_EXT_descriptor_heap.  Root signature tables are mapped to the heap with
// VK_DESCRIPTOR_MAPPING_SOURCE_HEAP_WITH_PUSH_INDEX_EXT: the table's first heap index goes in push data,
// and each range is found at a constant offset from it.  So, like D3D12, a table is just a heap index.
class DescriptorHeap final : public DescriptorHeapBase
{
	friend class Device;

public:
	DescriptorManagement GetDescriptorManagement() const noexcept override { return DescriptorManagement::Heap; }

	const VkBindHeapInfoEXT& GetBindInfo() const noexcept { return m_bindInfo; }

protected:
	void WriteDescriptor(uint32_t index, const IDescriptor* descriptor) override;

private:
	VkBindHeapInfoEXT m_bindInfo{ VK_STRUCTURE_TYPE_BIND_HEAP_INFO_EXT };
};


// VK_EXT_descriptor_buffer fallback.  A table is bound with vkCmdSetDescriptorBufferOffsetsEXT at the
// byte offset of its first heap index, and the driver decides where each binding sits from there
// (vkGetDescriptorSetLayoutBindingOffsetEXT).  AllocateTable records the table's layout, reserves enough
// heap indices to cover it, and from then on writes to the table's indices land where the layout wants
// them.  Indices outside a recorded table use the uniform stride, which is correct for single-descriptor
// tables.
class DescriptorBuffer final : public DescriptorHeapBase
{
	friend class Device;

public:
	DescriptorManagement GetDescriptorManagement() const noexcept override { return DescriptorManagement::Buffer; }

	// Checks (in debug builds) that the table starting at index can be bound to the root parameter
	bool ValidateTable(uint32_t index, const BufferRootSignature* rootSignature, uint32_t rootIndex) const;

protected:
	void WriteDescriptor(uint32_t index, const IDescriptor* descriptor) override;

	uint32_t GetTableFootprint(const IRootSignature* rootSignature, uint32_t rootIndex, uint32_t numDescriptors) const override;
	void OnTableAllocated(uint32_t start, uint32_t numDescriptors, uint32_t footprint, const IRootSignature* rootSignature, uint32_t rootIndex) override;

private:
	// A run of consecutive table slots that share a binding.  Non-array ranges get one run per descriptor
	// (each descriptor is its own binding); array ranges get one run.
	struct BindingRun
	{
		uint32_t firstSlot{ 0 };
		uint32_t numSlots{ 0 };
		VkDeviceSize bindingOffset{ 0 };
	};

	struct TableLayout
	{
		uint32_t start{ 0 };
		uint32_t numDescriptors{ 0 };
		uint32_t footprint{ 0 };
		size_t layoutHash{ 0 };
		std::vector<BindingRun> runs;
	};

	std::vector<BindingRun> ComputeBindingRuns(const BufferRootSignature* rootSignature, uint32_t rootIndex, uint32_t numDescriptors) const;
	const TableLayout* FindTable(uint32_t index) const;

private:
	// Sorted by start (the pile allocates upwards)
	mutable std::shared_mutex m_tableMutex;
	std::vector<TableLayout> m_tables;
};

} // namespace Luna::VK