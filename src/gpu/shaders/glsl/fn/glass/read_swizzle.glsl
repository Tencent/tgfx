// The channel selection one sampler's format needs, applied to every tap a shared function reads.
// The mode is a call-site int constant: 0 RGBA, 1 RRRA, 2 RGRG, 3 RRRR.
//@export
vec4 tgfxReadSwizzle(vec4 texel, int mode) {
  if (mode == 1) {
    return texel.rrra;
  }
  if (mode == 2) {
    return texel.rgrg;
  }
  if (mode == 3) {
    return texel.rrrr;
  }
  return texel;
}
