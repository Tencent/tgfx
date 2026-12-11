// The repeat seam blend with only the x axis wrapping: the extra tap lands on the mirrored edge, so
// a zero error keeps the base tap. The read stays in the per-pixel branch, except on WebGPU, where
// the implicit-lod read has to stay in uniform control flow and the read precedes the branch.
//@op TiledRepeatBlendX
vec4 tgfxTiledRepeatBlendX(sampler2D tex, highp vec4 color, highp vec2 clampedCoord,
                           highp vec2 repeatCoord, highp float errX) {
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
