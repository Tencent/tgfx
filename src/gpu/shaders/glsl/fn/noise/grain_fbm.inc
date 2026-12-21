// The three-octave fractal sum the grain displacement reads. The octave weights and scales are
// TextureGrainNoise's compile-time constants (persistence 0.5, octave scale 2.0), so the sum is
// spelled out rather than looped.
//@op TextureGrainFBM
highp vec2 tgfxTextureGrainFBM(sampler2D gradientSampler, highp vec2 position, highp vec2 offset0,
                               highp vec2 offset1, highp vec2 offset2) {
  return 1.0 * tgfxTextureGrainNoise(gradientSampler, position, offset0) +
         0.5 * tgfxTextureGrainNoise(gradientSampler, position * 2.0, offset1) +
         0.25 * tgfxTextureGrainNoise(gradientSampler, position * 4.0, offset2);
}
