// The RepeatLinearNone seam blend, parameterized for the assembled text: the leaf sampler rides the
// call (the assembly names its own TextureSampler_N statically) and the recipe arrives as arguments
// instead of the interpreter's globals. WebGPU samples under the call-site mode constants before
// the per-pixel repeat branches, so every implicit-lod read stays in uniform control flow; the
// other languages keep the branch-local read.
vec4 tiledSeamBlend(sampler2D texSampler, vec4 texColor, int modeX, int modeY, vec4 clampRect,
                    vec2 dimension, vec2 inCoord, vec2 subsetCoord, vec2 clampedCoord) {
#ifdef WEBGPU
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
#else
  bool repeatX = modeX == 3 && subsetCoord.x != clampedCoord.x;
  bool repeatY = modeY == 3 && subsetCoord.y != clampedCoord.y;
  if (!repeatX && !repeatY) {
    return texColor;
  }
  float errX = subsetCoord.x - clampedCoord.x;
  float errY = subsetCoord.y - clampedCoord.y;
  float repeatCoordX = errX > 0.0 ? clampRect.x : clampRect.z;
  float repeatCoordY = errY > 0.0 ? clampRect.y : clampRect.w;
  if (repeatX && repeatY) {
    vec4 repeatReadX = tgfxTextureSample(texSampler, vec2(repeatCoordX, clampedCoord.y) * dimension);
    vec4 repeatReadY = tgfxTextureSample(texSampler, vec2(clampedCoord.x, repeatCoordY) * dimension);
    vec4 repeatReadXY = tgfxTextureSample(texSampler, vec2(repeatCoordX, repeatCoordY) * dimension);
    return mix(mix(texColor, repeatReadX, abs(errX)), mix(repeatReadY, repeatReadXY, abs(errX)),
               abs(errY));
  }
  if (repeatX) {
    vec4 repeatReadX = tgfxTextureSample(texSampler, vec2(repeatCoordX, clampedCoord.y) * dimension);
    return mix(texColor, repeatReadX, errX);
  }
  vec4 repeatReadY = tgfxTextureSample(texSampler, vec2(clampedCoord.x, repeatCoordY) * dimension);
  return mix(texColor, repeatReadY, errY);
#endif
}
