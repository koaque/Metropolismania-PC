// SMAA pass 3 of 3: neighbourhood blending of the picture by the weights (smaa_setup.hlsli). The picture and the weights,
// each with a linear sampler.

#include "smaa_setup.hlsli"

Texture2D colorTex : register(t0, space2);
SamplerState colorTexSampler : register(s0, space2);
Texture2D blendTex : register(t1, space2);
SamplerState blendTexSampler : register(s1, space2);

#define texSampler colorTexSampler
#define predicationTexSampler colorTexSampler
#define depthTexSampler colorTexSampler
#define velocityTexSampler colorTexSampler
#define currentColorTexSampler colorTexSampler
#define previousColorTexSampler colorTexSampler
#define edgesTexSampler colorTexSampler
#define areaTexSampler colorTexSampler
#define searchTexSampler colorTexSampler

#include "smaa.hlsli"

struct VSOutput
{
    float4 position : SV_Position;
    float2 texcoord : TEXCOORD0;
    float4 offset : TEXCOORD1;
};

VSOutput VSMain(uint id : SV_VertexID)
{
    g_smaaMetrics = smaaMetricsVS;
    VSOutput output;
    output.texcoord = smaaFullscreen(id, output.position);
    SMAANeighborhoodBlendingVS(output.texcoord, output.offset);
    return output;
}

float4 PSMain(VSOutput input) : SV_Target0
{
    g_smaaMetrics = smaaMetricsPS;
    return SMAANeighborhoodBlendingPS(input.texcoord, input.offset, colorTex, blendTex);
}
