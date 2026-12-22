// Complex non-AA rounded-rect (per-corner radii) edge coverage for fills: the corner quadrant picks
// one arc center through the prefix-sum trick and the normalized-space inside-ellipse test is the
// outer coverage. The text route emits the inner arc and inner rect tests only for strokes, so this
// variant carries the outer coverage alone.
//@op ComplexRRectCoverageFill

highp float tgfxComplexRRectCoverageFill(highp vec2 localCoord, highp vec4 rectBounds,
                                         highp vec4 xRadii, highp vec4 yRadii) {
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

// Complex non-AA rounded-rect (per-corner radii) edge coverage for strokes: the outer coverage from
// the prefix-sum corner dispatch, with the inner arc and inner rect tests subtracted from it.
//@op ComplexRRectCoverageStroke

highp float tgfxComplexRRectCoverageStroke(highp vec2 localCoord, highp vec4 rectBounds,
                                           highp vec4 xRadii, highp vec4 yRadii,
                                           highp vec2 strokeWidth) {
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
  highp float outerCoverage = mix(1.0, insideEllipse, inAnyCorner);

  highp vec2 sw = strokeWidth;
  highp vec2 innerRadii = max(radii - 2.0 * sw, vec2(1e-6));
  highp vec2 innerEllipseOffset = (localCoord - arcCenter) / innerRadii;
  highp float insideInnerEllipse = step(dot(innerEllipseOffset, innerEllipseOffset), 1.0);
  highp vec2 center = (rectBounds.xy + rectBounds.zw) * 0.5;
  highp vec2 halfSize = (rectBounds.zw - rectBounds.xy) * 0.5;
  highp vec2 innerHalfSize = halfSize - 2.0 * sw;
  highp vec2 p = abs(localCoord - center);
  highp float insideInnerRect = step(0.0, innerHalfSize.x) * step(0.0, innerHalfSize.y)
                              * step(p.x, innerHalfSize.x) * step(p.y, innerHalfSize.y);
  highp float innerCoverage = mix(insideInnerRect, insideInnerEllipse, inAnyCorner);
  return outerCoverage * (1.0 - innerCoverage);
}
