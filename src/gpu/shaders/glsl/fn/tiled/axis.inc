// One axis of the draw-level clamp. The text route emits the clamp only for the modes that use one,
// so the caller skips this step entirely when the axis passes through.
//@op
highp float TiledAxisClamp(highp float coord, highp float lo, highp float hi) {
  return clamp(coord, lo, hi);
}

// The ShaderMode::MirrorRepeat axis transform: wraps over the doubled width and mirrors back.
//@op
highp vec4 TiledAxisCoordMirrorRepeat(highp float coord, highp float lo, highp float hi) {
  highp float w = hi - lo;
  highp float d = coord - lo;
  highp float w2 = 2.0 * w;
  highp float m = mod(d, w2);
  highp float o = mix(m, w2 - m, step(w, m));
  return vec4(o + lo, 0.0, 0.0, 0.0);
}

// The axis transform for the modes that need none: None, Clamp, ClampToBorderNearest and
// ClampToBorderLinear pass the coordinate through, because the clamp arithmetic or the border pass
// owns it. Every axis transform returns (subsetCoord, extraCoord, weight, 0); only the mipmap seam
// modes fill the last two.
//@op
highp vec4 TiledAxisCoordPassThrough(highp float coord) {
  return vec4(coord, 0.0, 0.0, 0.0);
}

// The mipmap-seam repeat axis transform, shared by ShaderMode::RepeatNearestMipmap and
// ShaderMode::RepeatLinearMipmap: wraps over the doubled width and also returns the mirrored
// partner coordinate and the weight that blends the two taps.
//@op
highp vec4 TiledAxisCoordRepeatMipmap(highp float coord, highp float lo, highp float hi) {
  highp float w = hi - lo;
  highp float d = coord - lo;
  highp float w2 = 2.0 * w;
  highp float m = mod(d, w2);
  highp float o = mix(m, w2 - m, step(w, m));
  highp float hw = w / 2.0;
  highp float n = mod(d - hw, w2);
  float weight = clamp(mix(n, w2 - n, step(w, n)) - hw + 0.5, 0.0, 1.0);
  return vec4(o + lo, w - o + lo, weight, 0.0);
}

// The plain repeat axis transform, shared by ShaderMode::RepeatNearestNone and
// ShaderMode::RepeatLinearNone: the coordinate math does not depend on the filter, so both modes
// wrap over the subset width with one body.
//@op
highp vec4 TiledAxisCoordRepeatNone(highp float coord, highp float lo, highp float hi) {
  highp float w = hi - lo;
  highp float d = coord - lo;
  return vec4(mod(d, w) + lo, 0.0, 0.0, 0.0);
}
