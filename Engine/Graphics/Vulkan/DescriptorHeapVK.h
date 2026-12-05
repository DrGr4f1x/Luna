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

#include "Graphics\Vulkan\DescriptorAllocationVK.h"
#include "Graphics\Vulkan\VulkanCommon.h"


namespace Luna::VK
{

// Forward declarations
class Device;


class IDescriptorHeapVK : public IDescriptorHeap
{
public:
	virtual DescriptorAllocation AllocateDescriptorMemory(DescriptorHeapType heapType, VkDescriptorSetLayout vkDescriptorSetLayout) = 0;

	virtual DescriptorAllocation AllocateDescriptors(DescriptorClass descriptorClass, uint32_t numDescriptors) = 0;

	virtual DescriptorManagement GetDescriptorManagement() const = 0;

	virtual VkBuffer GetBuffer(DescriptorHeapType heapType) const = 0;

	virtual VkBindHeapInfoEXT GetBindInfo(DescriptorHeapType heapType) const = 0;

	virtual uint32_t GetNumImageDescriptors() const = 0;
	virtual uint32_t GetNumBufferDescriptors() const = 0;
	virtual uint32_t GetNumSamplerDescriptors() const = 0;
	virtual uint32_t GetNumResourceDescriptors() const = 0;

	// Byte offset of the buffer descriptor region in the resource heap (descriptor heap only)
	virtual uint32_t GetBufferDescriptorOffset() const = 0;
};


// A page of descriptors in the dynamic region of a DescriptorHeap, handed out to command contexts
// for dynamic descriptors (CommandContext::SetSRV, etc.).  See DynamicDescriptorHeap.
struct DynamicDescriptorPage
{
	uint32_t pageIndex{ ~0u };
	uint32_t firstIndex{ 0 };	// Heap index of the page's first descriptor, i.e. the value written to push data
	uint32_t numDescriptors{ 0 };
	std::byte* mem{ nullptr };	// Mapped memory of the page's first descriptor
};


class DescriptorHeap : public IDescriptorHeapVK
{
	friend class Device;

public:
	// Dynamic descriptor region, appended to each class of descriptors in the heap.  Each command
	// context grabs one page per descriptor class at a time and sub-allocates descriptor tables from it.
	static constexpr uint32_t DynamicImagePageSize{ 256 };
	static constexpr uint32_t DynamicBufferPageSize{ 256 };
	static constexpr uint32_t DynamicSamplerPageSize{ 64 };
	static constexpr uint32_t NumDynamicImagePages{ 32 };
	static constexpr uint32_t NumDynamicBufferPages{ 32 };
	static constexpr uint32_t NumDynamicSamplerPages{ 16 };

	static constexpr uint32_t GetDynamicPageSize(DescriptorClass descriptorClass) noexcept
	{
		switch (descriptorClass)
		{
		case DescriptorClass::Image:	return DynamicImagePageSize;
		case DescriptorClass::Buffer:	return DynamicBufferPageSize;
		default:						return DynamicSamplerPageSize;
		}
	}

	~DescriptorHeap() override;

	DescriptorAllocation AllocateDescriptorMemory(DescriptorHeapType heapType, VkDescriptorSetLayout vkDescriptorSetLayout) override;

	DescriptorAllocation AllocateDescriptors(DescriptorClass descriptorClass, uint32_t numDescriptors) override;

	DescriptorManagement GetDescriptorManagement() const override { return DescriptorManagement::Heap; }

	VkBuffer GetBuffer(DescriptorHeapType heapType) const override;

	VkBindHeapInfoEXT GetBindInfo(DescriptorHeapType heapType) const override;

	uint32_t GetNumImageDescriptors() const override { return m_numImageDescriptors; }
	uint32_t GetNumBufferDescriptors() const override { return m_numBufferDescriptors; }
	uint32_t GetNumSamplerDescriptors() const override { return m_numSamplerDescriptors; }
	uint32_t GetNumResourceDescriptors() const override { return m_numImageDescriptors + m_numBufferDescriptors; }

	uint32_t GetBufferDescriptorOffset() const override { return m_bufferDescriptorOffset; }

