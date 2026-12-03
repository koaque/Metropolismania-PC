// SMAA pass 2 of 3: blending weights from the edges (smaa_setup.hlsli). The edges, the area texture and the search
// texture, each with a linear sampler.

#include "smaa_setup.hlsli"

Texture2D edgesTex : register(t0, space2);
SamplerState edgesTexSampler : register(s0, space2);
Texture2D areaTex : register(t1, space2);
SamplerState areaTexSampler : register(s1, space2);
Texture2D searchTex : register(t2, space2);
SamplerState searchTexSampler : register(s2, space2);

#define texSampler edgesTexSampler
#define predicationTexSampler edgesTexSampler
#define depthTexSampler edgesTexSampler
#define velocityTexSampler edgesTexSampler
#define currentColorTexSampler edgesTexSampler
#define previousColorTexSampler edgesTexSampler
#define colorTexSampler edgesTexSampler
#define blendTexSampler edgesTexSampler

#include "smaa.hlsli"

struct VSOutput
{
    float4 position : SV_Position;
    float2 texcoord : TEXCOORD0;
    float2 pixcoord : TEXCOORD1;
    float4 offset0 : TEXCOORD2;
    float4 offset1 : TEXCOORD3;
    float4 offset2 : TEXCOORD4;
};

VSOutput VSMain(uint id : SV_VertexID)
{
    g_smaaMetrics = smaaMetricsVS;
    VSOutput output;
    output.texcoord = smaaFullscreen(id, output.position);
    float4 offset[3];
    SMAABlendingWeightCalculationVS(output.texcoord, output.pixcoord, offset);
    output.offset0 = offset[0];
    output.offset1 = offset[1];
    output.offset2 = offset[2];
    return output;
}

float4 PSMain(VSOutput input) : SV_Target0
{
    g_smaaMetrics = smaaMetricsPS;
    float4 offset[3] = {input.offset0, input.offset1, input.offset2};
    return SMAABlendingWeightCalculationPS(input.texcoord, input.pixcoord, offset, edgesTex, areaTex, searchTex, float4(0.0, 0.0, 0.0, 0.0));
}
