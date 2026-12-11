// The repeat seam blend for external (camera and video) samplers with both axes wrapping. It is the
// one tiled step that cannot shed its sampler: it decides on a runtime condition whether to read,
// so the read has to happen inside the function and the parameter names the sampler type.
//@op TiledRepeatBlendExternalBoth
vec4 tgfxTiledRepeatBlendExternalBoth(samplerExternalOES tex, highp vec4 color,
                                      highp vec2 clampedCoord, highp vec2 repeatCoord,
                                      highp float errX, highp float errY) {
  vec4 result = color;
  vec4 readX = texture(tex, vec2(repeatCoord.x, clampedCoord.y));
  vec4 readY = texture(tex, vec2(clampedCoord.x, repeatCoord.y));
  vec4 readXY = texture(tex, vec2(repeatCoord.x, repeatCoord.y));
  if (errX != 0.0 && errY != 0.0) {
    result = mix(mix(result, readX, abs(errX)), mix(readY, readXY, abs(errX)), abs(errY));
  } else if (errX != 0.0) {
    result = mix(result, readX, errX);
  } else if (errY != 0.0) {
    result = mix(result, readY, errY);
  }
  return result;
}
