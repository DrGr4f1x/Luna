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
#include "Graphics\DescriptorSet.h"
#include "Graphics\Sampler.h"

namespace Luna
{

// Forward declarations
class IDescriptorHeap;
class IDescriptorSet;
class IResourceSet;

using DescriptorHeapPtr = std::shared_ptr<IDescriptorHeap>;

inline const uint32_t APPEND_REGISTER{ ~0u };

struct DescriptorRange
{
	DescriptorType descriptorType{ DescriptorType::None };
	uint32_t startRegister{ 0 };
	uint32_t numDescriptors{ 1 };
	uint32_t registerSpace{ 0 };
	DescriptorRangeFlags flags{ DescriptorRangeFlags::None };

	bool ContainsRegister(uint32_t registerIndex) const noexcept
	{
		return (registerIndex >= startRegister) && (registerIndex < (startRegister + numDescriptors));
	}

	constexpr DescriptorRange& SetDescriptorType(DescriptorType value) noexcept { descriptorType = value; return *this; }
	constexpr DescriptorRange& SetStartRegister(uint32_t value) noexcept { startRegister = value; return *this; }
	constexpr DescriptorRange& SetNumDescriptors(uint32_t value) noexcept { numDescriptors = value; return *this; }
	constexpr DescriptorRange& SetRegisterSpace(uint32_t value) noexcept { registerSpace = value; return *this; }
	constexpr DescriptorRange& SetFlags(DescriptorRangeFlags value) noexcept { flags = value; return *this; }
};


class RangeBuilder
{
public:
	explicit RangeBuilder(DescriptorType type) : m_type{ type } 
	{}

	RangeBuilder(DescriptorType type, DescriptorRangeFlags flags)
		: m_type{ type }
		, m_flags{ flags }
	{}

	operator DescriptorRange()
	{
		return DescriptorRange{
			.descriptorType		= m_type,
			.startRegister		= APPEND_REGISTER,
			.numDescriptors		= 1,
			.registerSpace		= 0,
			.flags				= m_flags
		};
	}

	DescriptorRange operator()(uint32_t startRegister, uint32_t numDescriptors = 1, uint32_t registerSpace = 0, DescriptorRangeFlags flags = DescriptorRangeFlags::None)
	{
		return DescriptorRange{
			.descriptorType		= m_type,
			.startRegister		= startRegister,
			.numDescriptors		= numDescriptors,
			.registerSpace		= registerSpace,
			.flags				= m_flags
		};
	}

private:
	const DescriptorType m_type;
	const DescriptorRangeFlags m_flags{ DescriptorRangeFlags::None };
};


inline RangeBuilder ConstantBuffer{ DescriptorType::ConstantBuffer };
inline RangeBuilder TextureSRV{ DescriptorType::TextureSRV };
inline RangeBuilder TextureUAV{ DescriptorType::TextureUAV };
inline RangeBuilder TypedBufferSRV{ DescriptorType::TypedBufferSRV };
inline RangeBuilder TypedBufferUAV{ DescriptorType::TypedBufferUAV };
inline RangeBuilder StructuredBufferSRV{ DescriptorType::StructuredBufferSRV };
inline RangeBuilder StructuredBufferUAV{ DescriptorType::StructuredBufferUAV };
inline RangeBuilder RawBufferSRV{ DescriptorType::RawBufferSRV };
inline RangeBuilder RawBufferUAV{ DescriptorType::RawBufferUAV };
inline RangeBuilder Sampler{ DescriptorType::Sampler };
inline RangeBuilder RayTracingAccelStruct{ DescriptorType::RayTracingAccelStruct };
inline RangeBuilder SamplerFeedbackTextureUAV{ DescriptorType::SamplerFeedbackTextureUAV };

inline DescriptorRangeFlags BindlessFlags{ DescriptorRangeFlags::AllowUpdateAfterSet | DescriptorRangeFlags::PartiallyBound | DescriptorRangeFlags::VariableSizedArray };
inline RangeBuilder BindlessConstantBuffer{ DescriptorType::ConstantBuffer, BindlessFlags };
inline RangeBuilder BindlessTextureSRV{ DescriptorType::TextureSRV, BindlessFlags };
inline RangeBuilder BindlessTextureUAV{ DescriptorType::TextureUAV, BindlessFlags };
inline RangeBuilder BindlessTypedBufferSRV{ DescriptorType::TypedBufferSRV, BindlessFlags };
inline RangeBuilder BindlessTypedBufferUAV{ DescriptorType::TypedBufferUAV, BindlessFlags };
inline RangeBuilder BindlessStructuredBufferSRV{ DescriptorType::StructuredBufferSRV, BindlessFlags };
inline RangeBuilder BindlessStructuredBufferUAV{ DescriptorType::StructuredBufferUAV, BindlessFlags };
inline RangeBuilder BindlessRawBufferSRV{ DescriptorType::RawBufferSRV, BindlessFlags };
inline RangeBuilder BindlessRawBufferUAV{ DescriptorType::RawBufferUAV, BindlessFlags };
inline RangeBuilder BindlessSampler{ DescriptorType::Sampler, BindlessFlags };


struct DescriptorInfo
{
	DescriptorType type{ DescriptorType::None };
	uint32_t registerIndex{ ~0u };
	uint32_t rangeIndex{ ~0u };

