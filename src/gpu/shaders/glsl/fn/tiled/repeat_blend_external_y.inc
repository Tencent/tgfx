// The repeat seam blend for external (camera and video) samplers with only the y axis wrapping.
// WebGPU samples before the per-pixel branch, so its implicit-lod read stays in uniform control
// flow.
//@op TiledRepeatBlendExternalY
vec4 tgfxTiledRepeatBlendExternalY(samplerExternalOES tex, highp vec4 color,
                                   highp vec2 clampedCoord, highp vec2 repeatCoord,
                                   highp float errY) {
  vec4 result = color;
#ifdef WEBGPU
  vec4 readY = texture(tex, vec2(clampedCoord.x, repeatCoord.y));
  if (errY != 0.0) {
    result = mix(result, readY, errY);
  }
#else
  if (errY != 0.0) {
    result = mix(result, texture(tex, vec2(clampedCoord.x, repeatCoord.y)), errY);
  }
#endif
  return result;
}
