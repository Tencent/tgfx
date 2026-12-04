// The linear border fade: the seam error weights the transparent border color in.
//@function tgfxTiledBorderLinear
//@op TiledBorderLinear
//@frag
vec4 tgfxTiledBorderLinear(highp vec4 color, highp float errX, highp float errY, int onX,
                           int onY) {
  vec4 result = color;
  if (onX != 0) {
    result = mix(result, vec4(0.0), min(abs(errX), 1.0));
  }
  if (onY != 0) {
    result = mix(result, vec4(0.0), min(abs(errY), 1.0));
  }
  return result;
}
