// The texture read every consumer spells. Call sites clamp the coordinate to their draw and strict
// subsets before the read, and keep their swizzle (a channel access, not math) and their multi-plane
// orchestration on their own side.
//@function tgfxTextureSample
vec4 tgfxTextureSample(sampler2D tex, highp vec2 coord, int readSwizzle) {
  vec4 color = texture(tex, coord);
  if (readSwizzle == 1) {
    return color.rrrr;
  }
  if (readSwizzle == 2) {
    return color.rrra;
  }
  if (readSwizzle == 3) {
    return color.rgrg;
  }
  if (readSwizzle == 4) {
    return color.aaaa;
  }
  if (readSwizzle == 5) {
    return color.bgra;
  }
  return color;
}
