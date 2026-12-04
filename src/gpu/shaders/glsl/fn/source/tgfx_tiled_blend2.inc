// The two-tap tiled blend: the mipmap seam mixes the base tap with its mirrored neighbour. The
// taps are read through the IR sample node before they arrive, so the blend carries no sampler and
// one body serves every sampler type.
//@function tgfxTiledBlend2
//@op TiledBlend2
//@frag
vec4 tgfxTiledBlend2(highp vec4 read0, highp vec4 read1, highp float weight) {
  return mix(read0, read1, weight);
}
