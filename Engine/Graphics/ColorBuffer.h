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
#include "Graphics\PixelBuffer.h"


namespace Luna
{

// Forward declarations
class IDescriptor;


struct ColorBufferDesc
{
	std::string name;
	ResourceType resourceType{ ResourceType::Texture2D };
	ResourceState usageState{ ResourceState::Undefined };
	uint64_t width{ 0 };
	uint32_t height{ 0 };
	uint32_t arraySizeOrDepth{ 1 };
	uint32_t numMips{ 1 };
	uint32_t numSamples{ 1 };
	Format format{ Format::Unknown };
	uint32_t numFragments{ 1 };
	Color clearColor{ DirectX::Colors::Black };
	bool multiQueueAccess{ false }; // Vulkan only, allow access from different queue families, e.g. graphics and compute.

	ColorBufferDesc& SetName(const std::string& value) { name = value; return *this; }
	constexpr ColorBufferDesc& SetResourceType(ResourceType value) noexcept { resourceType = value; return *this; }
	constexpr ColorBufferDesc& SetWidth(uint64_t value) noexcept { width = value; return *this; }
	constexpr ColorBufferDesc& SetHeight(uint32_t value) noexcept { height = value; return *this; }
	constexpr ColorBufferDesc& SetArraySize(uint32_t value) noexcept { arraySizeOrDepth = value; return *this; }
	constexpr ColorBufferDesc& SetDepth(uint32_t value) noexcept { arraySizeOrDepth = value; return *this; }
	constexpr ColorBufferDesc& SetNumMips(uint32_t value) noexcept { numMips = value; return *this; }
	constexpr ColorBufferDesc& SetNumSamples(uint32_t value) noexcept { numSamples = value; return *this; }
	constexpr ColorBufferDesc& SetFormat(Format value) noexcept { format = value; return *this; }
	constexpr ColorBufferDesc& SetNumFragments(uint32_t value) noexcept { numFragments = value; return *this; }
	ColorBufferDesc& SetClearColor(Color value) noexcept { clearColor = value; return *this; }
	constexpr ColorBufferDesc& SetMultiQueueAccess(bool value) noexcept { multiQueueAccess = value; return *this; }
};


class IColorBuffer : public IPixelBuffer
{
public:
	explicit IColorBuffer(const ColorBufferDesc& desc)
		: IPixelBuffer{ desc.resourceType, desc.usageState, desc.width, desc.height, desc.arraySizeOrDepth, desc.numMips, desc.numSamples, desc.format }
		, m_clearColor{ desc.clearColor }
	{}

	Color GetClearColor() const noexcept { return m_clearColor; }

	virtual const IDescriptor* GetSrvDescriptor() const noexcept = 0;
	virtual const IDescriptor* GetRtvDescriptor() const noexcept = 0;
	virtual const IDescriptor* GetUavDescriptor(uint32_t index = 0) const noexcept = 0;

protected:
	Color m_clearColor{ DirectX::Colors::Black };
};

using ColorBufferPtr = std::shared_ptr<IColorBuffer>;

} // namespace Luna