	operator bool() const
	{
		return type != DescriptorType::None && registerIndex != ~0u && rangeIndex != ~0u;
	}
};


struct RootParameter
{
	Luna::ShaderStage shaderVisibility{ ShaderStage::All };
	RootParameterType parameterType{ RootParameterType::Unknown };
	uint32_t startRegister{ 0 };
	uint32_t registerSpace{ 0 };
	uint32_t num32BitConstants{ 0 };
	bool isAccelerationStructure{ false };
	std::vector<DescriptorRange> table;

	constexpr RootParameter& SetShaderVisibility(Luna::ShaderStage value) noexcept { shaderVisibility = value; return *this; }
	constexpr RootParameter& SetParameterType(RootParameterType value) noexcept { parameterType = value; return *this; }
	constexpr RootParameter& SetStartRegister(uint32_t value) noexcept { startRegister = value; return *this; }
	constexpr RootParameter& SetRegisterSpace(uint32_t value) noexcept { registerSpace = value; return *this; }
	constexpr RootParameter& SetNum32BitConstants(uint32_t value) noexcept { num32BitConstants = value; return *this; }
	constexpr RootParameter& SetIsAccelerationStructure(bool value) noexcept { isAccelerationStructure = value; return *this; }
	RootParameter& SetTable(const std::vector<DescriptorRange>& value) { table = value; return *this; }

	bool Validate() const
	{
		if (parameterType == RootParameterType::Table)
		{
			// Verify that the table does not contain a mix of sampler and non-sampler ranges
			if (!table.empty())
			{
				bool isSamplerTable = table[0].descriptorType == DescriptorType::Sampler;
				for (uint32_t i = 1; i < (uint32_t)table.size(); ++i)
				{
					if (isSamplerTable && table[i].descriptorType != DescriptorType::Sampler)
					{
						LogError(LogGraphics) << "RootSignature table " << i << " contains both sampler and non-sampler descriptors, which is not allowed." << std::endl;
						return false;
					}

					if (!isSamplerTable && table[i].descriptorType == DescriptorType::Sampler)
					{
						LogError(LogGraphics) << "RootSignature table " << i << " contains both sampler and non-sampler descriptors, which is not allowed." << std::endl;
						return false;
					}
				}
			}
		}
		return true;
	}

	uint32_t GetNumDescriptors() const
	{
		uint32_t numDescriptors = 0;

		if (parameterType == RootParameterType::Table)
		{
			for (const auto& tableRange : table)
			{
				numDescriptors += tableRange.numDescriptors;
			}
		}

		return numDescriptors;
	}

	bool IsSamplerTable() const noexcept
	{
		return (parameterType == RootParameterType::Table && table[0].descriptorType == DescriptorType::Sampler);
	}

	uint32_t FindMatchingRangeIndex(DescriptorRegisterType registerType, uint32_t registerIndex) const noexcept
	{
		uint32_t rangeIndex = ~0u;

		for (uint32_t i = 0; i < (uint32_t)table.size(); ++i)
		{
			const auto& range = table[i];
			if (registerType == GetDescriptorRegisterType(range.descriptorType) && range.ContainsRegister(registerIndex))
			{
				rangeIndex = i;
				break;
			}
		}

		return rangeIndex;
	}

	// Forward iterator for visiting each descriptor in each range in the table.
	template <typename T>
	struct Iterator
	{
		// Standard iterator traits required by STL algorithms
		using iterator_category = std::forward_iterator_tag;
		using value_type = std::remove_cv_t<T>;
		using difference_type = std::ptrdiff_t;
		using pointer = T*;
		using reference = T&;

		Iterator(const RootParameter& rootParameter, DescriptorType type, uint32_t registerIndex, uint32_t rangeIndex) 
			: m_rootParameter{ rootParameter }
			, m_info{ type, registerIndex, rangeIndex }
		{}

		template <typename Other>
		Iterator(const Iterator<Other>& other)
			: m_rootParameter{ other.m_rootParameter }
			, m_info{ other.m_info.type, other.m_info.registerIndex, other.m_info.rangeIndex }
		{}

