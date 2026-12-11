// The diamond-gradient position: the Chebyshev distance from the center.
//@op DiamondGradient
highp float tgfxDiamondGradientT(highp vec2 coord) {
  return max(abs(coord.x), abs(coord.y));
}
