// SMAA 1x (Jimenez et al., the reference implementation in smaa.hlsli, MIT) as three passes on the finished picture
// (render_native.cpp, `smaa = on` in settings.ini). This sets the library up for SDL3's GPU bindings: each texture of a
// pass sits at t<n> in space 2 with its own sampler at s<n> (the pair SDL binds), so every read samples a texture with the
// sampler named after it (<name>Sampler); the pass files point the sampler names only the library's unused functions
// mention at a sampler they have. The render target's size comes as a uniform, to the vertex stage at b0 in space 1 and the
// pixel stage at b0 in space 3: (1 / width, 1 / height, width, height).

cbuffer SmaaVertex : register(b0, space1)
{
    float4 smaaMetricsVS;
};

cbuffer SmaaPixel : register(b0, space3)
{
    float4 smaaMetricsPS;
};

static float4 g_smaaMetrics;

#define SMAA_RT_METRICS g_smaaMetrics
#define SMAA_CUSTOM_SL 1
#define SMAA_PRESET_HIGH 1
#define SMAATexture2D(tex) Texture2D tex
#define SMAATexturePass2D(tex) tex
#define SMAASampleLevelZero(tex, coord) tex.SampleLevel(tex##Sampler, coord, 0)
#define SMAASampleLevelZeroPoint(tex, coord) tex.SampleLevel(tex##Sampler, coord, 0)
#define SMAASampleLevelZeroOffset(tex, coord, offset) tex.SampleLevel(tex##Sampler, coord, 0, offset)
#define SMAASample(tex, coord) tex.Sample(tex##Sampler, coord)
#define SMAASamplePoint(tex, coord) tex.Sample(tex##Sampler, coord)
#define SMAASampleOffset(tex, coord, offset) tex.Sample(tex##Sampler, coord, offset)
#define SMAA_FLATTEN [flatten]
#define SMAA_BRANCH [branch]

// A triangle over the whole target from three vertex ids, with its texture coordinates (0,0 at the top left).
float2 smaaFullscreen(uint id, out float4 position)
{
    const float2 uv = float2((id << 1) & 2, id & 2);
    position = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return uv;
}
