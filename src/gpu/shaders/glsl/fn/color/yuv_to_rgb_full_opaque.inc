// The YUV-to-RGB conversion for a full-range opaque source: the color matrix alone. The text route
// appends the bias line only for a limited-range source and writes a unit alpha when the texture
// carries none, so this operator carries one combination and needs no raw alpha.
#ifndef TGSL_YUV_TO_RGB_FULL_OPAQUE_INCLUDED
#define TGSL_YUV_TO_RGB_FULL_OPAQUE_INCLUDED

//@op YUVToRGBFullOpaque
vec4 tgfxYUVToRGBFullOpaque(highp vec3 yuv, highp mat3 colorXform) {
  yuv.yz -= vec2(0.5, 0.5);
  highp vec3 rgb = clamp(colorXform * yuv, 0.0, 1.0);
  return vec4(rgb, 1.0);
}

#endif  // TGSL_YUV_TO_RGB_FULL_OPAQUE_INCLUDED
