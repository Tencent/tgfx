// One source tap, read with the sampler's channel selection.
vec4 tgfxGlassRefractionSample(sampler2D sourceSampler, vec2 sourceUV, vec2 uvOffset,
                               int readSwizzle) {
  return tgfxReadSwizzle(texture(sourceSampler, sourceUV + uvOffset), readSwizzle);
}
