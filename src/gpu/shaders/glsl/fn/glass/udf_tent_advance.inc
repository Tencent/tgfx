// Advances the merged tent walk's pair index and side sign after one positive-weight tap.
//@op GlassUDFTentAdvance
vec2 tgfxGlassUDFTentAdvance(float j, float k, float s) {
  if (j > 0.0) {
    if (s < 0.0) {
      k += 2.0;
    }
    s = -s;
  }
  return vec2(k, s);
}
