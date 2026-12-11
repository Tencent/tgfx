// Complex non-AA rounded-rect (per-corner radii) edge coverage for fills: the corner quadrant picks
// one arc center through the prefix-sum trick and the normalized-space inside-ellipse test is the
// outer coverage. The text route emits the inner arc and inner rect tests only for strokes, so this
// variant carries the outer coverage alone.
#ifndef TGSL_COMPLEX_RRECT_COVERAGE_FILL_INCLUDED
#define TGSL_COMPLEX_RRECT_COVERAGE_FILL_INCLUDED

//@op ComplexRRectCoverageFill

float tgfxComplexRRectCoverageFill(vec2 localCoord, vec4 rectBounds, vec4 xRadii, vec4 yRadii) {
  // Per-corner radii: xR/yR order is [TL, TR, BR, BL]
  highp vec4 cornersX = vec4(rectBounds.x, rectBounds.z, rectBounds.z, rectBounds.x);
  highp vec4 cornersY = vec4(rectBounds.y, rectBounds.y, rectBounds.w, rectBounds.w);
  highp vec4 signsX = vec4(1.0, -1.0, -1.0, 1.0);
  highp vec4 signsY = vec4(1.0, 1.0, -1.0, -1.0);
  highp vec4 dx = (vec4(localCoord.x) - cornersX) * signsX;
  highp vec4 dy = (vec4(localCoord.y) - cornersY) * signsY;
  highp vec4 inBox = step(dx, xRadii) * step(dy, yRadii);
  highp vec4 prefixSum = vec4(0.0, inBox.x, inBox.x + inBox.y, inBox.x + inBox.y + inBox.z);
  inBox *= step(prefixSum, vec4(0.5));
  highp float inAnyCorner = dot(inBox, vec4(1.0));

  highp vec4 arcCentersX = cornersX + signsX * xRadii;
  highp vec4 arcCentersY = cornersY + signsY * yRadii;
  highp vec2 arcCenter = vec2(dot(inBox, arcCentersX), dot(inBox, arcCentersY));
  highp vec2 radii = max(vec2(dot(inBox, xRadii), dot(inBox, yRadii)), vec2(1e-6));

  highp vec2 ellipseOffset = (localCoord - arcCenter) / radii;
  highp float insideEllipse = step(dot(ellipseOffset, ellipseOffset), 1.0);
  return mix(1.0, insideEllipse, inAnyCorner);
}


#endif  // TGSL_COMPLEX_RRECT_COVERAGE_FILL_INCLUDED
