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

#include "Graphics\GraphicsCommon.h"


namespace Luna
{

// Forward declarations
class IColorBuffer;
class IDepthBuffer;
class IDescriptor;
class IDescriptorHeap;
class IGpuBuffer;
class IRootSignature;
class ISampler;
class ITexture;
class TexturePtr;

using ColorBufferPtr = std::shared_ptr<IColorBuffer>;
using DepthBufferPtr = std::shared_ptr<IDepthBuffer>;
using GpuBufferPtr = std::shared_ptr<IGpuBuffer>;
using RootSignaturePtr = std::shared_ptr<IRootSignature>;
using SamplerPtr = std::shared_ptr<ISampler>;


struct DescriptorHeapDesc
{
	std::string name{};
	DescriptorHeapType type{ DescriptorHeapType::Resource };
	uint32_t numDescriptors{ 0 };

	constexpr DescriptorHeapDesc& SetName(const std::string& value) { name = value; return *this; }
	constexpr DescriptorHeapDesc& SetType(DescriptorHeapType value) noexcept { type = value; return *this; }
	constexpr DescriptorHeapDesc& SetNumDescriptors(uint32_t value) noexcept { numDescriptors = value; return *this; }
};


// A location in a descriptor heap: the heap plus a descriptor index.  This is what a root signature
// table is bound to (see GraphicsContext::SetDescriptorTable), and plays the role of a shader-visible
// D3D12_GPU_DESCRIPTOR_HANDLE.  The table's descriptors are read from consecutive heap indices,
// starting at this one, in the order of the table's ranges.
struct DescriptorHandle
{
	IDescriptorHeap* heap{ nullptr };
	uint32_t index{ ~0u };

	bool IsValid() const noexcept { return heap != nullptr && index != ~0u; }
	explicit operator bool() const noexcept { return IsValid(); }

	DescriptorHandle operator+(uint32_t offset) const noexcept { return DescriptorHandle{ heap, index + offset }; }
};


// Wrapper used to select the stencil plane of a depth buffer when writing SRVs in bulk
struct StencilSrv
{
	StencilSrv(DepthBufferPtr inDepthBuffer) : depthBuffer{ inDepthBuffer } {}
	DepthBufferPtr depthBuffer;
};

// Wrapper for resources that can supply an SRV descriptor
using SrvProvider = std::variant<ColorBufferPtr, DepthBufferPtr, StencilSrv, GpuBufferPtr, TexturePtr>;

// Wrapper for resources that can supplu a UAV descriptor
using UavProvider = std::variant<ColorBufferPtr, GpuBufferPtr>;

// A resource for SetTable.  The kind of view written (SRV, UAV, CBV or sampler) comes from the type of
// the table range the resource lands in.  A DepthBufferPtr gives a depth SRV, a StencilSrv a stencil SRV.
using TableResource = std::variant<ColorBufferPtr, DepthBufferPtr, StencilSrv, GpuBufferPtr, TexturePtr, SamplerPtr>;


// A contiguous, linear, random-access, shader-visible descriptor heap, modeled on DirectXTK12's
// DescriptorHeap.  Descriptors are written by index, and a root signature table is bound to the heap
// location of its first descriptor (GetHandle).
//
//   D3D12:     a shader-visible ID3D12DescriptorHeap.
//   Vulkan:    a VK_EXT_descriptor_heap heap, or a VK_EXT_descriptor_buffer buffer as a fallback.
//
// With the descriptor buffer fallback, the driver decides where each binding lives inside a table, so
// a table with more than one descriptor must be allocated with IDescriptorPile::AllocateTable before it
// is written and bound.  Single-descriptor tables work at any index on every backend.
class IDescriptorHeap : NonCopyable
{
public:
	virtual ~IDescriptorHeap() {}

	virtual DescriptorHeapType GetType() const noexcept = 0;
	virtual uint32_t Count() const noexcept = 0;

	DescriptorHandle GetHandle(uint32_t index) noexcept
	{
		assert(index < Count());
		return DescriptorHandle{ this, index };
	}

	// Shader resource views
	void SetSRV(uint32_t index, const IColorBuffer* colorBuffer);
	void SetSRV(uint32_t index, const IDepthBuffer* depthBuffer, bool depthSrv = true);
	void SetSRV(uint32_t index, const IGpuBuffer* gpuBuffer);
	void SetSRV(uint32_t index, const ITexture* texture);
	void SetSRV(uint32_t index, const ColorBufferPtr& colorBuffer) { SetSRV(index, colorBuffer.get()); }
	void SetSRV(uint32_t index, const DepthBufferPtr& depthBuffer, bool depthSrv = true) { SetSRV(index, depthBuffer.get(), depthSrv); }
	void SetSRV(uint32_t index, const GpuBufferPtr& gpuBuffer) { SetSRV(index, gpuBuffer.get()); }
	void SetSRV(uint32_t index, const TexturePtr& texture);

	// Unordered access views
	void SetUAV(uint32_t index, const IColorBuffer* colorBuffer, uint32_t uavIndex = 0);
	void SetUAV(uint32_t index, const IGpuBuffer* gpuBuffer);
	void SetUAV(uint32_t index, const ColorBufferPtr& colorBuffer, uint32_t uavIndex = 0) { SetUAV(index, colorBuffer.get(), uavIndex); }
	void SetUAV(uint32_t index, const GpuBufferPtr& gpuBuffer) { SetUAV(index, gpuBuffer.get()); }

