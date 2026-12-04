// The four-tap tiled blend: both axes carry a mipmap seam, the outer mix blends the axis pairs.
// The taps are read through the IR sample node before they arrive, so the blend carries no sampler
// and one body serves every sampler type.
//@function tgfxTiledBlend4
//@op TiledBlend4
//@frag
vec4 tgfxTiledBlend4(highp vec4 read00, highp vec4 read10, highp vec4 read01, highp vec4 read11,
                     highp float weightX, highp float weightY) {
  return mix(mix(read00, read10, weightX), mix(read01, read11, weightX), weightY);
}
