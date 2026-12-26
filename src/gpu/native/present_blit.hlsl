// Minimal fullscreen-triangle blit shader for NativeRenderer swapchain presentation.
// Compatible with both DXIL (D3D12 space0/space1) and SPIR-V (Vulkan set0/set1).

Texture2D<float4> g_SrcTex : register(t0, space0);
SamplerState g_SrcSamp : register(s0, space1);

struct VSOut {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
};

VSOut VSMain(uint vid : SV_VertexID) {
  VSOut o;
  o.uv = float2((vid == 1u) ? 2.0f : 0.0f, (vid == 2u) ? 2.0f : 0.0f);
  o.pos = float4(o.uv.x * 2.0f - 1.0f, 1.0f - o.uv.y * 2.0f, 0.0f, 1.0f);
  return o;
}

float4 PSMain(VSOut i) : SV_Target0 {
  return float4(g_SrcTex.Sample(g_SrcSamp, i.uv).rgb, 1.0f);
}
