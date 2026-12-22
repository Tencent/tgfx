// The unpremultiplied color a text atlas texel carries: rgb over alpha, clamped, alpha forced to
// one. This is the exact arithmetic the emit site used to spell, kept as one named value.
//@op TextColorUnpremul
vec4 tgfxTextColorUnpremul(vec4 texel) {
  return clamp(vec4(texel.rgb / texel.a, 1.0), 0.0, 1.0);
}

// The coverage a text atlas texel carries: its alpha, broadcast to all four channels. The
// unpremultiplied color is a separate operator because the alpha-only form never reads it.
//@op TextCoverageFromAlpha
vec4 tgfxTextCoverageFromAlpha(vec4 texel) {
  return vec4(texel.a);
}
