// The noise-texture row coordinates for the four corners: floorVal packs (floor, floor+1), so the
// yyww swizzle reads the two corner rows of both axes.
highp vec4 tgfxNoiseBcoords(highp vec2 latticeIdx, highp vec4 floorVal) {
  return mod(latticeIdx.xyxy + floorVal.yyww, 256.0);
}

// One corner's noise gradient dot: the packed lattice texel decodes to a gradient in [-1, 1].
float tgfxNoiseGradDot(vec4 lattice, highp vec2 fractVal, highp vec2 offset) {
  return dot((lattice.ga + lattice.rb * 0.00390625) * 2.0 - vec2(1.0), fractVal - offset);
}

// One output channel of one octave: the four corner gradient dots interpolated by the Hermite
// smooth weights. rowY is the noise texture row that channel occupies (0.125 / 0.375 / 0.625 /
// 0.875); the vector subscript stays constant, which the GLSL ES index rules require.
float tgfxNoiseChannel(sampler2D noiseSampler, highp vec4 bcoords, highp vec2 fractVal,
                       vec2 noiseSmooth, float rowY) {
  vec4 lattice = texture(noiseSampler, vec2((bcoords.x + 0.5) / 256.0, rowY));
  float u = tgfxNoiseGradDot(lattice, fractVal, vec2(0.0, 0.0));
  lattice = texture(noiseSampler, vec2((bcoords.y + 0.5) / 256.0, rowY));
  float v = tgfxNoiseGradDot(lattice, fractVal, vec2(1.0, 0.0));
  float a = mix(u, v, noiseSmooth.x);
  lattice = texture(noiseSampler, vec2((bcoords.w + 0.5) / 256.0, rowY));
  v = tgfxNoiseGradDot(lattice, fractVal, vec2(1.0, 1.0));
  lattice = texture(noiseSampler, vec2((bcoords.z + 0.5) / 256.0, rowY));
  u = tgfxNoiseGradDot(lattice, fractVal, vec2(0.0, 1.0));
  float b = mix(u, v, noiseSmooth.x);
  return mix(a, b, noiseSmooth.y);
}

// The per-octave noise lattice position: the frequency scale plus the sub-lattice bias that keeps
// an integer baseFrequency off a lattice point (see the runtime emission's note).
highp vec2 tgfxNoiseCoord(highp vec2 coord, highp vec2 baseFreq) {
  return coord * baseFreq + vec2(0.0078125);
}

// The permutation indices recovered from the [0,1] texture values.
highp vec2 tgfxNoiseLatticeIdx(highp vec2 perm) {
  return floor(perm * 255.0 + 0.5);
}

// One octave's four-channel noise: the lattice position, the permutation and noise reads and the
// per-channel corner interpolation. stitchData wraps the lattice back into the tile; the un-stitched
// form passes vec2(0.0), for which the wrap term is an identity (step(0, x) * 0).
vec4 tgfxNoiseOctave(sampler2D permSampler, sampler2D noiseSampler, highp vec2 noiseVec,
                     highp vec2 stitchData) {
  highp vec4 floorVal;
  floorVal.xy = floor(noiseVec);
  floorVal.zw = floorVal.xy + vec2(1.0);
  highp vec2 fractVal = fract(noiseVec);
  vec2 noiseSmooth = smoothstep(0.0, 1.0, fractVal);
  floorVal -= step(stitchData.xyxy, floorVal) * stitchData.xyxy;
  floorVal = mod(floorVal, 256.0);
  highp float permX = texture(permSampler, vec2((floorVal.x + 0.5) / 256.0, 0.5)).r;
  highp float permZ = texture(permSampler, vec2((floorVal.z + 0.5) / 256.0, 0.5)).r;
  highp vec2 latticeIdx = tgfxNoiseLatticeIdx(vec2(permX, permZ));
  highp vec4 bcoords = tgfxNoiseBcoords(latticeIdx, floorVal);
  vec4 noiseResult;
  noiseResult.x = tgfxNoiseChannel(noiseSampler, bcoords, fractVal, noiseSmooth, 0.125);
  noiseResult.y = tgfxNoiseChannel(noiseSampler, bcoords, fractVal, noiseSmooth, 0.375);
  noiseResult.z = tgfxNoiseChannel(noiseSampler, bcoords, fractVal, noiseSmooth, 0.625);
  noiseResult.w = tgfxNoiseChannel(noiseSampler, bcoords, fractVal, noiseSmooth, 0.875);
  return noiseResult;
}

// The final noise color: clamped, then premultiplied with its fourth channel as alpha.
vec4 tgfxNoisePremul(vec4 color) {
  vec4 c = clamp(color, 0.0, 1.0);
  return vec4(c.rgb * c.aaa, c.a);
}

