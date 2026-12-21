// The signed distance to the smoothed elliptical corner, negative inside. The regions match the
// circular corner, except that TS and TE are not unit vectors, so the distances to NS and NE are
// |fs| / |TS| and |fe| / |TE| and are compared squared. Near full smoothness NS and NE nearly
// coincide, and rounding can classify S4 fragments beyond their intersection into S2, so S2 also
// requires q.x <= normalIntersectX. In S1, S3 and S4, C3 mirrors across the corner bisector the C1
// built with the radii swapped, so the implicit equation evaluates it as that C1 at the swapped
// point. Non-antialiased coverage only needs the sign, so the arc and the transition
// curves use their implicit equations. S2 may contain interior points outside the ellipse,
// where both the Sampson distance and the implicit value have the wrong sign, so those
// return -1.0.

highp float tgfxSmoothCornerEllipseDistFillNonAA(highp vec2 q, highp vec2 radii,
                                                 highp vec4 coeffs, highp vec3 arcCoeffs) {
  highp float turnSin = arcCoeffs.x;
  highp float turnCos = arcCoeffs.y;
  highp float rx = radii.x;
  highp float ry = radii.y;
  highp float rxSq = rx * rx;
  highp float rySq = ry * ry;
  highp vec2 transitionStart = coeffs.x * radii;
  highp vec2 step = coeffs.y * radii;
  highp vec2 b2xy = transitionStart - 3.0 * step;
  highp vec2 ps = vec2(b2xy.x - coeffs.z * rx, coeffs.w * ry);
  highp vec2 pe = vec2(coeffs.w * rx, b2xy.y - coeffs.z * ry);
  highp float fs = rx * turnCos * (q.x - ps.x) - ry * turnSin * (q.y - ps.y);
  highp float fe = rx * turnSin * (q.x - pe.x) - ry * turnCos * (q.y - pe.y);
  highp float normalIntersectX =
      rx + (rySq - rxSq) * turnSin * turnCos / ((turnSin + turnCos) * rx);
  if (fs <= 0.0 && fe > 0.0 && q.x <= normalIntersectX) {
    if (q.x <= rx && q.y <= ry) {
      return tgfxSmoothCornerEllipseImplicit(q - radii, radii);
    }
    return -1.0;
  }
  highp float tsLengthSq = rySq + (rxSq - rySq) * turnCos * turnCos;
  highp float teLengthSq = rxSq + rySq - tsLengthSq;
  bool c1 = fs > 0.0 && (fe > 0.0 || fe * fe * tsLengthSq <= fs * fs * teLengthSq);
  highp vec2 axes = c1 ? radii : radii.yx;
  return tgfxSmoothCornerTransitionImplicit(c1 ? q : q.yx, coeffs.x * axes.x, coeffs.y * axes.x,
                                            coeffs.z * axes.x, coeffs.w * axes.y);
}
