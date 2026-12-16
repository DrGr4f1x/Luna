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

struct PSInput
{
	float4 position : SV_Position;
	float3 worldPosition : POSITION0;
	float3 normal : NORMAL0;
};

struct Constants
{
	float4x4 projectionMatrix;
	float4x4 viewMatrix;
	float4x4 modelMatrix;
	float3 cameraPosition;
};

ConstantBuffer<Constants> constants : BINDING(b0, 0);

struct Lights
{
	float4 lights[4];
};

ConstantBuffer<Lights> lights : BINDING(b1, 1);

struct PushConstants
{
	VK_OFFSET(12)	float roughness;
	VK_OFFSET(16)	float metallic;
	VK_OFFSET(20) 	float r;
	VK_OFFSET(24)   float g;
	VK_OFFSET(28)   float b;
};

VK_PUSH_CONSTANT
ConstantBuffer<PushConstants> material : register(b2);

float4 main(PSInput input) : SV_TARGET
{
	return float4(1.0f, 1.0f, 1.0f, 1.0f);
}