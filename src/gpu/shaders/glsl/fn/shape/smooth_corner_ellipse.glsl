// The approximate signed distance to an ellipse, negative inside. With f(q) the implicit ellipse
// equation and grad f(q) its gradient, the first-order displacement that lands q on the ellipse is
// d = f(q) / |grad f(q)|, which approaches the true distance as q nears the ellipse.

highp float tgfxSmoothCornerEllipseSampsonDist(highp vec2 q, highp vec2 radii) {
  highp vec2 safeRadii = max(radii, vec2(1e-6));
  highp vec2 offset = q / safeRadii;
  highp float fq = dot(offset, offset) - 1.0;
  highp vec2 grad = 2.0 * offset / safeRadii;
  return fq / max(length(grad), 1e-20);
}

// The signed distance to the smoothed elliptical corner, negative inside. The regions match the
// circular corner, except that TS and TE are not unit vectors, so the distances to NS and NE are
// |fs| / |TS| and |fe| / |TE| and are compared squared. Near full smoothness NS and NE nearly
// coincide, and rounding can classify S4 fragments beyond their intersection into S2, so S2 also
// requires q.x <= normalIntersectX. In S1, S3 and S4, C3 mirrors across the corner bisector the C1
// built with the radii swapped, so the implicit equation evaluates it as that C1 at the swapped
// point. Antialiased coverage only needs accurate distances inside the antialiasing
// ramp, where the Sampson distance is close enough and cheaper than the cubic solver.

//@export
highp float tgfxSmoothCornerEllipseDistFillAA(highp vec2 q, highp vec2 radii, highp vec4 coeffs,
                                              highp vec3 arcCoeffs) {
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
    highp vec2 arcCtrl1 = ps + arcCoeffs.z * vec2(-turnCos, turnSin) * radii;
    highp vec2 arcCtrl2 = pe - arcCoeffs.z * vec2(-turnSin, turnCos) * radii;
    if (q.x <= rx && q.y <= ry) {
      return tgfxSmoothCornerEllipseSampsonDist(q - radii, radii);
    }
    return tgfxSmoothCornerBezierDist2(q, ps, arcCtrl1, arcCtrl2, pe);
  }
  highp float tsLengthSq = rySq + (rxSq - rySq) * turnCos * turnCos;
  highp float teLengthSq = rxSq + rySq - tsLengthSq;
  bool c1 = fs > 0.0 && (fe > 0.0 || fe * fe * tsLengthSq <= fs * fs * teLengthSq);
  highp vec2 b0 = c1 ? vec2(transitionStart.x, 0.0) : pe;
  highp vec2 b1 = c1 ? vec2(transitionStart.x - 2.0 * step.x, 0.0) : vec2(0.0, b2xy.y);
  highp vec2 b2 = c1 ? vec2(b2xy.x, 0.0) : vec2(0.0, transitionStart.y - 2.0 * step.y);
  highp vec2 b3 = c1 ? ps : vec2(0.0, transitionStart.y);
  return tgfxSmoothCornerBezierDist2(q, b0, b1, b2, b3);
}

// The implicit ellipse equation f(q) = (x / radii.x)^2 + (y / radii.y)^2 - 1, negative inside the
// ellipse. The result is not a distance, and only its sign is meaningful.

highp float tgfxSmoothCornerEllipseImplicit(highp vec2 q, highp vec2 radii) {
  highp vec2 safeRadii = max(radii, vec2(1e-6));
  highp vec2 offset = q / safeRadii;
  return dot(offset, offset) - 1.0;
}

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

