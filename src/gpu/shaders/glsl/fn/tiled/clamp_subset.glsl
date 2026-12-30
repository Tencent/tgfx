// The subset clamp that precedes a texture read.
//@op
highp vec2 ClampSubset(highp vec2 coord, highp vec4 subset) {
  return clamp(coord, subset.xy, subset.zw);
}

// Nearest filtering covers every texel touched by the pixel-space subset.
//@op
//@vert
highp vec4 RoundOutSubset(highp vec4 bounds) {
  return vec4(floor(bounds.xy), ceil(bounds.zw));
}
