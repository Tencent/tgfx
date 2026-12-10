// The uniform-control-flow form: a single-axis read also happens before the per-pixel branch, so
// every implicit-lod sample stays outside divergent control flow. The repeat flags are uniform call
// arguments, so branching on them does not make the reads non-uniform.
//@op TiledRepeatBlendUniform
vec4 tgfxTiledRepeatBlendUniform(sampler2D tex, highp vec4 color, highp vec2 clampedCoord,
                                 highp vec2 repeatCoord, highp float errX, highp float errY,
                                 int repeatX, int repeatY) {
  vec4 result = color;
  if (repeatX != 0 && repeatY != 0) {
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
  if (repeatX != 0) {
    vec4 readX = texture(tex, vec2(repeatCoord.x, clampedCoord.y));
    if (errX != 0.0) {
      result = mix(result, readX, errX);
    }
  }
  if (repeatY != 0) {
    vec4 readY = texture(tex, vec2(clampedCoord.x, repeatCoord.y));
    if (errY != 0.0) {
      result = mix(result, readY, errY);
    }
  }
  return result;
}
