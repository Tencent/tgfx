// Approximates erf with the rational form from Hastings (1955), published as Abramowitz & Stegun
// formula 7.1.27 (p. 299).
//   x       the argument
//   return  erf(x), in (-1, 1)
//
// Valid for 0 <= x < inf with a stated error bound of 5e-4. The sign is applied afterwards since
// erf is odd.
highp float tgfxShapeBlurErf(highp float x) {
  highp float ax = abs(x);
  highp float d = 1.0 + ax * (0.278393 + ax * (0.230389 + ax * (0.000972 + ax * 0.078108)));
  highp float d2 = d * d;
  highp float positiveBranch = 1.0 - 1.0 / (d2 * d2);
  return x >= 0.0 ? positiveBranch : -positiveBranch;
}

// Computes the CDF of the Gaussian truncated to +/- 2 and renormalized over that window.
//   u       the sigma-normalized coordinate
//   return  the fraction of the kernel mass below u, in [0, 1]
//
// Writing Phi for the untruncated CDF, Phi(u) = 0.5 * (1 + erf(u / sqrt(2))), the result is
// (Phi(u) - Phi(-2)) / (Phi(2) - Phi(-2)). Sigma is fixed at 1, so the two endpoint terms are
// constants, written as literals in the code: 0.02275013 is Phi(-2), the tail mass cut off at the
// left end, and 0.95449974 is Phi(2) - Phi(-2), the mass kept inside the window; 0.70710678 is
// 1 / sqrt(2).
highp float tgfxShapeBlurCDF(highp float u) {
  if (u <= -2.0) {
    return 0.0;
  }
  if (u >= 2.0) {
    return 1.0;
  }
  return (0.5 * (1.0 + tgfxShapeBlurErf(u * 0.70710678)) - 0.02275013) / 0.95449974;
}

// Computes the closed-form coverage of a rectangle.
//   coord     the sigma-normalized point, relative to the rectangle center
//   halfSize  the sigma-normalized half size on x and y
//   return    the blurred coverage at that point, in [0, 1]
//
// The blurred coverage of a rectangle spanning [x0, x1] x [y0, y1] is the product of one CDF
// difference per axis:
//   C(p) = (CDF(px - x0) - CDF(px - x1)) * (CDF(py - y0) - CDF(py - y1))
// The rectangle is centered at the origin, so x0 = -halfSize.x, x1 = +halfSize.x: the arguments
// below are px - x0 = lo.x and px - x1 = hi.x, and likewise for y.
//@op ShapeBlurRectCoverage
highp float tgfxShapeBlurRectCoverage(highp vec2 coord, highp vec2 halfSize) {
  highp vec2 lo = coord + halfSize;
  highp vec2 hi = coord - halfSize;
  return (tgfxShapeBlurCDF(lo.x) - tgfxShapeBlurCDF(hi.x)) * (tgfxShapeBlurCDF(lo.y) - tgfxShapeBlurCDF(hi.y));
}

// Computes the coverage at a point convolved along one axis alone, bounded by the shape's half
// extent at that point's cross coordinate. "Along" names the axis being convolved and "cross" the
// perpendicular one; the caller decides which shape axis plays each role.
//   alongCoord   the sigma-normalized coordinate on the convolved axis
//   crossCoord   the sigma-normalized coordinate on the perpendicular axis
//   cornerAlong  the sigma-normalized corner semi-axis on the convolved axis
//   cornerCross  the sigma-normalized corner semi-axis on the perpendicular axis
//   halfAlong    the sigma-normalized half size on the convolved axis
//   halfCross    the sigma-normalized half size on the perpendicular axis
//   return       the coverage at that point, in [0, 1]
//
// The shape's half width at cross coordinate c is, with d = |c| - (hc - rc):
//   straight region (d <= 0):  w = ha
//   corner region (d > 0):     w = ha - ra + (ra / rc) * sqrt(rc^2 - d^2)
// and the coverage is CDF(alongCoord + w) - CDF(alongCoord - w). The short names stand for the
// parameters: c = crossCoord, ha = halfAlong, hc = halfCross, ra = cornerAlong, rc = cornerCross.
// In the code, curved is w and delta is min(-d, 0), so the straight region needs no branch:
// delta = 0 makes the sqrt term rc and w collapses to ha.
//
// Callers guarantee cornerAlong <= halfAlong and cornerCross <= halfCross.
highp float tgfxShapeBlurSliceCoverage(highp float alongCoord, highp float crossCoord,
                                    highp float cornerAlong, highp float cornerCross,
                                    highp float halfAlong, highp float halfCross) {
  highp float delta = min(halfCross - cornerCross - abs(crossCoord), 0.0);
  highp float ratio = cornerAlong / max(cornerCross, 1e-6);
  highp float curved = halfAlong - cornerAlong +
                       ratio * sqrt(max(0.0, cornerCross * cornerCross - delta * delta));
  return tgfxShapeBlurCDF(alongCoord + curved) - tgfxShapeBlurCDF(alongCoord - curved);
}

