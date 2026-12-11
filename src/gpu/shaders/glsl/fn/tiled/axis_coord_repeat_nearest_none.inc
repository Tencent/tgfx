// The ShaderMode::RepeatNearestNone axis transform: plain repeat wraps over the subset width.
//@op TiledAxisCoordRepeatNearestNone
vec4 tgfxTiledAxisCoordRepeatNearestNone(highp float coord, highp float lo, highp float hi) {
  highp float w = hi - lo;
  highp float d = coord - lo;
  return vec4(mod(d, w) + lo, 0.0, 0.0, 0.0);
}
