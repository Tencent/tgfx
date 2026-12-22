// Both taps arrive through the IR sample node so every sampler type shares this blend.
// Single-axis repeat passes a highp seam error. Mipmap weights use the default precision
// when the axis coordinates are computed, before reaching this shared parameter.
//@op TiledBlend2
vec4 tgfxTiledBlend2(vec4 read0, vec4 read1, highp float weight) {
  return mix(read0, read1, weight);
}

// The four-tap tiled blend: both axes carry a mipmap seam, the outer mix blends the axis pairs.
// The taps are read through the IR sample node before they arrive, so the blend carries no sampler
// and one body serves every sampler type.
//@op TiledBlend4
vec4 tgfxTiledBlend4(vec4 read00, vec4 read10, vec4 read01, vec4 read11,
                     float weightX, float weightY) {
  return mix(mix(read00, read10, weightX), mix(read01, read11, weightX), weightY);
}
