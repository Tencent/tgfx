// The repeat seam blend for rectangle samplers with both axes wrapping.
//@op TiledRepeatBlendRectBoth
vec4 tgfxTiledRepeatBlendRectBoth(sampler2DRect tex, highp vec4 color, highp vec2 clampedCoord,
                                  highp vec2 repeatCoord, highp float errX, highp float errY) {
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