		Iterator& operator++()
		{
			if (!m_info)
				return *this;

			const DescriptorRange& range = m_rootParameter.table[m_info.rangeIndex];
			if (m_info.registerIndex >= (range.startRegister + range.numDescriptors - 1))
			{
				++m_info.rangeIndex;

				if (m_info.rangeIndex >= m_rootParameter.table.size())
				{
					m_info = DescriptorInfo{};
					return *this;
				}
				else
				{
					m_info.type = m_rootParameter.table[m_info.rangeIndex].descriptorType;
					m_info.registerIndex = m_rootParameter.table[m_info.rangeIndex].startRegister;
					return *this;
				}
			}
			else
			{
				++m_info.registerIndex;
				return *this;
			}
		}

		Iterator operator++(int)
		{
			Iterator temp = *this;
			++(*this);
			return temp;
		}

		template <typename Other>
		bool operator==(const Iterator<Other>& other) const
		{
			return
				m_info.type == other.m_info.type &&
				m_info.registerIndex == other.m_info.registerIndex &&
				m_info.rangeIndex == other.m_info.rangeIndex;
		}

		template <typename Other>
		bool operator!=(const Iterator<Other>& other) const
		{
			return !(*this == other);
		}

		const DescriptorInfo& operator*() const
		{
			return m_info;
		}

	private:
		template <typename> friend struct Iterator;

		const RootParameter& m_rootParameter;
		DescriptorInfo m_info{};
	};

	// Typedefs aligning with STL container conventions
	using iterator = Iterator<DescriptorInfo>;
	using const_iterator = Iterator<const DescriptorInfo>;

	iterator end()
	{
		return iterator(*this, DescriptorType::None, ~0u, ~0u);
	}

	iterator begin()
	{
		if (!table.empty())
		{
			return iterator(*this, table[0].descriptorType, table[0].startRegister, 0);
		}
		return end();
	}

	const_iterator begin() const
	{
		if (!table.empty())
		{
			return iterator(*this, table[0].descriptorType, table[0].startRegister, 0);
		}
		return end();
	}

	const_iterator end() const
	{
		return const_iterator(*this, DescriptorType::None, ~0u, ~0u);
	}

	const_iterator cbegin() const
	{
		if (!table.empty())
		{
			return iterator(*this, table[0].descriptorType, table[0].startRegister, 0);
		}
		return cend();
	}

	const_iterator cend() const
	{
		return const_iterator(*this, DescriptorType::None, ~0u, ~0u);
	}
};

using RootParameters = std::vector<RootParameter>;


class RootConstantsBuilder
{
public:
	RootParameter operator()(uint32_t startRegister, uint32_t num32BitConstants, ShaderStage shaderVisibility = ShaderStage::All, uint32_t registerSpace = 0)
	{
		return RootParameter{
			.shaderVisibility	= shaderVisibility,
			.parameterType		= RootParameterType::RootConstants,
			.startRegister		= startRegister,
			.registerSpace		= registerSpace,
			.num32BitConstants	= num32BitConstants
		};
	}
};

inline RootConstantsBuilder RootConstants;


class RootSrvUavCbvBuilder
{
public:
	explicit RootSrvUavCbvBuilder(RootParameterType type)
		: m_type{ type }
	{}

	RootParameter operator()(uint32_t startRegister, ShaderStage shaderVisibility = ShaderStage::All, uint32_t registerSpace = 0, bool isAccelerationStructure = false)
	{ 
		return RootParameter{
			.shaderVisibility			= shaderVisibility,
			.parameterType				= m_type,
			.startRegister				= startRegister,
			.registerSpace				= registerSpace,
			.isAccelerationStructure	= isAccelerationStructure
		};
	}

private:
	const RootParameterType m_type;
};

inline RootSrvUavCbvBuilder RootCBV{ RootParameterType::RootCBV };
inline RootSrvUavCbvBuilder RootSRV{ RootParameterType::RootSRV };
inline RootSrvUavCbvBuilder RootUAV{ RootParameterType::RootUAV };


class RootTableBuilder
{
public:
	RootParameter operator()(std::vector<DescriptorRange> ranges, ShaderStage shaderVisibility = ShaderStage::All)
	{
		uint32_t currentRegister[] = { 0, 0, 0, 0 };
		for (uint32_t i = 0; i < (uint32_t)ranges.size(); ++i)
		{
			auto& range = ranges[i];
			const uint32_t regIndex = (uint32_t)GetDescriptorRegisterType(range.descriptorType);

			if (range.startRegister == APPEND_REGISTER)
			{
				range.startRegister = currentRegister[regIndex];
				currentRegister[regIndex] += range.numDescriptors;
			}
			else
			{
				currentRegister[regIndex] = range.startRegister + range.numDescriptors;
			}
		}

		return RootParameter{
			.shaderVisibility	= shaderVisibility,
			.parameterType		= RootParameterType::Table,
			.table				= { ranges }
		};
	}
};

inline RootTableBuilder Table;


struct StaticSamplerDesc
{
	uint32_t shaderRegister{ 0 };
	ShaderStage shaderStage{ ShaderStage::All };
	SamplerDesc samplerDesc{};
};

using StaticSamplers = std::vector<StaticSamplerDesc>;


class StaticSamplerBuilder
{
public:
	StaticSamplerDesc operator()(const SamplerDesc& samplerDesc, ShaderStage shaderStage = ShaderStage::All)
	{
		return StaticSamplerDesc{
			.shaderRegister		= APPEND_REGISTER,
			.shaderStage		= shaderStage,
			.samplerDesc		= samplerDesc
		};
	}