	// Dynamic descriptor pages.  Pages are recycled once the GPU is done with them (fenceValue).
	DynamicDescriptorPage RequestDynamicPage(DescriptorClass descriptorClass);
	void DiscardDynamicPages(DescriptorClass descriptorClass, uint64_t fenceValue, const std::vector<uint32_t>& pageIndices);

private:
	Device* m_device{ nullptr };

	struct HeapState
	{
		wil::com_ptr<CVkBuffer> descriptorHeap;
		VkBindHeapInfoEXT bindInfo{};
		std::byte* bufferHead{ nullptr };
	};

	HeapState m_resourceState{};
	HeapState m_samplerState{};

	// Initial capacity
	uint32_t m_numImageDescriptors{ 0 };
	uint32_t m_numBufferDescriptors{ 0 };
	uint32_t m_numSamplerDescriptors{ 0 };

	// Current allocation
	uint32_t m_numAllocatedImageDescriptors{ 0 };
	uint32_t m_numAllocatedBufferDescriptors{ 0 };
	uint32_t m_numAllocatedSamplerDescriptors{ 0 };

	// Offset to each sub-buffer
	uint32_t m_imageDescriptorOffset{ 0 };
	uint32_t m_bufferDescriptorOffset{ 0 };
	uint32_t m_samplerDescriptorOffset{ 0 };

	// Dynamic descriptor page pools, indexed by DescriptorClass
	struct DynamicPagePool
	{
		uint32_t firstIndex{ 0 };		// Heap index of the first dynamic descriptor of this class
		uint32_t pageSize{ 0 };			// Descriptors per page
		uint32_t numPages{ 0 };
		size_t descriptorSize{ 0 };
		std::byte* mem{ nullptr };		// Mapped memory of the first dynamic descriptor of this class
		std::queue<uint32_t> availablePages;
		std::queue<std::pair<uint64_t, uint32_t>> retiredPages;
	};
	std::mutex m_dynamicPageMutex;
	std::array<DynamicPagePool, 3> m_dynamicPagePools;

private:
	size_t GetImageDescriptorSize() const;
	size_t GetBufferDescriptorSize() const;
	size_t GetSamplerDescriptorSize() const;

	void InitDynamicPagePool(DescriptorClass descriptorClass, uint32_t firstIndex, uint32_t pageSize, uint32_t numPages, size_t descriptorSize, std::byte* mem);
};


class DescriptorBuffer : public IDescriptorHeapVK
{
	friend class Device;

public:
	~DescriptorBuffer() override;

	DescriptorAllocation AllocateDescriptorMemory(DescriptorHeapType heapType, VkDescriptorSetLayout vkDescriptorSetLayout) override;

	DescriptorAllocation AllocateDescriptors(DescriptorClass descriptorClass, uint32_t numDescriptors) override;

	DescriptorManagement GetDescriptorManagement() const override { return DescriptorManagement::Buffer; }

	VkBuffer GetBuffer(DescriptorHeapType heapType) const override;

	VkBindHeapInfoEXT GetBindInfo(DescriptorHeapType heapType) const override { assert(false);  return VkBindHeapInfoEXT{}; }

	uint32_t GetNumImageDescriptors() const { assert(false);  return 0; }
	uint32_t GetNumBufferDescriptors() const { assert(false);  return 0; }
	uint32_t GetNumSamplerDescriptors() const { return m_numSamplerDescriptors; }
	uint32_t GetNumResourceDescriptors() const { return m_numResourceDescriptors; }

	uint32_t GetBufferDescriptorOffset() const override { assert(false); return 0; }

private:
	Device* m_device{ nullptr };

	struct BufferState
	{
		size_t alignment{ 0 };
		size_t bufferSize{ 0 };
		size_t freeSpace{ 0 };
		std::byte* bufferHead{ nullptr };
		std::byte* initialHead{ nullptr };
		wil::com_ptr<CVkBuffer> descriptorBuffer;
	};

	uint32_t m_numResourceDescriptors{ 0 };
	uint32_t m_numSamplerDescriptors{ 0 };

	BufferState m_resourceBuffer{};
	BufferState m_samplerBuffer{};
};

} // namespace Luna::VK