// One axis of the draw-level clamp. The text route emits the clamp only for the modes that use one,
// so the caller skips this step entirely when the axis passes through.
//@op TiledAxisClamp
highp float tgfxTiledAxisClamp(highp float coord, highp float lo, highp float hi) {
  return clamp(coord, lo, hi);
}
