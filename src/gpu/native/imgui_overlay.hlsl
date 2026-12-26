// ImGui overlay shader for NativeGraphicsDriver::RenderOverlays.
// Compatible with both DXIL (D3D12 space0/space1/space2) and SPIR-V (Vulkan set0/set1 + push constants).

#ifdef __spirv__
struct ImGuiPushData {
  float2 uScale;
  float2 uTranslate;
};
[[vk::push_constant]] ImGuiPushData g_Push;
#define uScale g_Push.uScale
#define uTranslate g_Push.uTranslate
[[vk::binding(0, 0)]] Texture2D<float4> uTex;
[[vk::binding(0, 1)]] SamplerState uSamp;
#else
cbuffer ImGuiPush : register(b0, space2) {
  float2 uScale;
  float2 uTranslate;
};
Texture2D<float4> uTex : register(t0, space0);
SamplerState uSamp : register(s0, space1);
#endif

struct VSIn {
  [[vk::location(0)]] float2 pos : POSITION0;
  [[vk::location(1)]] float2 uv : TEXCOORD0;
  [[vk::location(2)]] float4 col : COLOR0;
};

struct VSOut {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
  float4 col : COLOR0;
};

VSOut VSMain(VSIn input) {
  VSOut o;
  o.pos = float4(input.pos * uScale + uTranslate, 0.0f, 1.0f);
  o.uv = input.uv;
  o.col = input.col;
  return o;
}

float4 PSMain(VSOut i) : SV_Target0 {
  return i.col * uTex.Sample(uSamp, i.uv);
}
