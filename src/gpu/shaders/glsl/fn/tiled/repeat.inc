
// The repeat seam blend with both axes wrapping: the extra taps land on the mirrored edge, so a zero
// error keeps the base tap. The three neighbours are read before the per-pixel branches, exactly as
// the text route emitted them for the two-axis case. The reads arrive as values: the caller samples
// them through the IR sample node, so this operator carries no sampler and one body serves a 2D, a
// rectangle and an external texture.
//@op TiledRepeatBlendBoth
vec4 tgfxTiledRepeatBlendBoth(vec4 color, vec4 readX, vec4 readY,
                              vec4 readXY, highp float errX, highp float errY) {
  vec4 result = color;
  if (errX != 0.0 && errY != 0.0) {
    result = mix(mix(result, readX, abs(errX)), mix(readY, readXY, abs(errX)), abs(errY));
  } else if (errX != 0.0) {
    result = mix(result, readX, errX);
  } else if (errY != 0.0) {
    result = mix(result, readY, errY);
  }
  return result;
}

// The repeat seam's far-edge coordinate: the error's sign picks the edge the mirrored tap lands
// on. It lives in a function because the IR has no select expression.
//@op TiledRepeatCoord
highp float tgfxTiledRepeatCoord(highp float err, highp float lo, highp float hi) {
  return err > 0.0 ? lo : hi;
}
