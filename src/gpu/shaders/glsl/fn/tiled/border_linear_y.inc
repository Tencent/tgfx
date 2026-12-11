// The linear border fade on the y axis: the seam error weights the transparent border color in.
//@op TiledBorderLinearY
vec4 tgfxTiledBorderLinearY(highp vec4 color, highp float errY) {
  return mix(color, vec4(0.0), min(abs(errY), 1.0));
}
