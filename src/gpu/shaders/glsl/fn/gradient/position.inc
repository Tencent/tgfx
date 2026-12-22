// The conic-gradient position: the angle mapped through bias and scale.
//@op ConicGradient
float tgfxConicGradientT(highp vec2 coord, highp float bias, highp float scale) {
  highp float angle = atan(-coord.y, -coord.x);
  highp float t = ((angle * 0.15915494309180001 + 0.5) + bias) * scale;
  return t;
}

// The diamond-gradient position: the Chebyshev distance from the center.
//@op DiamondGradient
float tgfxDiamondGradientT(highp vec2 coord) {
  highp float t = max(abs(coord.x), abs(coord.y));
  return t;
}

// The linear-gradient position: the ramp adds the epsilon the runtime emission uses to keep the
// first stop off the boundary.
//@op LinearGradient
float tgfxLinearGradientT(highp vec2 coord) {
  highp float t = coord.x + 1.0000000000000001e-05;
  return t;
}

// The radial-gradient position: the distance from the center.
//@op RadialGradient
float tgfxRadialGradientT(highp vec2 coord) {
  highp float t = length(coord);
  return t;
}
