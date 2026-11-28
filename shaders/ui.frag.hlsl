Texture2D    AtlasTex     : register(t0, space2);
SamplerState AtlasSampler : register(s0, space2);

struct Input {
    float4 Position : SV_Position;
    float2 TexCoord : TEXCOORD0;
    float4 Color    : TEXCOORD1;
};

float4 main(Input input) : SV_Target {
    return AtlasTex.Sample(AtlasSampler, input.TexCoord) * input.Color;
}
