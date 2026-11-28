cbuffer UniformBlock : register(b0, space1) {
    float4x4 Ortho : packoffset(c0);
};

struct Input {
    float2 Position : TEXCOORD0; // location 0
    float2 TexCoord : TEXCOORD1; // location 1
    float4 Color    : TEXCOORD2; // location 2
};

struct Output {
    float4 Position : SV_Position;
    float2 TexCoord : TEXCOORD0;
    float4 Color    : TEXCOORD1;
};

Output main(Input input) {
    Output output;
    output.Position = mul(Ortho, float4(input.Position, 0.0, 1.0));
    output.TexCoord = input.TexCoord;
    output.Color    = input.Color;
    return output;
}
