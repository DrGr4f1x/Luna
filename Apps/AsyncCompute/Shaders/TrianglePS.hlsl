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
    float2 texCoord : TEXCOORD0;
};


Texture2D texture : BINDING(t0, 0);
SamplerState samplerLinear : BINDING(s0, 1);


float4 main(PSInput input) : SV_TARGET
{
    return texture.Sample(samplerLinear, input.texCoord);
}