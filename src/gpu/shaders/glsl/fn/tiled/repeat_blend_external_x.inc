// The repeat seam blend for external (camera and video) samplers with only the x axis wrapping.
// WebGPU samples before the per-pixel branch, so its implicit-lod read stays in uniform control
// flow.
//@op TiledRepeatBlendExternalX
vec4 tgfxTiledRepeatBlendExternalX(samplerExternalOES tex, highp vec4 color,
                                   highp vec2 clampedCoord, highp vec2 repeatCoord,
                                   highp float errX) {
  vec4 result = color;
#ifdef WEBGPU
  vec4 readX = texture(tex, vec2(repeatCoord.x, clampedCoord.y));
  if (errX != 0.0) {
    result = mix(result, readX, errX);
  }
#else
  if (errX != 0.0) {
    result = mix(result, texture(tex, vec2(repeatCoord.x, clampedCoord.y)), errX);
  }
#endif
  return result;
}
