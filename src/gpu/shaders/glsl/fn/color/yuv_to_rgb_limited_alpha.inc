// The YUV-to-RGB conversion for a limited-range source with an alpha channel: the range bias, the
// color matrix, and the alpha channel's own range normalization. The text route appends the bias
// line only for a limited-range source and takes the alpha branch only when the texture carries
// alpha, so this operator carries one combination.
#ifndef TGSL_YUV_TO_RGB_LIMITED_ALPHA_INCLUDED
#define TGSL_YUV_TO_RGB_LIMITED_ALPHA_INCLUDED

//@op YUVToRGBLimitedAlpha
vec4 tgfxYUVToRGBLimitedAlpha(highp vec3 yuv, highp mat3 colorXform, highp float rawAlpha) {
  yuv.x -= (16.0 / 255.0);
  yuv.yz -= vec2(0.5, 0.5);
  highp vec3 rgb = clamp(colorXform * yuv, 0.0, 1.0);
  highp float alpha = clamp((rawAlpha - 16.0 / 255.0) / (219.0 / 255.0 - 1.0 / 255.0), 0.0, 1.0);
  return vec4(rgb * alpha, alpha);
}

#endif  // TGSL_YUV_TO_RGB_LIMITED_ALPHA_INCLUDED
