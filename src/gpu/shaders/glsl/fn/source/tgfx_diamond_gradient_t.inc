// The diamond-gradient position: the Chebyshev distance from the center.
//@function tgfxDiamondGradientT
//@op DiamondGradient
//@frag
highp float tgfxDiamondGradientT(highp vec2 coord) {
  return max(abs(coord.x), abs(coord.y));
}
