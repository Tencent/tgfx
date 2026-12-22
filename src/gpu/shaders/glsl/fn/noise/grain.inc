// The gradient table lookup the grain noise reads: one wrapped cell of the 256x256 gradient
// texture, remapped from [0, 1] to [-1, 1]. The table size is a compile-time constant of
// TextureGrainNoise, so it is spelled here rather than passed as a uniform.
//@op TextureGrainGradient
highp vec4 tgfxTextureGrainGradient(sampler2D gradientSampler, highp vec2 cell) {
  highp vec2 wrapped = mod(cell, 256.0);
  return texture(gradientSampler, (wrapped + vec2(0.5)) / 256.0) * 2.0 - 1.0;
}

// One octave of the grain noise: the bilinear blend of the four gradient cells around a lattice
// point. It reads the gradient table through TextureGrainGradient, so the table sampler travels
// through this operator's parameters.
//@op TextureGrainNoise
highp vec2 tgfxTextureGrainNoise(sampler2D gradientSampler, highp vec2 position,
                                 highp vec2 tableOffset) {
  highp vec2 base = floor(position);
  highp vec2 fraction = fract(position);
  highp vec2 smoothValue = fraction * fraction * (3.0 - 2.0 * fraction);
  highp vec4 g00 = tgfxTextureGrainGradient(gradientSampler, base + tableOffset);
  highp vec4 g10 = tgfxTextureGrainGradient(gradientSampler, base + tableOffset + vec2(1.0, 0.0));
  highp vec4 g01 = tgfxTextureGrainGradient(gradientSampler, base + tableOffset + vec2(0.0, 1.0));
  highp vec4 g11 = tgfxTextureGrainGradient(gradientSampler, base + tableOffset + vec2(1.0, 1.0));
  highp vec2 offsetX = fraction - vec2(1.0, 0.0);
  highp vec2 offsetY = fraction - vec2(0.0, 1.0);
  highp vec2 offsetXY = fraction - vec2(1.0, 1.0);
  highp vec2 bottomLeft = vec2(dot(g00.rg, fraction), dot(g00.ba, fraction));
  highp vec2 bottomRight = vec2(dot(g10.rg, offsetX), dot(g10.ba, offsetX));
  highp vec2 topLeft = vec2(dot(g01.rg, offsetY), dot(g01.ba, offsetY));
  highp vec2 topRight = vec2(dot(g11.rg, offsetXY), dot(g11.ba, offsetXY));
  highp vec2 bottom = mix(bottomLeft, bottomRight, smoothValue.x);
  highp vec2 top = mix(topLeft, topRight, smoothValue.x);
  return mix(bottom, top, smoothValue.y);
}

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
