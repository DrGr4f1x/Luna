//
// This code is licensed under the MIT License (MIT).
// THIS CODE IS PROVIDED *AS IS* WITHOUT WARRANTY OF
// ANY KIND, EITHER EXPRESS OR IMPLIED, INCLUDING ANY
// IMPLIED WARRANTIES OF FITNESS FOR A PARTICULAR
// PURPOSE, MERCHANTABILITY, OR NON-INFRINGEMENT.
//
// Author:  David Elder
//

#include "Common.hlsli"

struct Constants
{
	float4x4 projectionMatrix;
	float4x4 viewMatrix;
	float4x4 modelMatrix;
	float3 cameraPosition;
};

ConstantBuffer<Constants> constants : BINDING(b0, 0);

struct PushConstants
{
	float3 objectPosition;
};

VK_PUSH_CONSTANT
ConstantBuffer<PushConstants> objectPosition : register(b2);

struct VSInput
{
	float3 position : POSITION;
	float3 normal : NORMAL;
};


struct VSOutput
{
	float4 position			: SV_Position;
	float3 worldPosition	: POSITION0;
	float3 normal			: NORMAL0;
};


VSOutput main(VSInput input)
{
	VSOutput output = (VSOutput) 0;
	
	float3 localPosition = mul(constants.modelMatrix, float4(input.position, 1.0));
	output.worldPosition = localPosition + objectPosition.objectPosition;
	output.normal = mul((float3x3)constants.modelMatrix, input.normal);
	output.position = mul(constants.projectionMatrix, mul(constants.viewMatrix, float4(output.worldPosition, 1.0)));
	
	return output;
}