
// One shader-tiled texture read as a single call (rectangle samplers): the axis map, the draw-level clamp, the strict
// subset, the mipmap seam taps, the repeat seam blend and the border passes all live here, so a
// processor that reads a tiled texture binds its uniforms and makes this one call. The flags are
// the call site's literals (folded away by every driver); the optional inputs arrive as zero
// values with their presence flag at zero, so the unused math never runs.
//@function tgfxTiledReadRect
//@op TiledReadRect
//@frag
vec4 tgfxTiledReadRect(sampler2DRect tex, highp vec2 texCoord, highp vec4 subset, highp vec4 clampRect,
                   highp vec2 dimensions, highp vec4 strictSubset, int modeX, int modeY,
                   int clampX, int clampY, int repeatX, int repeatY, int borderLinearX,
                   int borderLinearY, int borderNearestX, int borderNearestY, int hasDimensions,
                   int hasStrict) {
  // The unorm normalization: a missing dimension leaves the coordinate unscaled.
  highp vec2 inCoord = hasDimensions != 0 ? texCoord / dimensions : texCoord;
  vec4 axisX = tgfxTiledAxisCoord(inCoord.x, subset.x, subset.z, modeX);
  vec4 axisY = tgfxTiledAxisCoord(inCoord.y, subset.y, subset.w, modeY);
  highp vec2 subsetCoord = vec2(axisX.x, axisY.x);
  highp vec2 clamped = vec2(tgfxTiledAxisClamp(subsetCoord.x, clampRect.x, clampRect.z, clampX),
                            tgfxTiledAxisClamp(subsetCoord.y, clampRect.y, clampRect.w, clampY));
  if (hasStrict != 0) {
    clamped = tgfxClampSubset(clamped, strictSubset);
  }
  highp vec2 scaled = hasDimensions != 0 ? clamped * dimensions : clamped;
  // The mipmap seam (axis mode 2) reads extra taps at the seam centers: the axis result's second
  // lane, clamped like the primary when the axis clamps.
  highp float extraX = axisX.y;
  highp float extraY = axisY.y;
  if (modeX == 2) {
    extraX = tgfxTiledAxisClamp(extraX, clampRect.x, clampRect.z, clampX);
  }
  if (modeY == 2) {
    extraY = tgfxTiledAxisClamp(extraY, clampRect.y, clampRect.w, clampY);
  }
  highp float weightX = axisX.z;
  highp float weightY = axisY.z;
  vec4 color;
  if (modeX == 2 && modeY == 2) {
    highp vec2 tapX = vec2(extraX, clamped.y);
    highp vec2 tapY = vec2(clamped.x, extraY);
    highp vec2 tapXY = vec2(extraX, extraY);
    if (hasDimensions != 0) {
      tapX *= dimensions;
      tapY *= dimensions;
      tapXY *= dimensions;
    }
    color = tgfxTiledSample4Rect(tex, scaled, tapX, tapY, tapXY, weightX, weightY);
  } else if (modeX == 2) {
    highp vec2 tapX = vec2(extraX, clamped.y);
    if (hasDimensions != 0) {
      tapX *= dimensions;
    }
    color = tgfxTiledSample2Rect(tex, scaled, tapX, weightX);
  } else if (modeY == 2) {
    highp vec2 tapY = vec2(clamped.x, extraY);
    if (hasDimensions != 0) {
      tapY *= dimensions;
    }
    color = tgfxTiledSample2Rect(tex, scaled, tapY, weightY);
  } else {
    color = tgfxTiledSample1Rect(tex, scaled);
  }
  // The seam blend and the linear border read the clamp overshoot; the unused axes keep zero.
  highp float errX = subsetCoord.x - clamped.x;
  highp float errY = subsetCoord.y - clamped.y;
  if (repeatX != 0 || repeatY != 0) {
    highp float repeatCoordX =
        repeatX != 0 ? tgfxTiledRepeatCoord(errX, clampRect.x, clampRect.z) : 0.0;
    highp float repeatCoordY =
        repeatY != 0 ? tgfxTiledRepeatCoord(errY, clampRect.y, clampRect.w) : 0.0;
    highp vec2 repeatCoord = vec2(repeatCoordX, repeatCoordY);
    if (hasDimensions != 0) {
      repeatCoord *= dimensions;
    }
    color = tgfxTiledRepeatBlendRect(tex, color, scaled, repeatCoord, errX, errY, repeatX, repeatY);
  }
  if (borderLinearX != 0 || borderLinearY != 0) {
    color = tgfxTiledBorderLinear(color, errX, errY, borderLinearX, borderLinearY);
  }
  if (borderNearestX != 0 || borderNearestY != 0) {
    color = tgfxTiledBorderNearest(color, inCoord, subset, borderNearestX, borderNearestY);
  }
  return color;
}
