// The repeat seam blend for external (camera and video) samplers. It is the one tiled step that
// cannot shed its sampler: it decides on a runtime condition whether to read, so the read has to
// happen inside the function and the parameter names the sampler type.
//@function tgfxTiledRepeatBlendExternal
//@op TiledRepeatBlendExternal
//@frag
vec4 tgfxTiledRepeatBlendExternal(samplerExternalOES tex, highp vec4 color, highp vec2 clampedCoord,
                              highp vec2 repeatCoord, highp float errX, highp float errY,
                              int repeatX, int repeatY) {
  vec4 result = color;
  if (repeatX != 0 && repeatY != 0) {
    if (errX != 0.0 && errY != 0.0) {
      highp float ax = abs(errX);
      vec4 readX = texture(tex, vec2(repeatCoord.x, clampedCoord.y));
      vec4 readY = texture(tex, vec2(clampedCoord.x, repeatCoord.y));
      vec4 readXY = texture(tex, vec2(repeatCoord.x, repeatCoord.y));
      result = mix(mix(result, readX, ax), mix(readY, readXY, ax), abs(errY));
    } else if (errX != 0.0) {
      result = mix(result, texture(tex, vec2(repeatCoord.x, clampedCoord.y)), errX);
    } else if (errY != 0.0) {
      result = mix(result, texture(tex, vec2(clampedCoord.x, repeatCoord.y)), errY);
    }
    return result;
  }
  if (repeatX != 0 && errX != 0.0) {
    result = mix(result, texture(tex, vec2(repeatCoord.x, clampedCoord.y)), errX);
  }
  if (repeatY != 0 && errY != 0.0) {
    result = mix(result, texture(tex, vec2(clampedCoord.x, repeatCoord.y)), errY);
  }
  return result;
}
