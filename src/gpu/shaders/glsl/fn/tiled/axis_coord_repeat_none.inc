// The plain repeat axis transform, shared by ShaderMode::RepeatNearestNone and
// ShaderMode::RepeatLinearNone: the coordinate math does not depend on the filter, so both modes
// wrap over the subset width with one body.
//@op TiledAxisCoordRepeatNone
highp vec4 tgfxTiledAxisCoordRepeatNone(highp float coord, highp float lo, highp float hi) {
  highp float w = hi - lo;
  highp float d = coord - lo;
  return vec4(mod(d, w) + lo, 0.0, 0.0, 0.0);
}
