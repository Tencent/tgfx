// The ShaderMode::MirrorRepeat axis transform: wraps over the doubled width and mirrors back.
//@op TiledAxisCoordMirrorRepeat
highp vec4 tgfxTiledAxisCoordMirrorRepeat(highp float coord, highp float lo, highp float hi) {
  highp float w = hi - lo;
  highp float d = coord - lo;
  highp float w2 = 2.0 * w;
  highp float m = mod(d, w2);
  highp float o = mix(m, w2 - m, step(w, m));
  return vec4(o + lo, 0.0, 0.0, 0.0);
}
