// The diamond-gradient position: the Chebyshev distance from the center.
//@op DiamondGradient
float tgfxDiamondGradientT(highp vec2 coord) {
  highp float t = max(abs(coord.x), abs(coord.y));
  return t;
}
