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

#include "DescriptorHeapVK.h"

#include "DescriptorSetLayoutVK.h"
#include "DescriptorVK.h"
#include "DeviceVK.h"
#include "RootSignatureVK.h"
#include "VulkanUtil.h"

using namespace std;


namespace Luna::VK
{

DescriptorHeapBase::~DescriptorHeapBase()
{
	if (m_buffer && m_mappedMemory != nullptr)
	{
		vmaUnmapMemory(m_buffer->GetAllocator(), m_buffer->GetAllocation());
		m_mappedMemory = nullptr;
	}
}


VkBuffer DescriptorHeapBase::GetBuffer() const noexcept
{
	return m_buffer->Get();
}


void DescriptorHeapBase::CopyRawDescriptor(size_t byteOffset, const IDescriptor* descriptor)
{
	assert(descriptor != nullptr);

	const Descriptor* descriptorVK = (const Descriptor*)descriptor;
	const size_t rawSize = descriptorVK->GetRawDescriptorSize();
	assert_msg(rawSize > 0, "Descriptor has not been created");
	assert(byteOffset + rawSize <= m_sizeInBytes);

	descriptorVK->CopyRawDescriptor(m_mappedMemory + byteOffset);
}


void DescriptorHeap::WriteDescriptor(uint32_t index, const IDescriptor* descriptor)
{
	assert(index < m_numDescriptors);
	assert(((const Descriptor*)descriptor)->GetRawDescriptorSize() <= m_stride);

	CopyRawDescriptor(GetOffset(index), descriptor);
}


bool DescriptorBuffer::ValidateTable(uint32_t index, const BufferRootSignature* rootSignature, uint32_t rootIndex) const
{
	const DescriptorSetLayout* layout = rootSignature->GetDescriptorSetLayout(rootIndex);
	assert(layout != nullptr);

	shared_lock lock(m_tableMutex);

	if (const TableLayout* table = FindTable(index))
	{
		if (table->start != index)
		{
			LogError(LogVulkan) << "SetDescriptorTable: heap index " << index << " is inside a table that starts at " << table->start << endl;
			return false;
		}

		if (table->layoutHash != layout->GetHashCode())
		{
			LogError(LogVulkan) << "SetDescriptorTable: the table at heap index " << index << " was allocated for a different table layout than root parameter " << rootIndex << endl;
			return false;
		}

		return true;
	}

	// Not a recorded table, so its descriptors are at the uniform stride.  That only matches the set layout
	// for a table holding a single descriptor at binding offset 0.
	const RootParameter& rootParameter = rootSignature->GetRootParameter(rootIndex);
	if (rootParameter.GetNumDescriptors() != 1)
	{
		LogError(LogVulkan) << "SetDescriptorTable: root parameter " << rootIndex << " holds " << rootParameter.GetNumDescriptors()
			<< " descriptors, so its table must be allocated with IDescriptorPile::AllocateTable on the descriptor buffer path" << endl;
		return false;
	}

	const auto& range = rootParameter.table[0];
	const uint32_t binding = range.startRegister + GetRegisterShift(range.descriptorType);
	if (layout->GetBindingOffset(binding) != 0)
	{
		LogError(LogVulkan) << "SetDescriptorTable: root parameter " << rootIndex << " has a nonzero binding offset, so its table must be allocated with IDescriptorPile::AllocateTable" << endl;
		return false;
	}

	return true;
}


void DescriptorBuffer::WriteDescriptor(uint32_t index, const IDescriptor* descriptor)
{
	assert(index < m_numDescriptors);

	size_t byteOffset = GetOffset(index);

	{
		shared_lock lock(m_tableMutex);

		if (const TableLayout* table = FindTable(index))
		{
			const uint32_t slot = index - table->start;
			assert_msg(slot < table->numDescriptors, "Heap index %u is in the padding of the table at %u, not one of its descriptors", index, table->start);

			const auto run = find_if(table->runs.begin(), table->runs.end(),
				[slot](const BindingRun& r) { return slot >= r.firstSlot && slot < r.firstSlot + r.numSlots; });
			assert(run != table->runs.end());

			const size_t rawSize = ((const Descriptor*)descriptor)->GetRawDescriptorSize();
			byteOffset = GetOffset(table->start) + run->bindingOffset + (size_t)(slot - run->firstSlot) * rawSize;
		}
		else
		{
			assert(((const Descriptor*)descriptor)->GetRawDescriptorSize() <= m_stride);
		}
	}

	CopyRawDescriptor(byteOffset, descriptor);
}


uint32_t DescriptorBuffer::GetTableFootprint(const IRootSignature* rootSignature, uint32_t rootIndex, uint32_t numDescriptors) const
{
	const auto* bufferRootSignature = (const BufferRootSignature*)rootSignature;
	const DescriptorSetLayout* layout = bufferRootSignature->GetDescriptorSetLayout(rootIndex);
	assert(layout != nullptr);

	size_t sizeInBytes = layout->GetDescriptorSetSize();

	// A variable-sized array shorter than its declared maximum only needs room for the descriptors in use.
	// Size it by the largest descriptor, since the type size isn't known here.
	const RootParameter& rootParameter = rootSignature->GetRootParameter(rootIndex);
	if (numDescriptors != rootParameter.GetNumDescriptors())
	{
		const auto runs = ComputeBindingRuns(bufferRootSignature, rootIndex, numDescriptors);
		const auto& lastRun = runs.back();
		sizeInBytes = (size_t)lastRun.bindingOffset + (size_t)lastRun.numSlots * m_device->GetDeviceCaps().descriptorBuffer.descriptorSize.largest;
	}

	const uint32_t footprint = (uint32_t)Math::DivideByMultiple(sizeInBytes, m_stride);
	return std::max(footprint, numDescriptors);
}


void DescriptorBuffer::OnTableAllocated(uint32_t start, uint32_t numDescriptors, uint32_t footprint, const IRootSignature* rootSignature, uint32_t rootIndex)
{
	const auto* bufferRootSignature = (const BufferRootSignature*)rootSignature;

	TableLayout table{
		.start = start,
		.numDescriptors = numDescriptors,
		.footprint = footprint,
		.layoutHash = bufferRootSignature->GetDescriptorSetLayout(rootIndex)->GetHashCode(),
		.runs = ComputeBindingRuns(bufferRootSignature, rootIndex, numDescriptors)
	};

	unique_lock lock(m_tableMutex);

	// Allocation is serialized by the pile, but OnTableAllocated isn't, so keep the list sorted
	auto it = upper_bound(m_tables.begin(), m_tables.end(), start, [](uint32_t s, const TableLayout& t) { return s < t.start; });
	m_tables.insert(it, std::move(table));
}


vector<DescriptorBuffer::BindingRun> DescriptorBuffer::ComputeBindingRuns(const BufferRootSignature* rootSignature, uint32_t rootIndex, uint32_t numDescriptors) const
{
	const RootParameter& rootParameter = rootSignature->GetRootParameter(rootIndex);
	const DescriptorSetLayout* layout = rootSignature->GetDescriptorSetLayout(rootIndex);

	vector<BindingRun> runs;

	uint32_t slot = 0;
	for (const auto& range : rootParameter.table)
	{
		if (slot >= numDescriptors)
		{
			break;
		}

		// Only the last range can be shortened (variable-sized array)
		const uint32_t rangeCount = std::min(range.numDescriptors, numDescriptors - slot);
		const uint32_t baseBinding = range.startRegister + GetRegisterShift(range.descriptorType);
		const bool isArray = HasAnyFlag(range.flags, DescriptorRangeFlags::Array | DescriptorRangeFlags::VariableSizedArray);

		if (isArray)
		{
			runs.push_back(BindingRun{ .firstSlot = slot, .numSlots = rangeCount, .bindingOffset = layout->GetBindingOffset(baseBinding) });
		}
		else
		{
			// Each descriptor of a non-array range is its own binding (see Device::CreateDescriptorSetLayout)
			for (uint32_t i = 0; i < rangeCount; ++i)
			{
				runs.push_back(BindingRun{ .firstSlot = slot + i, .numSlots = 1, .bindingOffset = layout->GetBindingOffset(baseBinding + i) });
			}
		}

		slot += rangeCount;
	}

	return runs;
}


const DescriptorBuffer::TableLayout* DescriptorBuffer::FindTable(uint32_t index) const
{
	// Last table that starts at or before index
	auto it = upper_bound(m_tables.begin(), m_tables.end(), index, [](uint32_t i, const TableLayout& t) { return i < t.start; });
	if (it == m_tables.begin())
	{
		return nullptr;
	}

	--it;
	return (index < it->start + it->footprint) ? &(*it) : nullptr;
}

} // namespace Luna::VK