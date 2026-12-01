// The radial-gradient position: the distance from the center.
//@function tgfxRadialGradientT
//@op RadialGradient
//@frag
highp float tgfxRadialGradientT(highp vec2 coord) {
  return length(coord);
}
