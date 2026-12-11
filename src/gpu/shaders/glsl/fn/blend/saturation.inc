//@op XpBlendSaturation
vec4 tgfxBlendSaturation(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result.a = S.a + (1.0 - S.a) * D.a;
  vec3 hueSat = tgfxSetSaturation(dstSrcAlpha.rgb, S.rgb * D.a);
  result.rgb = tgfxSetLuminance(hueSat, dstSrcAlpha.a, dstSrcAlpha.rgb);
  result.rgb += (1.0 - S.a) * D.rgb + (1.0 - D.a) * S.rgb;
  return result;
}
