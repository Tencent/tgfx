// The clamped gradient's boundary fallback: inside the ramp the colorizer's value, outside it
// the border colors, and a fully clamped ramp (t.y < 0) fades to transparent. The result is
// premultiplied and modulated by the input color's alpha, matching the text route's epilogue.
// The branch lives in the function body: the IR route only records the call.
//@op ClampedGradient
vec4 tgfxClampedGradient(vec4 t, vec4 colorized, vec4 inputColor,
                         vec4 leftBorder, vec4 rightBorder) {
  vec4 c = colorized;
  if (t.y < 0.0) {
    c = vec4(0.0);
  } else if (t.x <= 0.0) {
    c = leftBorder;
  } else if (t.x >= 1.0) {
    c = rightBorder;
  }
  c.rgb *= c.a;
  return c * inputColor.a;
}

// The dual-interval gradient color: the threshold picks the scale/bias pair the position rides.
//@op DualGradientColor
vec4 tgfxDualGradientColor(float t, vec4 scale01, vec4 bias01, vec4 scale23, vec4 bias23,
                           highp float threshold) {
  vec4 scale;
  vec4 bias;
  if (t < threshold) {
    scale = scale01;
    bias = bias01;
  } else {
    scale = scale23;
    bias = bias23;
  }
  return t * scale + bias;
}

// The single-interval gradient color: a straight lerp between the two stops.
//@op SingleGradientColor
vec4 tgfxSingleGradientColor(float t, highp vec4 start, highp vec4 end) {
  return (1.0 - t) * start + t * end;
}

// The unrolled binary gradient: one interval search over the packed thresholds, ending in that
// interval's scale/bias pair. Each threshold packs an interval end position; the thresholds beyond
// intervalCount are zero padding, so the reads must be guarded or they would match every t. Past
// the last end the gradient holds the last interval, which is the raster semantics.
//@op UnrolledBinaryGradient
vec4 tgfxUnrolledBinaryGradient(vec4 color, int intervalCount,
                                vec4 scale0_1, vec4 scale2_3,
                                vec4 scale4_5, vec4 scale6_7,
                                vec4 scale8_9, vec4 scale10_11,
                                vec4 scale12_13, vec4 scale14_15,
                                vec4 bias0_1, vec4 bias2_3,
                                vec4 bias4_5, vec4 bias6_7,
                                vec4 bias8_9, vec4 bias10_11,
                                vec4 bias12_13, vec4 bias14_15,
                                highp vec4 thresholds1_7, highp vec4 thresholds9_13) {
  float t = color.x;
  int index = 0;
  if (t >= thresholds1_7.x) {
    index = 1;
  }
  if (intervalCount > 1 && t >= thresholds1_7.y) {
    index = 2;
  }
  if (intervalCount > 2 && t >= thresholds1_7.z) {
    index = 3;
  }
  if (intervalCount > 3 && t >= thresholds1_7.w) {
    index = 4;
  }
  if (intervalCount > 4 && t >= thresholds9_13.x) {
    index = 5;
  }
  if (intervalCount > 5 && t >= thresholds9_13.y) {
    index = 6;
  }
  if (intervalCount > 6 && t >= thresholds9_13.z) {
    index = 7;
  }
  index = min(index, intervalCount - 1);
  vec4 scale = scale0_1;
  vec4 bias = bias0_1;
  if (index == 1) {
    scale = scale2_3;
    bias = bias2_3;
  } else if (index == 2) {
    scale = scale4_5;
    bias = bias4_5;
  } else if (index == 3) {
    scale = scale6_7;
    bias = bias6_7;
  } else if (index == 4) {
    scale = scale8_9;
    bias = bias8_9;
  } else if (index == 5) {
    scale = scale10_11;
    bias = bias10_11;
  } else if (index == 6) {
    scale = scale12_13;
    bias = bias12_13;
  } else if (index == 7) {
    scale = scale14_15;
    bias = bias14_15;
  }
  return vec4(t * scale + bias);
}
