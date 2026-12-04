
// The RGBAAA combine: a texture whose alpha plane lives at an offset carries two reads, and the
// color premultiplies by the alpha plane's red channel. Both reads clamp into range first, so a
// texture that stores unclamped values cannot leak them into the premultiplied output.
//@function tgfxRGBAAACombine
//@op RGBAAACombine
//@frag
vec4 tgfxRGBAAACombine(vec4 color, vec4 alpha) {
  vec4 clampedColor = clamp(color, vec4(0.0), vec4(1.0));
  vec4 clampedAlpha = clamp(alpha, vec4(0.0), vec4(1.0));
  highp float alphaR = clampedAlpha.r;
  return vec4(clampedColor.rgb * alphaR, alphaR);
}
