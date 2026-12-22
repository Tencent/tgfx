//@op
vec4 XpBlendClear(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result = vec4(0.0);

  return result;
}

//@op
vec4 XpBlendDst(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result = D;

  return result;
}

//@op
vec4 XpBlendDstATop(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result = clamp(S * (1.0 - D.a) + D * S.a, 0.0, 1.0);

  return result;
}

//@op
vec4 XpBlendDstIn(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result = clamp(D * S.a, 0.0, 1.0);

  return result;
}

//@op
vec4 XpBlendDstOut(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result = clamp(D * (1.0 - S.a), 0.0, 1.0);

  return result;
}

//@op
vec4 XpBlendDstOver(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result = clamp(S * (1.0 - D.a) + D, 0.0, 1.0);

  return result;
}

//@op
vec4 XpBlendSrc(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result = S;

  return result;
}

//@op
vec4 XpBlendSrcATop(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result = clamp(S * D.a + D * (1.0 - S.a), 0.0, 1.0);

  return result;
}

//@op
vec4 XpBlendSrcIn(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result = clamp(S * D.a, 0.0, 1.0);

  return result;
}

//@op
vec4 XpBlendSrcOut(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result = clamp(S * (1.0 - D.a), 0.0, 1.0);

  return result;
}

//@op
vec4 XpBlendSrcOver(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result = clamp(S + D * (1.0 - S.a), 0.0, 1.0);

  return result;
}

//@op
vec4 XpBlendXor(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result = clamp(S * (1.0 - D.a) + D * (1.0 - S.a), 0.0, 1.0);

  return result;
}
