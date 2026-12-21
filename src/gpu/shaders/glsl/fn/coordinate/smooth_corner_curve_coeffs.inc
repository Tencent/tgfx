// The smooth-corner contour coefficients with unit radius, computed once per vertex so no fragment
// repeats the trigonometry: x is transitionStart, the distance from the vertex to B0 of C1 along
// the x axis; y is step, the control-point spacing; z and w are arcOffsetAlong and arcOffsetCross,
// the offsets from B2 of C1 to PS.
//@op SmoothCornerCurveCoeffs
//@vert

highp vec4 tgfxSmoothCornerCurveCoeffs(highp float smoothness) {
  highp float s = clamp(smoothness, 0.0, 1.0);
  highp float turnAngle = 3.14159265359 * 0.25 * s;
  highp float turnSin = sin(turnAngle);
  highp float turnCos = cos(turnAngle);
  highp float tanTurn = tan(turnAngle);
  highp float start = 1.0 + s;
  highp float arcOffsetAlong = tan(turnAngle * 0.5) * turnCos;
  highp float step = (s + turnSin - arcOffsetAlong) / 3.0;
  highp float arcOffsetCross = arcOffsetAlong * tanTurn;
  return vec4(start, step, arcOffsetAlong, arcOffsetCross);
}
