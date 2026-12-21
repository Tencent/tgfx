// Both taps arrive through the IR sample node so every sampler type shares this blend.
// Single-axis repeat passes a highp seam error. Mipmap weights use the default precision
// when the axis coordinates are computed, before reaching this shared parameter.
//@op TiledBlend2
vec4 tgfxTiledBlend2(vec4 read0, vec4 read1, highp float weight) {
  return mix(read0, read1, weight);
}
