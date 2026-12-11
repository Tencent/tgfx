// The gradient table lookup the grain noise reads: one wrapped cell of the 256x256 gradient
// texture, remapped from [0, 1] to [-1, 1]. The table size is a compile-time constant of
// TextureGrainNoise, so it is spelled here rather than passed as a uniform.
//@op TextureGrainGradient
vec4 tgfxTextureGrainGradient(sampler2D gradientSampler, vec2 cell) {
  vec2 wrapped = mod(cell, 256.0);
  return texture(gradientSampler, (wrapped + vec2(0.5)) / 256.0) * 2.0 - 1.0;
}