//@export
highp float tgfxSmoothCornerEllipseDistFillNonAA(highp vec2 q, highp vec2 radii, highp vec4 coeffs,
                                                 highp vec3 arcCoeffs) {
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

// The signed distance to the smoothed elliptical corner, negative inside. The regions match the
// circular corner, except that TS and TE are not unit vectors, so the distances to NS and NE are
// |fs| / |TS| and |fe| / |TE| and are compared squared. Near full smoothness NS and NE nearly
// coincide, and rounding can classify S4 fragments beyond their intersection into S2, so S2 also
// requires q.x <= normalIntersectX. In S1, S3 and S4, C3 mirrors across the corner bisector the C1
// built with the radii swapped, so the implicit equation evaluates it as that C1 at the swapped
// point. A stroke needs accurate distances farther from the contour, so the arc is
// approximated by a cubic Bezier and solved with three Gauss-Newton steps.

//@export
highp float tgfxSmoothCornerEllipseDistStroke(highp vec2 q, highp vec2 radii, highp vec4 coeffs,
                                              highp vec3 arcCoeffs) {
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
    highp vec2 arcCtrl1 = ps + arcCoeffs.z * vec2(-turnCos, turnSin) * radii;
    highp vec2 arcCtrl2 = pe - arcCoeffs.z * vec2(-turnSin, turnCos) * radii;
    return tgfxSmoothCornerBezierDist3(q, ps, arcCtrl1, arcCtrl2, pe);
  }
  highp float tsLengthSq = rySq + (rxSq - rySq) * turnCos * turnCos;
  highp float teLengthSq = rxSq + rySq - tsLengthSq;
  bool c1 = fs > 0.0 && (fe > 0.0 || fe * fe * tsLengthSq <= fs * fs * teLengthSq);
  highp vec2 b0 = c1 ? vec2(transitionStart.x, 0.0) : pe;
  highp vec2 b1 = c1 ? vec2(transitionStart.x - 2.0 * step.x, 0.0) : vec2(0.0, b2xy.y);
  highp vec2 b2 = c1 ? vec2(b2xy.x, 0.0) : vec2(0.0, transitionStart.y - 2.0 * step.y);
  highp vec2 b3 = c1 ? ps : vec2(0.0, transitionStart.y);
  return tgfxSmoothCornerBezierDist3(q, b0, b1, b2, b3);
}

// The signed distance to the smoothed elliptical corner, negative inside. The regions match the
// circular corner, except that TS and TE are not unit vectors, so the distances to NS and NE are
// |fs| / |TS| and |fe| / |TE| and are compared squared. Near full smoothness NS and NE nearly
// coincide, and rounding can classify S4 fragments beyond their intersection into S2, so S2 also
// requires q.x <= normalIntersectX. In S1, S3 and S4, C3 mirrors across the corner bisector the C1
// built with the radii swapped, so the implicit equation evaluates it as that C1 at the swapped
// point. The result also carries the unnormalized contour normal at the nearest point,
// which converting an unscaled distance into the scaled frame of the antialiasing ramp needs.

//@export
highp vec3 tgfxSmoothCornerEllipseDistStrokeNormal(highp vec2 q, highp vec2 radii,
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
    highp vec2 arcCtrl1 = ps + arcCoeffs.z * vec2(-turnCos, turnSin) * radii;
    highp vec2 arcCtrl2 = pe - arcCoeffs.z * vec2(-turnSin, turnCos) * radii;
    return tgfxSmoothCornerBezierDistNormal3(q, ps, arcCtrl1, arcCtrl2, pe);
  }
  highp float tsLengthSq = rySq + (rxSq - rySq) * turnCos * turnCos;
  highp float teLengthSq = rxSq + rySq - tsLengthSq;
  bool c1 = fs > 0.0 && (fe > 0.0 || fe * fe * tsLengthSq <= fs * fs * teLengthSq);
  highp vec2 b0 = c1 ? vec2(transitionStart.x, 0.0) : pe;
  highp vec2 b1 = c1 ? vec2(transitionStart.x - 2.0 * step.x, 0.0) : vec2(0.0, b2xy.y);
  highp vec2 b2 = c1 ? vec2(b2xy.x, 0.0) : vec2(0.0, transitionStart.y - 2.0 * step.y);
  highp vec2 b3 = c1 ? ps : vec2(0.0, transitionStart.y);
  return tgfxSmoothCornerBezierDistNormal3(q, b0, b1, b2, b3);
}
