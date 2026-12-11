// The repeat seam blend for external (camera and video) samplers. It is the one tiled step that
// cannot shed its sampler: it decides on a runtime condition whether to read, so the read has to
// happen inside the function and the parameter names the sampler type. WebGPU samples before the
// per-pixel branch, so its implicit-lod read stays in uniform control flow.
//@op TiledRepeatBlendExternal
vec4 tgfxTiledRepeatBlendExternal(samplerExternalOES tex, highp vec4 color, highp vec2 clampedCoord,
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
#ifdef WEBGPU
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
#else
  if (repeatX != 0 && errX != 0.0) {
    result = mix(result, texture(tex, vec2(repeatCoord.x, clampedCoord.y)), errX);
  }
  if (repeatY != 0 && errY != 0.0) {
    result = mix(result, texture(tex, vec2(clampedCoord.x, repeatCoord.y)), errY);
  }
#endif
  return result;
}
