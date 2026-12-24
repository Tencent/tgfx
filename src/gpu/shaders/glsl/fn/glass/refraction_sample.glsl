// One source tap, read with the sampler's channel selection.
//@export
vec4 tgfxGlassRefractionSample(sampler2D sourceSampler, vec2 sourceUV, vec2 uvOffset,
                               int readSwizzle) {
  return tgfxReadSwizzle(texture(sourceSampler, sourceUV + uvOffset), readSwizzle);
}

// The chromatic split: red and blue sample at the dispersed offsets, green and alpha at the base.
//@export
vec4 tgfxGlassRefractionSampleDispersion(sampler2D sourceSampler, vec2 sourceUV, vec2 uvOffset,
                                         highp float dispersion, int readSwizzle) {
  vec2 uvR = sourceUV + uvOffset * (1.0 + dispersion);
  vec2 uvG = sourceUV + uvOffset;
  vec2 uvB = sourceUV + uvOffset * (1.0 - dispersion);
  vec4 srcG = tgfxReadSwizzle(texture(sourceSampler, uvG), readSwizzle);
  vec3 finalColor;
  finalColor.r = tgfxReadSwizzle(texture(sourceSampler, uvR), readSwizzle).r;
  finalColor.g = srcG.g;
  finalColor.b = tgfxReadSwizzle(texture(sourceSampler, uvB), readSwizzle).b;
  return vec4(finalColor, srcG.a);
}
