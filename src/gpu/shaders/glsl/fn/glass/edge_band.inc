// The edge-light band floor. Both geometry paths read it, so retuning it changes the SDF and the
// UDF path together.
float tgfxGlassEdgeBand(highp float bandLayerPixels) {
  return max(1.0, bandLayerPixels);
}
