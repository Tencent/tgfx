// The ShaderMode::RepeatLinearNone axis transform: plain repeat wraps over the subset width.
//@op TiledAxisCoordRepeatLinearNone
vec4 tgfxTiledAxisCoordRepeatLinearNone(highp float coord, highp float lo, highp float hi) {
  highp float w = hi - lo;
  highp float d = coord - lo;
  return vec4(mod(d, w) + lo, 0.0, 0.0, 0.0);
}
