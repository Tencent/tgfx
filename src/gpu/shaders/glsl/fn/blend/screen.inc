//@op XpBlendScreen
vec4 tgfxBlendScreen(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  // Keep the multiply ahead of the add. S + D - S * D is the same value in real arithmetic, but it
  // rounds to 0.99999994 for inputs such as S = 0.06 against an opaque D, and a downstream
  // step(1.0, alpha) or AlphaThreshold then turns an opaque result transparent. This order is the
  // one the fixed-function One / OneMinusSrc formula produced before the operator existed.
  result = clamp(S + D * (1.0 - S), 0.0, 1.0);

  return result;
}
