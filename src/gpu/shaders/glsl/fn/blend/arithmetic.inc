//@op
vec4 XpBlendDarken(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result.a = S.a + (1.0 - S.a) * D.a;
  result.rgb = min((1.0 - S.a) * D.rgb + S.rgb, (1.0 - D.a) * S.rgb + D.rgb);

  return result;
}

//@op
vec4 XpBlendDifference(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result.a = S.a + (1.0 - S.a) * D.a;
  result.rgb = S.rgb + D.rgb - 2.0 * min(S.rgb * D.a, D.rgb * S.a);

  return result;
}

//@op
vec4 XpBlendExclusion(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result.a = S.a + (1.0 - S.a) * D.a;
  result.rgb = D.rgb + S.rgb - 2.0 * D.rgb * S.rgb;

  return result;
}

//@op
vec4 XpBlendLighten(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result.a = S.a + (1.0 - S.a) * D.a;
  result.rgb = max((1.0 - S.a) * D.rgb + S.rgb, (1.0 - D.a) * S.rgb + D.rgb);

  return result;
}

//@op
vec4 XpBlendModulate(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result = clamp(S * D, 0.0, 1.0);

  return result;
}

//@op
vec4 XpBlendMultiply(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result.a = S.a + (1.0 - S.a) * D.a;
  result.rgb = (1.0 - S.a) * D.rgb + (1.0 - D.a) * S.rgb + S.rgb * D.rgb;

  return result;
}

//@op
vec4 XpBlendPlusDarker(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result.a = S.a + (1.0 - S.a) * D.a;
  result.rgb = clamp(1.0 + S.rgb + D.rgb - D.a - S.a, 0.0, 1.0);
  result.rgb *= (result.a > 0.0) ? 1.0 : 0.0;

  return result;
}

//@op
vec4 XpBlendPlusLighter(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result = clamp(S + D, 0.0, 1.0);

  return result;
}

//@op
vec4 XpBlendScreen(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  // Keep the multiply ahead of the add. S + D - S * D is the same value in real arithmetic, but it
  // rounds to 0.99999994 for inputs such as S = 0.06 against an opaque D, and a downstream
  // step(1.0, alpha) or AlphaThreshold then turns an opaque result transparent. This order is the
  // one the fixed-function One / OneMinusSrc formula produced before the operator existed.
  result = clamp(S + D * (1.0 - S), 0.0, 1.0);

  return result;
}
