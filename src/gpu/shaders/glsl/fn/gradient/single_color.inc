// The single-interval gradient color: a straight lerp between the two stops.
//@op SingleGradientColor
vec4 tgfxSingleGradientColor(float t, highp vec4 start, highp vec4 end) {
  return (1.0 - t) * start + t * end;
}
