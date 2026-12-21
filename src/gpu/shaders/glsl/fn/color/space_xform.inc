// The FP-tree entry for the color-space transform: the chain function's math with every input as a
// call argument, so a whole-program IR call can reach it. The body stays a single forward, so the
// transfer and gamut math keeps exactly one implementation.
//@op ColorSpaceXform
vec4 tgfxColorSpaceXform(vec4 color, int flags, vec4 srcTF0,
                         vec4 srcTF1, int srcTFType, highp vec4 srcOOTF,
                         highp mat3 colorXform, highp vec4 dstOOTF,
                         vec4 dstTF0, vec4 dstTF1, int dstTFType) {
  return tgfxApplyColorSpaceXform(color, flags, srcTF0, srcTF1, srcTFType, srcOOTF, colorXform,
                                   dstOOTF, dstTF0, dstTF1, dstTFType);
}
