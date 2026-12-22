// The YUV-to-RGB conversion for a full-range source with an alpha channel: the color matrix and the
// alpha channel's own range normalization, without the range bias. The text route appends the bias
// line only for a limited-range source, so this operator carries one combination.
//@op YUVToRGBFullAlpha
vec4 tgfxYUVToRGBFullAlpha(vec3 yuv, highp mat3 colorXform, float rawAlpha) {
  yuv.yz -= vec2(0.5, 0.5);
  vec3 rgb = clamp(colorXform * yuv, 0.0, 1.0);
  float alpha = (rawAlpha - 16.0 / 255.0) / (219.0 / 255.0 - 1.0 / 255.0);
  alpha = clamp(alpha, 0.0, 1.0);
  return vec4(rgb * alpha, alpha);
}

// The YUV-to-RGB conversion for a full-range opaque source: the color matrix alone. The text route
// appends the bias line only for a limited-range source and writes a unit alpha when the texture
// carries none, so this operator carries one combination and needs no raw alpha.
//@op YUVToRGBFullOpaque
vec4 tgfxYUVToRGBFullOpaque(vec3 yuv, highp mat3 colorXform) {
  yuv.yz -= vec2(0.5, 0.5);
  vec3 rgb = clamp(colorXform * yuv, 0.0, 1.0);
  return vec4(rgb, 1.0);
}

// The YUV-to-RGB conversion for a limited-range source with an alpha channel: the range bias, the
// color matrix, and the alpha channel's own range normalization. The text route appends the bias
// line only for a limited-range source and takes the alpha branch only when the texture carries
// alpha, so this operator carries one combination.
//@op YUVToRGBLimitedAlpha
vec4 tgfxYUVToRGBLimitedAlpha(vec3 yuv, highp mat3 colorXform, float rawAlpha) {
  yuv.x -= (16.0 / 255.0);
  yuv.yz -= vec2(0.5, 0.5);
  vec3 rgb = clamp(colorXform * yuv, 0.0, 1.0);
  float alpha = (rawAlpha - 16.0 / 255.0) / (219.0 / 255.0 - 1.0 / 255.0);
  alpha = clamp(alpha, 0.0, 1.0);
  return vec4(rgb * alpha, alpha);
}

// The YUV-to-RGB conversion for a limited-range opaque source: the range bias and the color
// matrix. The text route appends the bias line only for a limited-range source and writes a unit
// alpha when the texture carries none, so this operator carries one combination and needs no raw
// alpha.
//@op YUVToRGBLimitedOpaque
vec4 tgfxYUVToRGBLimitedOpaque(vec3 yuv, highp mat3 colorXform) {
  yuv.x -= (16.0 / 255.0);
  yuv.yz -= vec2(0.5, 0.5);
  vec3 rgb = clamp(colorXform * yuv, 0.0, 1.0);
  return vec4(rgb, 1.0);
}