// The Perlin noise kernel for fractal noise without tile stitching: the octave loop over the shared
// per-octave noise, the accumulation and the remap to half coverage. The text route appends the
// stitch math and the turbulence abs() only for the forms that need them, so this variant carries
// neither.
//@op PerlinNoiseFractal
vec4 tgfxPerlinNoiseFractal(sampler2D permSampler, sampler2D noiseSampler, highp vec2 texCoord,
                            highp vec2 baseFrequency, int numOctaves) {
  highp vec2 noiseVec = tgfxNoiseCoord(texCoord, baseFrequency);
  vec4 color = vec4(0.0);
  float ratio = 1.0;
  // PerlinNoiseShader::MAX_OCTAVES is 255. The dynamic break still exits at numOctaves, so this
  // keeps the constant bound GLSL ES needs without truncating every request above eight octaves.
  for (int octave = 0; octave < 255; ++octave) {
    if (octave >= numOctaves) {
      break;
    }
    vec4 noiseResult = tgfxNoiseOctave(permSampler, noiseSampler, noiseVec, vec2(0.0));
    color += noiseResult * ratio;
    noiseVec *= 2.0;
    ratio *= 0.5;
  }
  color = color * 0.5 + 0.5;
  return tgfxNoisePremul(color);
}

// The Perlin noise kernel for fractal noise with tile stitching: the octave loop wraps the lattice
// coordinates back into the tile and doubles the stitch data each octave. The text route appends
// that math only for the stitched form, so this variant carries it.
//@op PerlinNoiseFractalStitch
vec4 tgfxPerlinNoiseFractalStitch(sampler2D permSampler, sampler2D noiseSampler,
                                  highp vec2 texCoord, highp vec2 baseFrequency,
                                  highp vec2 stitchData, int numOctaves) {
  highp vec2 noiseVec = tgfxNoiseCoord(texCoord, baseFrequency);
  vec4 color = vec4(0.0);
  float ratio = 1.0;
  for (int octave = 0; octave < 255; ++octave) {
    if (octave >= numOctaves) {
      break;
    }
    vec4 noiseResult = tgfxNoiseOctave(permSampler, noiseSampler, noiseVec, stitchData);
    color += noiseResult * ratio;
    noiseVec *= 2.0;
    ratio *= 0.5;
    stitchData *= 2.0;
  }
  color = color * 0.5 + 0.5;
  return tgfxNoisePremul(color);
}

// The Perlin noise kernel for turbulence without tile stitching: each octave contributes the
// absolute value of its noise, and the result skips the fractal form's remap to half coverage. The
// text route appends the abs() only for the turbulence form, so this variant carries it.
//@op PerlinNoiseTurbulence
vec4 tgfxPerlinNoiseTurbulence(sampler2D permSampler, sampler2D noiseSampler, highp vec2 texCoord,
                               highp vec2 baseFrequency, int numOctaves) {
  highp vec2 noiseVec = tgfxNoiseCoord(texCoord, baseFrequency);
  vec4 color = vec4(0.0);
  float ratio = 1.0;
  for (int octave = 0; octave < 255; ++octave) {
    if (octave >= numOctaves) {
      break;
    }
    vec4 noiseResult = tgfxNoiseOctave(permSampler, noiseSampler, noiseVec, vec2(0.0));
    color += abs(noiseResult) * ratio;
    noiseVec *= 2.0;
    ratio *= 0.5;
  }
  return tgfxNoisePremul(color);
}

// The Perlin noise kernel for turbulence with tile stitching: each octave contributes the absolute
// value of its noise and wraps the lattice coordinates back into the tile. The text route appends
// the abs() and the stitch math only for the forms that need them, so this variant carries both.
//@op PerlinNoiseTurbulenceStitch
vec4 tgfxPerlinNoiseTurbulenceStitch(sampler2D permSampler, sampler2D noiseSampler,
                                     highp vec2 texCoord, highp vec2 baseFrequency,
                                     highp vec2 stitchData, int numOctaves) {
  highp vec2 noiseVec = tgfxNoiseCoord(texCoord, baseFrequency);
  vec4 color = vec4(0.0);
  float ratio = 1.0;
  for (int octave = 0; octave < 255; ++octave) {
    if (octave >= numOctaves) {
      break;
    }
    vec4 noiseResult = tgfxNoiseOctave(permSampler, noiseSampler, noiseVec, stitchData);
    color += abs(noiseResult) * ratio;
    noiseVec *= 2.0;
    ratio *= 0.5;
    stitchData *= 2.0;
  }
  return tgfxNoisePremul(color);
}
