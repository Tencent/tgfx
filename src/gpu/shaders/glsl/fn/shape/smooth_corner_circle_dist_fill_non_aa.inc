// The signed distance to the smoothed circular corner, negative inside. The corner contour runs
// from the x-axis edge toward the y-axis edge as the incoming transition curve C1, the retained
// arc C2 and the outgoing transition curve C3. PS and PE are the ends of C2, TS and TE the tangents
// there and NS and NE the normals, so fs = -dot(q - PS, TS) and fe = -dot(q - PE, TE) are positive
// when q lies behind NS or NE along the direction of travel. S1 and S3 contain C1 and C3, S2
// contains C2 and S4 contains no contour segment. Near full smoothness NS and NE nearly coincide,
// and rounding can classify S4 fragments beyond the circle center into S2, so S2 also requires
// q.x <= radius. In S2 the nearest point on C2 lies along the radial direction, which makes the
// distance exact and cheap. In S1, S3 and S4 the implicit equation evaluates C3 as C1 at the
// swapped point, since C1 and C3 mirror each other across y = x. Non-antialiased coverage only needs the inside/outside sign, so the transition
// curves use their implicit equations instead of a distance.

highp float tgfxSmoothCornerCircleDistFillNonAA(highp vec2 q, highp float radius,
                                                highp vec4 coeffs, highp vec3 arcCoeffs) {
  highp float turnSin = arcCoeffs.x;
  highp float turnCos = arcCoeffs.y;
  highp float transitionStart = coeffs.x * radius;
  highp float step = coeffs.y * radius;
  highp float b2x = transitionStart - 3.0 * step;
  highp vec2 ps = vec2(b2x - coeffs.z * radius, coeffs.w * radius);
  highp vec2 pe = ps.yx;
  highp float fs = turnCos * (q.x - ps.x) - turnSin * (q.y - ps.y);
  highp float fe = turnSin * (q.x - pe.x) - turnCos * (q.y - pe.y);
  if (fs <= 0.0 && fe > 0.0 && q.x <= radius) {
    highp vec2 arcDir = q - vec2(radius);
    return length(arcDir) - radius;
  }
  bool c1 = fs > 0.0 && (fe > 0.0 || q.x >= q.y);
  return tgfxSmoothCornerTransitionImplicit(c1 ? q : q.yx, transitionStart, step,
                                            coeffs.z * radius, coeffs.w * radius);
}
