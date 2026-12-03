// SMAA pass 1 of 3: luma edge detection on the finished picture (smaa_setup.hlsli). colorTex is bound with a point sampler.

#include "smaa_setup.hlsli"

Texture2D colorTex : register(t0, space2);
SamplerState colorTexSampler : register(s0, space2);

// Sampler names only the library's other passes and unused functions mention.
#define texSampler colorTexSampler
#define predicationTexSampler colorTexSampler
#define depthTexSampler colorTexSampler
#define velocityTexSampler colorTexSampler
#define currentColorTexSampler colorTexSampler
#define previousColorTexSampler colorTexSampler
#define edgesTexSampler colorTexSampler
#define areaTexSampler colorTexSampler
#define searchTexSampler colorTexSampler
#define blendTexSampler colorTexSampler

#include "smaa.hlsli"

struct VSOutput
{
    float4 position : SV_Position;
    float2 texcoord : TEXCOORD0;
    float4 offset0 : TEXCOORD1;
    float4 offset1 : TEXCOORD2;
    float4 offset2 : TEXCOORD3;
};

VSOutput VSMain(uint id : SV_VertexID)
{
    g_smaaMetrics = smaaMetricsVS;
    VSOutput output;
    output.texcoord = smaaFullscreen(id, output.position);
    float4 offset[3];
    SMAAEdgeDetectionVS(output.texcoord, offset);
    output.offset0 = offset[0];
    output.offset1 = offset[1];
    output.offset2 = offset[2];
    return output;
}

float4 PSMain(VSOutput input) : SV_Target0
{
    g_smaaMetrics = smaaMetricsPS;
    float4 offset[3] = {input.offset0, input.offset1, input.offset2};
    return float4(SMAALumaEdgeDetectionPS(input.texcoord, offset, colorTex), 0.0, 0.0);
}