// Computes the coverage of a rounded rectangle with the high quadrature count.
//   coord     the sigma-normalized point, relative to the shape center
//   halfSize  the sigma-normalized half size on x and y
//   corner    the sigma-normalized corner semi-axes on x and y
//   return    the blurred coverage at that point, in [0, 1]
//
// The coverage is a nested integral over the kernel g, with w(y) the shape's half width on the
// slice at y:
//   C(p) = int [ int_{-w(y)}^{+w(y)} g(px - x) dx ] * g(py - y) dy
// The inner integral is closed form (tgfxShapeBlurSliceCoverage). The outer one is a fixed
// midpoint sum over N quadrature points s_i = start + (i + 0.5) * stepSize, where slice_i (the
// code's span) is the inner integral on the slice offset s_i from p, and
// weight_i = exp(-0.5 * s_i^2); the sum is rescaled by the exact window mass:
//   C(p) = [sum_i weight_i * slice_i] * (CDF(end) - CDF(start)) / sum_i weight_i
//
// The quadrature axis follows the smaller coordinate component so the outer interval is more
// likely to span the full kernel window, which lowers the quadrature error. Swapping the axes
// only reorders the two integrals, so the choice affects that error and not the value being
// approximated.
//
// Coverage is always 1 inside the shape inset by the kernel support of 2, so the quadrature can
// be skipped there. Subtracting the corner keeps this box test inside that inset shape.
//
// The count is a compile-time constant, not a parameter: the ES constant-loop rules keep the
// bound a literal, so the low and high counts are two separate functions the caller picks by
// shape.
//@op ShapeBlurRRectCoverageHigh
highp float tgfxShapeBlurRRectCoverageHigh(highp vec2 coord, highp vec2 halfSize,
                                       highp vec2 corner) {
  if (all(lessThan(abs(coord), halfSize - (corner + vec2(2.0))))) {
    return 1.0;
  }

  highp float lo;
  highp float hi;
  bool swapAxes;
  if (abs(coord.x) > abs(coord.y)) {
    lo = coord.y - halfSize.y;
    hi = coord.y + halfSize.y;
    swapAxes = false;
  } else {
    lo = coord.x - halfSize.x;
    hi = coord.x + halfSize.x;
    swapAxes = true;
  }
  highp float start = min(max(-2.0, lo), hi);
  highp float end = min(max(2.0, lo), hi);
  if (start == end) {
    return 0.0;
  }
  highp float stepSize = (end - start) / 8.0;
  highp float s = start + stepSize * 0.5;
  highp float accum = 0.0;
  highp float weightSum = 0.0;
  for (int i = 0; i < 8; i++) {
    highp float weight = exp(-0.5 * s * s);
    highp float span;
    if (swapAxes) {
      span = tgfxShapeBlurSliceCoverage(coord.y, coord.x - s, corner.y, corner.x, halfSize.y,
                                    halfSize.x);
    } else {
      span = tgfxShapeBlurSliceCoverage(coord.x, coord.y - s, corner.x, corner.y, halfSize.x,
                                    halfSize.y);
    }
    accum += span * weight;
    weightSum += weight;
    s += stepSize;
  }
  return accum * (tgfxShapeBlurCDF(end) - tgfxShapeBlurCDF(start)) / weightSum;
}

// Computes the coverage of a rounded rectangle with the low quadrature count.
//   coord     the sigma-normalized point, relative to the shape center
//   halfSize  the sigma-normalized half size on x and y
//   corner    the sigma-normalized corner semi-axes on x and y
//   return    the blurred coverage at that point, in [0, 1]
//
// The coverage is a nested integral over the kernel g, with w(y) the shape's half width on the
// slice at y:
//   C(p) = int [ int_{-w(y)}^{+w(y)} g(px - x) dx ] * g(py - y) dy
// The inner integral is closed form (tgfxShapeBlurSliceCoverage). The outer one is a fixed
// midpoint sum over N quadrature points s_i = start + (i + 0.5) * stepSize, where slice_i (the
// code's span) is the inner integral on the slice offset s_i from p, and
// weight_i = exp(-0.5 * s_i^2); the sum is rescaled by the exact window mass:
//   C(p) = [sum_i weight_i * slice_i] * (CDF(end) - CDF(start)) / sum_i weight_i
//
// The quadrature axis follows the smaller coordinate component so the outer interval is more
// likely to span the full kernel window, which lowers the quadrature error. Swapping the axes
// only reorders the two integrals, so the choice affects that error and not the value being
// approximated.
//
// Coverage is always 1 inside the shape inset by the kernel support of 2, so the quadrature can
// be skipped there. Subtracting the corner keeps this box test inside that inset shape.
//
// The count is a compile-time constant, not a parameter: the ES constant-loop rules keep the
// bound a literal, so the low and high counts are two separate functions the caller picks by
// shape.
//@op ShapeBlurRRectCoverageLow
highp float tgfxShapeBlurRRectCoverageLow(highp vec2 coord, highp vec2 halfSize,
                                      highp vec2 corner) {
  if (all(lessThan(abs(coord), halfSize - (corner + vec2(2.0))))) {
    return 1.0;
  }

  highp float lo;
  highp float hi;
  bool swapAxes;
  if (abs(coord.x) > abs(coord.y)) {
    lo = coord.y - halfSize.y;
    hi = coord.y + halfSize.y;
    swapAxes = false;
  } else {
    lo = coord.x - halfSize.x;
    hi = coord.x + halfSize.x;
    swapAxes = true;
  }
  highp float start = min(max(-2.0, lo), hi);
  highp float end = min(max(2.0, lo), hi);
  if (start == end) {
    return 0.0;
  }
  highp float stepSize = (end - start) / 4.0;
  highp float s = start + stepSize * 0.5;
  highp float accum = 0.0;
  highp float weightSum = 0.0;
  for (int i = 0; i < 4; i++) {
    highp float weight = exp(-0.5 * s * s);
    highp float span;
    if (swapAxes) {
      span = tgfxShapeBlurSliceCoverage(coord.y, coord.x - s, corner.y, corner.x, halfSize.y,
                                    halfSize.x);
    } else {
      span = tgfxShapeBlurSliceCoverage(coord.x, coord.y - s, corner.x, corner.y, halfSize.x,
                                    halfSize.y);
    }
    accum += span * weight;
    weightSum += weight;
    s += stepSize;
  }
  return accum * (tgfxShapeBlurCDF(end) - tgfxShapeBlurCDF(start)) / weightSum;
}
