// The linear border fade on both axes: each seam error weights the transparent border color in.
//@op TiledBorderLinearBoth
vec4 tgfxTiledBorderLinearBoth(vec4 color, highp float errX, highp float errY) {
  vec4 result = mix(color, vec4(0.0), min(abs(errX), 1.0));
  return mix(result, vec4(0.0), min(abs(errY), 1.0));
}

// The linear border fade on the x axis: the seam error weights the transparent border color in.
//@op TiledBorderLinearX
vec4 tgfxTiledBorderLinearX(vec4 color, highp float errX) {
  return mix(color, vec4(0.0), min(abs(errX), 1.0));
}

// The linear border fade on the y axis: the seam error weights the transparent border color in.
//@op TiledBorderLinearY
vec4 tgfxTiledBorderLinearY(vec4 color, highp float errY) {
  return mix(color, vec4(0.0), min(abs(errY), 1.0));
}
