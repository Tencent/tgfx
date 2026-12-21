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
