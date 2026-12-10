// The uniform-control-flow RepeatLinearNone seam blend. The axis selection depends only on the
// call-site mode constants, so its texture reads happen before the per-pixel repeat branches. The
// branches then only select and mix already-sampled colors.
vec4 tiledSeamBlendUniform(sampler2D texSampler, vec4 texColor, int modeX, int modeY,
                           vec4 clampRect, vec2 dimension, vec2 inCoord, vec2 subsetCoord,
                           vec2 clampedCoord) {
  bool modeRepeatX = modeX == 3;
  bool modeRepeatY = modeY == 3;
  vec4 repeatReadX = vec4(0.0);
  vec4 repeatReadY = vec4(0.0);
  vec4 repeatReadXY = vec4(0.0);
  if (modeRepeatX && modeRepeatY) {
    float modeCoordX = subsetCoord.x - clampedCoord.x > 0.0 ? clampRect.x : clampRect.z;
    float modeCoordY = subsetCoord.y - clampedCoord.y > 0.0 ? clampRect.y : clampRect.w;
    repeatReadX = tgfxTextureSample(texSampler, vec2(modeCoordX, clampedCoord.y) * dimension);
    repeatReadY = tgfxTextureSample(texSampler, vec2(clampedCoord.x, modeCoordY) * dimension);
    repeatReadXY = tgfxTextureSample(texSampler, vec2(modeCoordX, modeCoordY) * dimension);
  } else if (modeRepeatX) {
    float modeCoordX = subsetCoord.x - clampedCoord.x > 0.0 ? clampRect.x : clampRect.z;
    repeatReadX = tgfxTextureSample(texSampler, vec2(modeCoordX, clampedCoord.y) * dimension);
  } else if (modeRepeatY) {
    float modeCoordY = subsetCoord.y - clampedCoord.y > 0.0 ? clampRect.y : clampRect.w;
    repeatReadY = tgfxTextureSample(texSampler, vec2(clampedCoord.x, modeCoordY) * dimension);
  }
  bool repeatX = modeRepeatX && subsetCoord.x != clampedCoord.x;
  bool repeatY = modeRepeatY && subsetCoord.y != clampedCoord.y;
  if (!repeatX && !repeatY) {
    return texColor;
  }
  float errX = subsetCoord.x - clampedCoord.x;
  float errY = subsetCoord.y - clampedCoord.y;
  if (repeatX && repeatY) {
    return mix(mix(texColor, repeatReadX, abs(errX)),
               mix(repeatReadY, repeatReadXY, abs(errX)), abs(errY));
  }
  if (repeatX) {
    return mix(texColor, repeatReadX, errX);
  }
  return mix(texColor, repeatReadY, errY);
}
