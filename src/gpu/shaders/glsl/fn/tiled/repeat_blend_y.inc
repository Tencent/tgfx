// The repeat seam blend with only the y axis wrapping: the extra tap lands on the mirrored edge, so
// a zero error keeps the base tap. The read stays in the per-pixel branch, except on WebGPU, where
// the implicit-lod read has to stay in uniform control flow and the read precedes the branch.
//@op TiledRepeatBlendY
vec4 tgfxTiledRepeatBlendY(sampler2D tex, highp vec4 color, highp vec2 clampedCoord,
                           highp vec2 repeatCoord, highp float errY) {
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
