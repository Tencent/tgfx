// The subset clamp that precedes a texture read.
//@op
highp vec2 ClampSubset(highp vec2 coord, highp vec4 subset) {
  return clamp(coord, subset.xy, subset.zw);
}
