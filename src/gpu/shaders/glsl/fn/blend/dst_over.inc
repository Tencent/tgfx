//@op XpBlendDstOver
vec4 tgfxBlendDstOver(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result = clamp(S * (1.0 - D.a) + D, 0.0, 1.0);

  return result;
}
