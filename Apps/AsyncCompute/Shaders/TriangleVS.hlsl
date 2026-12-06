//
// This code is licensed under the MIT License (MIT).
// THIS CODE IS PROVIDED *AS IS* WITHOUT WARRANTY OF
// ANY KIND, EITHER EXPRESS OR IMPLIED, INCLUDING ANY
// IMPLIED WARRANTIES OF FITNESS FOR A PARTICULAR
// PURPOSE, MERCHANTABILITY, OR NON-INFRINGEMENT.
//
// Author:  David Elder
//

struct VSOutput
{
    float4 position : SV_Position;
    float2 texCoord : TEXCOORD0;
};


VSOutput main(uint vertexIndex : SV_VertexID)
{
    VSOutput output = (VSOutput) 0;
    
    output.texCoord = float2((vertexIndex << 1) & 2, vertexIndex & 2);
    output.position = float4(output.texCoord * 2.0 - 1.0, 0.0, 1.0);
    output.position.y *= -1.0;
    
    return output;
}