	StaticSamplerDesc operator()(uint32_t shaderRegister, const SamplerDesc& samplerDesc, ShaderStage shaderStage = ShaderStage::All)
	{
		return StaticSamplerDesc{
			.shaderRegister		= shaderRegister,
			.shaderStage		= shaderStage,
			.samplerDesc		= samplerDesc
		};
	}
};

inline StaticSamplerBuilder StaticSampler;


struct RootSignatureDesc
{
	std::string name{};
	RootParameters rootParameters;
	StaticSamplers staticSamplers;
	bool allowStreamOut{ false };
	bool localRootSignature{ false };

	RootSignatureDesc& SetName(const std::string& value) { name = value; return *this; }
	RootSignatureDesc& SetRootParameters(const RootParameters& value) { rootParameters = value; return *this; }
	RootSignatureDesc& SetStaticSamplers(const StaticSamplers& value) { staticSamplers = value; return *this; }
	RootSignatureDesc& AppendRootParameters(const RootParameters& value)
	{
		rootParameters.insert(rootParameters.end(), value.begin(), value.end());
		return *this;
	}

	bool Validate() const
	{
		if (rootParameters.size() > MaxRootParameters)
		{
			LogError(LogGraphics) << std::format("RootSignature {} contains {} parameters, but the maximum is {}", name, rootParameters.size(), MaxRootParameters) << std::endl;
			return false;
		}

		for (const auto& rootParameter : rootParameters)
		{
			if (!rootParameter.Validate())
			{
				return false;
			}
		}

		return true;
	}
};


class IRootSignature
{
public:
	virtual ~IRootSignature() = default;

	virtual DescriptorSetPtr CreateDescriptorSet(uint32_t rootParamIndex) const = 0;

	// Helpers to initialize a descriptor set with a single descriptor source
	DescriptorSetPtr CreateDescriptorSet(uint32_t rootParamIndex, ColorBufferPtr colorBuffer) const;
	DescriptorSetPtr CreateDescriptorSet(uint32_t rootParamIndex, DepthBufferPtr depthBuffer, bool depthDescriptor) const;
	DescriptorSetPtr CreateDescriptorSet(uint32_t rootParamIndex, GpuBufferPtr gpuBuffer) const;
	DescriptorSetPtr CreateDescriptorSet(uint32_t rootParamIndex, TexturePtr texture) const;
	DescriptorSetPtr CreateDescriptorSet(uint32_t rootParamIndex, SamplerPtr sampler) const;

	// Helper to initialize a descriptor set with a list of resource descriptor sources
	DescriptorSetPtr CreateDescriptorSet(uint32_t rootParamIndex, std::initializer_list<DescriptorProvider> descriptorProviders) const;

	// Helper to initialize a descriptor set with a list of textures
	DescriptorSetPtr CreateDescriptorSet(uint32_t rootParamIndex, std::span<TexturePtr> texture) const;

	// Helper to initialize a descriptor set with a list of GPU buffers
	DescriptorSetPtr CreateDescriptorSet(uint32_t rootParamIndex, std::span<GpuBufferPtr> gpuBuffers) const;

	// Helper to initialize a descriptor set with a list of samplers
	DescriptorSetPtr CreateDescriptorSet(uint32_t rootParamIndex, std::initializer_list<SamplerPtr> samplers) const;

	// Helper to initialize a descriptor set with a list of samplers
	DescriptorSetPtr CreateDescriptorSet(uint32_t rootParamIndex, std::span<SamplerPtr> sampler) const;

	// Descriptor heap
	void SetDescriptorHeap(DescriptorHeapPtr descriptorHeap) { m_descriptorHeap = descriptorHeap; }
	const DescriptorHeapPtr& GetDescriptorHeap() const noexcept { return m_descriptorHeap; }

	const RootSignatureDesc& GetDesc() const noexcept { return m_desc; }
	uint32_t GetNumRootParameters() const noexcept;
	const RootParameter& GetRootParameter(uint32_t index) const noexcept;

	const RootParameter& operator[](uint32_t index) const noexcept { return GetRootParameter(index); }

protected:
	RootSignatureDesc m_desc{};
	DescriptorHeapPtr m_descriptorHeap;
};

using RootSignaturePtr = std::shared_ptr<IRootSignature>;

} // namespace Luna