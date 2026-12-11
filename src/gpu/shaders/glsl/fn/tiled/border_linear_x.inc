// The linear border fade on the x axis: the seam error weights the transparent border color in.
//@op TiledBorderLinearX
vec4 tgfxTiledBorderLinearX(highp vec4 color, highp float errX) {
  return mix(color, vec4(0.0), min(abs(errX), 1.0));
}
