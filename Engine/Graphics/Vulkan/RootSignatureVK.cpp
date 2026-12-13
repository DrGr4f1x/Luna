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

#include "RootSignatureVK.h"

#include "DeviceVK.h"


namespace Luna::VK
{

void BindingMappingAndInfo::Finalize()
{
	info.sType = VK_STRUCTURE_TYPE_SHADER_DESCRIPTOR_SET_AND_BINDING_MAPPING_INFO_EXT;
	info.pNext = nullptr;
	info.mappingCount = (uint32_t)bindings.size();
	info.pMappings = bindings.data();
}


void ShaderSetAndBindingMapping::Add(const VkDescriptorSetAndBindingMappingEXT& setAndBindingMapping, ShaderStage shaderStage)
{
	auto AddMapping = [setAndBindingMapping, shaderStage](std::vector<VkDescriptorSetAndBindingMappingEXT>& shaderSet, const ShaderStage target)
		{
			if (HasFlag(shaderStage, target))
			{
				shaderSet.push_back(setAndBindingMapping);
			}
		};

	// Compute
	AddMapping(compute.bindings, ShaderStage::Compute);

	// Graphics
	AddMapping(vertex.bindings, ShaderStage::Vertex);
	AddMapping(hull.bindings, ShaderStage::Hull);
	AddMapping(domain.bindings, ShaderStage::Domain);
	AddMapping(geometry.bindings, ShaderStage::Geometry);
	AddMapping(pixel.bindings, ShaderStage::Pixel);
	AddMapping(amplification.bindings, ShaderStage::Amplification);
	AddMapping(mesh.bindings, ShaderStage::Mesh);

	// Ray tracing
	AddMapping(raygen.bindings, ShaderStage::RayGeneration);
	AddMapping(miss.bindings, ShaderStage::Miss);
	AddMapping(anyhit.bindings, ShaderStage::AnyHit);
	AddMapping(closesthit.bindings, ShaderStage::ClosestHit);
	AddMapping(intersection.bindings, ShaderStage::Intersection);
	AddMapping(callable.bindings, ShaderStage::Callable);
}


void ShaderSetAndBindingMapping::Finalize()
{
	compute.Finalize();

	vertex.Finalize();
	hull.Finalize();
	domain.Finalize();
	geometry.Finalize();
	pixel.Finalize();
	amplification.Finalize();
	mesh.Finalize();

	raygen.Finalize();
	miss.Finalize();
	anyhit.Finalize();
	closesthit.Finalize();
	intersection.Finalize();
	callable.Finalize();
}


DescriptorSetLayout* BufferRootSignature::GetDescriptorSetLayout(uint32_t rootParamIndex) const noexcept
{
	if (rootParamIndex < m_descriptorSetLayouts.size())
	{
		return m_descriptorSetLayouts[rootParamIndex].get();
	}
	
	return nullptr;
}

} // namespace Luna::VK