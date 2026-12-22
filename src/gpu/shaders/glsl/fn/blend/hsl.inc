float tgfxLuminance(vec3 c) {
  return dot(vec3(0.3, 0.59, 0.11), c);
}

vec3 tgfxSetLuminance(vec3 hueSat, float alpha, vec3 lumColor) {
  // Subtract the colors before computing luminance so the floating-point reduction keeps the
  // rounding path the blend modes were written against.
  float diff = tgfxLuminance(lumColor - hueSat);
  vec3 outColor = hueSat + diff;
  float outLum = tgfxLuminance(outColor);
  float minComp = min(min(outColor.r, outColor.g), outColor.b);
  float maxComp = max(max(outColor.r, outColor.g), outColor.b);
  float lowDen = (outLum != minComp) ? (outLum - minComp) : 1.0;
  vec3 lowClamped = vec3(outLum) + ((outColor - vec3(outLum)) * outLum) / vec3(lowDen);
  outColor = mix(outColor, lowClamped, bvec3(minComp < 0.0 && outLum != minComp));
  float highDen = (maxComp != outLum) ? (maxComp - outLum) : 1.0;
  vec3 highClamped = vec3(outLum) + ((outColor - vec3(outLum)) * (alpha - outLum)) / vec3(highDen);
  return mix(outColor, highClamped, bvec3(maxComp > alpha && maxComp != outLum));
}

//@op XpBlendColor
vec4 tgfxBlendColor(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result.a = S.a + (1.0 - S.a) * D.a;
  vec3 hueSat = srcDstAlpha.rgb;
  result.rgb = tgfxSetLuminance(hueSat, srcDstAlpha.a, D.rgb * S.a);
  result.rgb += (1.0 - S.a) * D.rgb + (1.0 - D.a) * S.rgb;
  return result;
}

float tgfxSaturation(vec3 c) {
  return max(max(c.r, c.g), c.b) - min(min(c.r, c.g), c.b);
}

vec3 tgfxSetSaturation(vec3 hueLumColor, vec3 satColor) {
  // Component-wise rank form of the classic min/mid/max permutation tree: every channel maps to
  // sat * (c - min) / (max - min), which is exactly the tree's mid-channel expression, while the
  // min channel evaluates to 0.0 and the max channel is replaced with the constant sat the tree
  // assigns to it. Gray has no hue, so return zero before all three channels match the maximum.
  float minComp = min(min(hueLumColor.r, hueLumColor.g), hueLumColor.b);
  float maxComp = max(max(hueLumColor.r, hueLumColor.g), hueLumColor.b);
  if (!(minComp < maxComp)) {
    return vec3(0.0);
  }
  float sat = tgfxSaturation(satColor);
  float denom = maxComp - minComp;
  vec3 ranked = (sat * (hueLumColor - vec3(minComp))) / vec3(denom);
  return mix(ranked, vec3(sat), equal(hueLumColor, vec3(maxComp)));
}

//@op XpBlendHue
vec4 tgfxBlendHue(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result.a = S.a + (1.0 - S.a) * D.a;
  vec3 hueSat = tgfxSetSaturation(S.rgb * D.a, dstSrcAlpha.rgb);
  result.rgb = tgfxSetLuminance(hueSat, dstSrcAlpha.a, dstSrcAlpha.rgb);
  result.rgb += (1.0 - S.a) * D.rgb + (1.0 - D.a) * S.rgb;
  return result;
}

//@op XpBlendLuminosity
vec4 tgfxBlendLuminosity(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result.a = S.a + (1.0 - S.a) * D.a;
  vec3 hueSat = D.rgb * S.a;
  result.rgb = tgfxSetLuminance(hueSat, srcDstAlpha.a, srcDstAlpha.rgb);
  result.rgb += (1.0 - S.a) * D.rgb + (1.0 - D.a) * S.rgb;
  return result;
}

//@op XpBlendSaturation
vec4 tgfxBlendSaturation(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result.a = S.a + (1.0 - S.a) * D.a;
  vec3 hueSat = tgfxSetSaturation(dstSrcAlpha.rgb, S.rgb * D.a);
  result.rgb = tgfxSetLuminance(hueSat, dstSrcAlpha.a, dstSrcAlpha.rgb);
  result.rgb += (1.0 - S.a) * D.rgb + (1.0 - D.a) * S.rgb;
  return result;
}