	// Constant buffer views
	void SetCBV(uint32_t index, const IGpuBuffer* gpuBuffer);
	void SetCBV(uint32_t index, const GpuBufferPtr& gpuBuffer) { SetCBV(index, gpuBuffer.get()); }

	// Samplers (sampler heaps only)
	void SetSampler(uint32_t index, const ISampler* sampler);
	void SetSampler(uint32_t index, const SamplerPtr& sampler) { SetSampler(index, sampler.get()); }

	// Bulk writes to consecutive indices, starting at startIndex
	void SetSRVs(uint32_t startIndex, std::initializer_list<SrvProvider> srvs);
	void SetSRVs(uint32_t startIndex, std::span<const TexturePtr> textures);
	void SetSRVs(uint32_t startIndex, std::span<const GpuBufferPtr> gpuBuffers);
	void SetUAVs(uint32_t startIndex, std::initializer_list<UavProvider> uavs);
	void SetCBVs(uint32_t startIndex, std::initializer_list<GpuBufferPtr> gpuBuffers);
	void SetSamplers(uint32_t startIndex, std::initializer_list<SamplerPtr> samplers);

	// Writes the descriptors of a root signature table, starting at startIndex.  The resources are taken in
	// the order of the table's descriptors (range by range), and each one is written as the view its
	// range calls for.  There may be fewer resources than descriptors; the rest are left untouched.
	void SetTable(uint32_t startIndex, const IRootSignature* rootSignature, uint32_t rootIndex, std::initializer_list<TableResource> resources);
	void SetTable(uint32_t startIndex, const RootSignaturePtr& rootSignature, uint32_t rootIndex, std::initializer_list<TableResource> resources)
	{
		SetTable(startIndex, rootSignature.get(), rootIndex, resources);
	}

protected:
	// Copies a resource's (non-shader-visible) descriptor into the heap at index
	virtual void WriteDescriptor(uint32_t index, const IDescriptor* descriptor) = 0;
};

using DescriptorHeapPtr = std::shared_ptr<IDescriptorHeap>;


// A descriptor heap with a simple linear allocator, modeled on DirectXTK12's DescriptorPile.  The pile
// is statically sized, never frees, and asserts if it fills up.  The first 'reserve' descriptors are
// left out of the allocator, for fixed (e.g. enum) indices.  Allocation is thread-safe.
class IDescriptorPile : public IDescriptorHeap
{
public:
	static constexpr uint32_t InvalidIndex{ ~0u };

	// Allocates one descriptor and returns its index
	uint32_t Allocate();

	// Allocates numDescriptors consecutive descriptors, returning [start, end)
	void AllocateRange(uint32_t numDescriptors, uint32_t& start, uint32_t& end);

	// Allocates the descriptors for a table of a root signature and returns the index of the first one.
	// Index start + i is the table's i-th descriptor, counting through the table's ranges in order.  If
	// the table's last range is a variable-sized (bindless) array, numVariableDescriptors sets its size.
	//
	// Use this for any table that holds more than one descriptor: with the Vulkan descriptor buffer
	// fallback it lays the descriptors out the way the table's descriptor set layout requires, so the
	// table can be bound in place.  On the other backends it's the same as AllocateRange.
	uint32_t AllocateTable(const IRootSignature* rootSignature, uint32_t rootIndex, uint32_t numVariableDescriptors = 0);
	uint32_t AllocateTable(const RootSignaturePtr& rootSignature, uint32_t rootIndex, uint32_t numVariableDescriptors = 0)
	{
		return AllocateTable(rootSignature.get(), rootIndex, numVariableDescriptors);
	}

	// Allocates a table (as above) and writes its descriptors with SetTable
	uint32_t AllocateTable(const IRootSignature* rootSignature, uint32_t rootIndex, std::initializer_list<TableResource> resources)
	{
		const uint32_t start = AllocateTable(rootSignature, rootIndex);
		SetTable(start, rootSignature, rootIndex, resources);
		return start;
	}
	uint32_t AllocateTable(const RootSignaturePtr& rootSignature, uint32_t rootIndex, std::initializer_list<TableResource> resources)
	{
		return AllocateTable(rootSignature.get(), rootIndex, resources);
	}

	uint32_t GetNumAllocated() const noexcept { return m_top; }

protected:
	void SetReserve(uint32_t reserve);

	// Number of heap indices a table occupies (at least numDescriptors).  The default is numDescriptors,
	// i.e. one index per descriptor.
	virtual uint32_t GetTableFootprint(const IRootSignature* rootSignature, uint32_t rootIndex, uint32_t numDescriptors) const
	{
		return numDescriptors;
	}

	// Called once the table's indices are allocated, so a backend can record the table's layout
	virtual void OnTableAllocated(uint32_t start, uint32_t numDescriptors, uint32_t footprint, const IRootSignature* rootSignature, uint32_t rootIndex)
	{}

private:
	uint32_t AllocateIndices(uint32_t count);

private:
	std::mutex m_mutex;
	uint32_t m_top{ 0 };
};

using DescriptorPilePtr = std::shared_ptr<IDescriptorPile>;

} // namespace Luna