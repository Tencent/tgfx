//@op XpBlendClear
vec4 tgfxBlendClear(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result = vec4(0.0);

  return result;
}

//@op XpBlendDst
vec4 tgfxBlendDst(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result = D;

  return result;
}

//@op XpBlendDstATop
vec4 tgfxBlendDstATop(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result = clamp(S * (1.0 - D.a) + D * S.a, 0.0, 1.0);

  return result;
}

//@op XpBlendDstIn
vec4 tgfxBlendDstIn(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result = clamp(D * S.a, 0.0, 1.0);

  return result;
}

//@op XpBlendDstOut
vec4 tgfxBlendDstOut(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result = clamp(D * (1.0 - S.a), 0.0, 1.0);

  return result;
}

//@op XpBlendDstOver
vec4 tgfxBlendDstOver(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result = clamp(S * (1.0 - D.a) + D, 0.0, 1.0);

  return result;
}

//@op XpBlendSrc
vec4 tgfxBlendSrc(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result = S;

  return result;
}

//@op XpBlendSrcATop
vec4 tgfxBlendSrcATop(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result = clamp(S * D.a + D * (1.0 - S.a), 0.0, 1.0);

  return result;
}

//@op XpBlendSrcIn
vec4 tgfxBlendSrcIn(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result = clamp(S * D.a, 0.0, 1.0);

  return result;
}

//@op XpBlendSrcOut
vec4 tgfxBlendSrcOut(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result = clamp(S * (1.0 - D.a), 0.0, 1.0);

  return result;
}

//@op XpBlendSrcOver
vec4 tgfxBlendSrcOver(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result = clamp(S + D * (1.0 - S.a), 0.0, 1.0);

  return result;
}

//@op XpBlendXor
vec4 tgfxBlendXor(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result = clamp(S * (1.0 - D.a) + D * (1.0 - S.a), 0.0, 1.0);

  return result;
}
