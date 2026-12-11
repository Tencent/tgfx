// The YUV-to-RGB conversion for a limited-range opaque source: the range bias and the color
// matrix. The text route appends the bias line only for a limited-range source and writes a unit
// alpha when the texture carries none, so this operator carries one combination and needs no raw
// alpha.
#ifndef TGSL_YUV_TO_RGB_LIMITED_OPAQUE_INCLUDED
#define TGSL_YUV_TO_RGB_LIMITED_OPAQUE_INCLUDED

//@op YUVToRGBLimitedOpaque
vec4 tgfxYUVToRGBLimitedOpaque(highp vec3 yuv, highp mat3 colorXform) {
  yuv.x -= (16.0 / 255.0);
  yuv.yz -= vec2(0.5, 0.5);
  highp vec3 rgb = clamp(colorXform * yuv, 0.0, 1.0);
  return vec4(rgb, 1.0);
}

#endif  // TGSL_YUV_TO_RGB_LIMITED_OPAQUE_INCLUDED
