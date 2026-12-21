// The mipmap-seam repeat axis transform, shared by ShaderMode::RepeatNearestMipmap and
// ShaderMode::RepeatLinearMipmap: wraps over the doubled width and also returns the mirrored
// partner coordinate and the weight that blends the two taps.
//@op TiledAxisCoordRepeatMipmap
highp vec4 tgfxTiledAxisCoordRepeatMipmap(highp float coord, highp float lo, highp float hi) {
  highp float w = hi - lo;
  highp float d = coord - lo;
  highp float w2 = 2.0 * w;
  highp float m = mod(d, w2);
  highp float o = mix(m, w2 - m, step(w, m));
  highp float hw = w / 2.0;
  highp float n = mod(d - hw, w2);
  highp float weight = clamp(mix(n, w2 - n, step(w, n)) - hw + 0.5, 0.0, 1.0);
  return vec4(o + lo, w - o + lo, weight, 0.0);
}
