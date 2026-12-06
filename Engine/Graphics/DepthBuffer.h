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


struct DepthBufferDesc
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
	float clearDepth{ 1.0f };
	uint8_t clearStencil{ 0 };
	bool createShaderResources{ false };
	bool multiQueueAccess{ false }; // Vulkan only, allow access from different queue families, e.g. graphics and compute.

	DepthBufferDesc& SetName(const std::string& value) { name = value; return *this; }
	constexpr DepthBufferDesc& SetResourceType(ResourceType value) noexcept { resourceType = value; return *this; }
	constexpr DepthBufferDesc& SetWidth(uint64_t value) noexcept { width = value; return *this; }
	constexpr DepthBufferDesc& SetHeight(uint32_t value) noexcept { height = value; return *this; }
	constexpr DepthBufferDesc& SetArraySize(uint32_t value) noexcept { arraySizeOrDepth = value; return *this; }
	constexpr DepthBufferDesc& SetDepth(uint32_t value) noexcept { arraySizeOrDepth = value; return *this; }
	constexpr DepthBufferDesc& SetNumMips(uint32_t value) noexcept { numMips = value; return *this; }
	constexpr DepthBufferDesc& SetNumSamples(uint32_t value) noexcept { numSamples = value; return *this; }
	constexpr DepthBufferDesc& SetFormat(Format value) noexcept { format = value; return *this; }
	constexpr DepthBufferDesc& SetClearDepth(float value) noexcept { clearDepth = value; return *this; }
	constexpr DepthBufferDesc& SetClearStencil(uint8_t value) noexcept { clearStencil = value; return *this; }
	constexpr DepthBufferDesc& SetCreateShaderResources(bool value) noexcept { createShaderResources = value; return *this; }
	constexpr DepthBufferDesc& SetMultiQueueAccess(bool value) noexcept { multiQueueAccess = value; return *this; }
};


class IDepthBuffer : public IPixelBuffer
{
public:
	explicit IDepthBuffer(const DepthBufferDesc& desc)
		: IPixelBuffer{ desc.resourceType, desc.usageState, desc.width, desc.height, desc.arraySizeOrDepth, desc.numMips, desc.numSamples, desc.format }
		, m_clearDepth{ desc.clearDepth }
		, m_clearStencil{ desc.clearStencil }
	{}

	virtual const IDescriptor* GetDsvDescriptor(DepthStencilAspect aspect) const noexcept = 0;
	virtual const IDescriptor* GetSrvDescriptor(bool depthSrv) const noexcept = 0;

	float GetClearDepth() const { return m_clearDepth; }
	uint8_t GetClearStencil() const { return m_clearStencil; }

protected:
	float m_clearDepth{ 0.0f };
	uint8_t m_clearStencil{ 0 };
};

using DepthBufferPtr = std::shared_ptr<IDepthBuffer>;

} // namespace Luna