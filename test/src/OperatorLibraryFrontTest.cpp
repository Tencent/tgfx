/////////////////////////////////////////////////////////////////////////////////////////////////
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except
//  in compliance with the License. You may obtain a copy of the License at
//      https://opensource.org/licenses/BSD-3-Clause
//
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
//  KIND, either express or implied. See the License for the specific language governing
//  permissions and limitations under the license.
/////////////////////////////////////////////////////////////////////////////////////////////////

#include <algorithm>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include "gpu/glslfront/GlslFront.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/ir/ProgramIRValidation.h"
#include "gtest/gtest.h"
#include "utils/ProjectPath.h"

namespace tgfx {

// Every operator function the shader library carries (src/gpu/shaders/glsl/fn) is a piece of GLSL
// a runtime effect may call, so each one has to lower through the runtime front end. The test
// concatenates them all into one fragment stage and calls each in turn with stand-in arguments:
// a function only lowers when it is called, since the front end inlines calls.
static const char* const kOperatorFiles[] = {
    "src/gpu/shaders/glsl/fn/blend/clear.inc",
    "src/gpu/shaders/glsl/fn/blend/color.inc",
    "src/gpu/shaders/glsl/fn/blend/color_burn.inc",
    "src/gpu/shaders/glsl/fn/blend/color_dodge.inc",
    "src/gpu/shaders/glsl/fn/blend/darken.inc",
    "src/gpu/shaders/glsl/fn/blend/difference.inc",
    "src/gpu/shaders/glsl/fn/blend/dst.inc",
    "src/gpu/shaders/glsl/fn/blend/dst_atop.inc",
    "src/gpu/shaders/glsl/fn/blend/dst_in.inc",
    "src/gpu/shaders/glsl/fn/blend/dst_out.inc",
    "src/gpu/shaders/glsl/fn/blend/dst_over.inc",
    "src/gpu/shaders/glsl/fn/blend/exclusion.inc",
    "src/gpu/shaders/glsl/fn/blend/hard_light.inc",
    "src/gpu/shaders/glsl/fn/blend/hsl_luminance.inc",
    "src/gpu/shaders/glsl/fn/blend/hsl_saturation.inc",
    "src/gpu/shaders/glsl/fn/blend/hsl_set_luminance.inc",
    "src/gpu/shaders/glsl/fn/blend/hsl_set_saturation.inc",
    "src/gpu/shaders/glsl/fn/blend/hue.inc",
    "src/gpu/shaders/glsl/fn/blend/lighten.inc",
    "src/gpu/shaders/glsl/fn/blend/luminosity.inc",
    "src/gpu/shaders/glsl/fn/blend/modulate.inc",
    "src/gpu/shaders/glsl/fn/blend/multiply.inc",
    "src/gpu/shaders/glsl/fn/blend/overlay.inc",
    "src/gpu/shaders/glsl/fn/blend/plus_darker.inc",
    "src/gpu/shaders/glsl/fn/blend/plus_lighter.inc",
    "src/gpu/shaders/glsl/fn/blend/saturation.inc",
    "src/gpu/shaders/glsl/fn/blend/screen.inc",
    "src/gpu/shaders/glsl/fn/blend/soft_light.inc",
    "src/gpu/shaders/glsl/fn/blend/src.inc",
    "src/gpu/shaders/glsl/fn/blend/src_atop.inc",
    "src/gpu/shaders/glsl/fn/blend/src_in.inc",
    "src/gpu/shaders/glsl/fn/blend/src_out.inc",
    "src/gpu/shaders/glsl/fn/blend/src_over.inc",
    "src/gpu/shaders/glsl/fn/blend/xor.inc",
    "src/gpu/shaders/glsl/fn/blur/kernel_weight.inc",
    "src/gpu/shaders/glsl/fn/blur/kernel_weight_2.inc",
    "src/gpu/shaders/glsl/fn/color/alpha_modulate.inc",
    "src/gpu/shaders/glsl/fn/color/alpha_threshold.inc",
    "src/gpu/shaders/glsl/fn/color/luma.inc",
    "src/gpu/shaders/glsl/fn/color/matrix.inc",
    "src/gpu/shaders/glsl/fn/color/mul_alpha.inc",
    "src/gpu/shaders/glsl/fn/color/rgbaaa_combine.inc",
    "src/gpu/shaders/glsl/fn/color/space_xform.inc",
    "src/gpu/shaders/glsl/fn/color/space_xform_chain.inc",
    "src/gpu/shaders/glsl/fn/color/transfer_tf.inc",
    "src/gpu/shaders/glsl/fn/color/yuv_to_rgb_full_alpha.inc",
    "src/gpu/shaders/glsl/fn/color/yuv_to_rgb_full_opaque.inc",
    "src/gpu/shaders/glsl/fn/color/yuv_to_rgb_limited_alpha.inc",
    "src/gpu/shaders/glsl/fn/color/yuv_to_rgb_limited_opaque.inc",
    "src/gpu/shaders/glsl/fn/coordinate/device_coord.inc",
    "src/gpu/shaders/glsl/fn/coordinate/smooth_corner_arc_coeffs.inc",
    "src/gpu/shaders/glsl/fn/coordinate/smooth_corner_curve_coeffs.inc",
    "src/gpu/shaders/glsl/fn/coordinate/transform_position.inc",
    "src/gpu/shaders/glsl/fn/glass/edge_band.inc",
    "src/gpu/shaders/glsl/fn/glass/edge_band_weight.inc",
    "src/gpu/shaders/glsl/fn/glass/face_light.inc",
    "src/gpu/shaders/glsl/fn/glass/read_swizzle.inc",
    "src/gpu/shaders/glsl/fn/glass/refraction_offset_sdf.inc",
    "src/gpu/shaders/glsl/fn/glass/refraction_offset_udf.inc",
    "src/gpu/shaders/glsl/fn/glass/refraction_sample.inc",
    "src/gpu/shaders/glsl/fn/glass/refraction_sample_dispersion.inc",
    "src/gpu/shaders/glsl/fn/glass/refraction_sdf_dispersion_light.inc",
    "src/gpu/shaders/glsl/fn/glass/refraction_sdf_dispersion_no_light.inc",
    "src/gpu/shaders/glsl/fn/glass/refraction_sdf_plain_light.inc",
    "src/gpu/shaders/glsl/fn/glass/refraction_sdf_plain_no_light.inc",
    "src/gpu/shaders/glsl/fn/glass/refraction_udf_dispersion_light.inc",
    "src/gpu/shaders/glsl/fn/glass/refraction_udf_dispersion_no_light.inc",
    "src/gpu/shaders/glsl/fn/glass/refraction_udf_plain_light.inc",
    "src/gpu/shaders/glsl/fn/glass/refraction_udf_plain_no_light.inc",
    "src/gpu/shaders/glsl/fn/glass/sdf_ellipse.inc",
    "src/gpu/shaders/glsl/fn/glass/sdf_ellipse_no_edge_light.inc",
    "src/gpu/shaders/glsl/fn/glass/sdf_rounded.inc",
    "src/gpu/shaders/glsl/fn/glass/sdf_rounded_no_edge_light.inc",
    "src/gpu/shaders/glsl/fn/glass/udf_geometry.inc",
    "src/gpu/shaders/glsl/fn/glass/udf_geometry_no_edge_light.inc",
    "src/gpu/shaders/glsl/fn/glass/udf_tent_advance.inc",
    "src/gpu/shaders/glsl/fn/glass/udf_tent_contribution_alpha.inc",
    "src/gpu/shaders/glsl/fn/glass/udf_tent_contribution_packed.inc",
    "src/gpu/shaders/glsl/fn/glass/udf_tent_pack_edge_light.inc",
    "src/gpu/shaders/glsl/fn/glass/udf_tent_pack_fine.inc",
    "src/gpu/shaders/glsl/fn/glass/udf_tent_tap.inc",
    "src/gpu/shaders/glsl/fn/gradient/clamped.inc",
    "src/gpu/shaders/glsl/fn/gradient/conic_t.inc",
    "src/gpu/shaders/glsl/fn/gradient/diamond_t.inc",
    "src/gpu/shaders/glsl/fn/gradient/dual_color.inc",
    "src/gpu/shaders/glsl/fn/gradient/linear_t.inc",
    "src/gpu/shaders/glsl/fn/gradient/radial_t.inc",
    "src/gpu/shaders/glsl/fn/gradient/single_color.inc",
    "src/gpu/shaders/glsl/fn/gradient/unrolled_binary.inc",
    "src/gpu/shaders/glsl/fn/math/mix.inc",
    "src/gpu/shaders/glsl/fn/math/pow.inc",
    "src/gpu/shaders/glsl/fn/math/smooth_step.inc",
    "src/gpu/shaders/glsl/fn/noise/bcoords.inc",
    "src/gpu/shaders/glsl/fn/noise/channel.inc",
    "src/gpu/shaders/glsl/fn/noise/coord.inc",
    "src/gpu/shaders/glsl/fn/noise/grad_dot.inc",
    "src/gpu/shaders/glsl/fn/noise/grain_fbm.inc",
    "src/gpu/shaders/glsl/fn/noise/grain_gradient.inc",
    "src/gpu/shaders/glsl/fn/noise/grain_noise.inc",
    "src/gpu/shaders/glsl/fn/noise/lattice_idx.inc",
    "src/gpu/shaders/glsl/fn/noise/octave.inc",
    "src/gpu/shaders/glsl/fn/noise/perlin_fractal.inc",
    "src/gpu/shaders/glsl/fn/noise/perlin_fractal_stitch.inc",
    "src/gpu/shaders/glsl/fn/noise/perlin_turbulence.inc",
    "src/gpu/shaders/glsl/fn/noise/perlin_turbulence_stitch.inc",
    "src/gpu/shaders/glsl/fn/noise/premul.inc",
    "src/gpu/shaders/glsl/fn/shape/blur_cdf.inc",
    "src/gpu/shaders/glsl/fn/shape/blur_erf.inc",
    "src/gpu/shaders/glsl/fn/shape/blur_rect.inc",
    "src/gpu/shaders/glsl/fn/shape/blur_rrect_high.inc",
    "src/gpu/shaders/glsl/fn/shape/blur_rrect_low.inc",
    "src/gpu/shaders/glsl/fn/shape/blur_slice.inc",
    "src/gpu/shaders/glsl/fn/shape/mask_coverage.inc",
    "src/gpu/shaders/glsl/fn/shape/mask_rect_sdf.inc",
    "src/gpu/shaders/glsl/fn/shape/mask_rrect_sdf.inc",
    "src/gpu/shaders/glsl/fn/shape/rect_effect.inc",
    "src/gpu/shaders/glsl/fn/shape/rrect_effect.inc",
    "src/gpu/shaders/glsl/fn/shape/smooth_corner_bezier_dist_2.inc",
    "src/gpu/shaders/glsl/fn/shape/smooth_corner_bezier_dist_3.inc",
    "src/gpu/shaders/glsl/fn/shape/smooth_corner_bezier_dist_normal_3.inc",
    "src/gpu/shaders/glsl/fn/shape/smooth_corner_bezier_step.inc",
    "src/gpu/shaders/glsl/fn/shape/smooth_corner_circle_dist_fill_aa.inc",
    "src/gpu/shaders/glsl/fn/shape/smooth_corner_circle_dist_fill_non_aa.inc",
    "src/gpu/shaders/glsl/fn/shape/smooth_corner_circle_dist_stroke.inc",
    "src/gpu/shaders/glsl/fn/shape/smooth_corner_circle_dist_stroke_normal.inc",
    "src/gpu/shaders/glsl/fn/shape/smooth_corner_ellipse_dist_fill_aa.inc",
    "src/gpu/shaders/glsl/fn/shape/smooth_corner_ellipse_dist_fill_non_aa.inc",
    "src/gpu/shaders/glsl/fn/shape/smooth_corner_ellipse_dist_stroke.inc",
    "src/gpu/shaders/glsl/fn/shape/smooth_corner_ellipse_dist_stroke_normal.inc",
    "src/gpu/shaders/glsl/fn/shape/smooth_corner_ellipse_implicit.inc",
    "src/gpu/shaders/glsl/fn/shape/smooth_corner_ellipse_sampson.inc",
    "src/gpu/shaders/glsl/fn/shape/smooth_corner_region.inc",
    "src/gpu/shaders/glsl/fn/shape/smooth_corner_transition_implicit.inc",
    "src/gpu/shaders/glsl/fn/text/color_unpremul.inc",
    "src/gpu/shaders/glsl/fn/text/coverage_from_alpha.inc",
    "src/gpu/shaders/glsl/fn/tiled/axis_clamp.inc",
    "src/gpu/shaders/glsl/fn/tiled/axis_coord_mirror_repeat.inc",
    "src/gpu/shaders/glsl/fn/tiled/axis_coord_pass_through.inc",
    "src/gpu/shaders/glsl/fn/tiled/axis_coord_repeat_mipmap.inc",
    "src/gpu/shaders/glsl/fn/tiled/axis_coord_repeat_none.inc",
    "src/gpu/shaders/glsl/fn/tiled/blend2.inc",
    "src/gpu/shaders/glsl/fn/tiled/blend4.inc",
    "src/gpu/shaders/glsl/fn/tiled/border_linear_both.inc",
    "src/gpu/shaders/glsl/fn/tiled/border_linear_x.inc",
    "src/gpu/shaders/glsl/fn/tiled/border_linear_y.inc",
    "src/gpu/shaders/glsl/fn/tiled/border_nearest_both.inc",
    "src/gpu/shaders/glsl/fn/tiled/border_nearest_x.inc",
    "src/gpu/shaders/glsl/fn/tiled/border_nearest_y.inc",
    "src/gpu/shaders/glsl/fn/tiled/clamp_subset.inc",
    "src/gpu/shaders/glsl/fn/tiled/repeat_blend_both.inc",
    "src/gpu/shaders/glsl/fn/tiled/repeat_coord.inc",
};

struct OperatorCall {
  const char* name;
  const char* call;
};

// One call per operator, with arguments of the types its parameters take.
static const OperatorCall kOperatorCalls[] = {
    {"tgfxBlendClear",
     "acc += tgfxBlendClear(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxBlendColor",
     "acc += tgfxBlendColor(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxBlendColorBurn",
     "acc += tgfxBlendColorBurn(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxBlendColorDodge",
     "acc += tgfxBlendColorDodge(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxBlendDarken",
     "acc += tgfxBlendDarken(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxBlendDifference",
     "acc += tgfxBlendDifference(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxBlendDst",
     "acc += tgfxBlendDst(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxBlendDstATop",
     "acc += tgfxBlendDstATop(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxBlendDstIn",
     "acc += tgfxBlendDstIn(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxBlendDstOut",
     "acc += tgfxBlendDstOut(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxBlendDstOver",
     "acc += tgfxBlendDstOver(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxBlendExclusion",
     "acc += tgfxBlendExclusion(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxBlendHardLight",
     "acc += tgfxBlendHardLight(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxLuminance", "acc.x += tgfxLuminance(vec3(vertexColor, 0.0));"},
    {"tgfxSaturation", "acc.x += tgfxSaturation(vec3(vertexColor, 0.0));"},
    {"tgfxSetLuminance",
     "acc.xyz += tgfxSetLuminance(vec3(vertexColor, 0.0), vertexColor.x, vec3(vertexColor, 0.0));"},
    {"tgfxSetSaturation",
     "acc.xyz += tgfxSetSaturation(vec3(vertexColor, 0.0), vec3(vertexColor, 0.0));"},
    {"tgfxBlendHue",
     "acc += tgfxBlendHue(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxBlendLighten",
     "acc += tgfxBlendLighten(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxBlendLuminosity",
     "acc += tgfxBlendLuminosity(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxBlendModulate",
     "acc += tgfxBlendModulate(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxBlendMultiply",
     "acc += tgfxBlendMultiply(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxBlendOverlay",
     "acc += tgfxBlendOverlay(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxBlendPlusDarker",
     "acc += tgfxBlendPlusDarker(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxBlendPlusLighter",
     "acc += tgfxBlendPlusLighter(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxBlendSaturation",
     "acc += tgfxBlendSaturation(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxBlendScreen",
     "acc += tgfxBlendScreen(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxBlendSoftLight",
     "acc += tgfxBlendSoftLight(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxBlendSrc",
     "acc += tgfxBlendSrc(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxBlendSrcATop",
     "acc += tgfxBlendSrcATop(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxBlendSrcIn",
     "acc += tgfxBlendSrcIn(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxBlendSrcOut",
     "acc += tgfxBlendSrcOut(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxBlendSrcOver",
     "acc += tgfxBlendSrcOver(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxBlendXor",
     "acc += tgfxBlendXor(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxKernelWeight",
     "acc.x += tgfxKernelWeight(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vertexColor.x, 1);"},
    {"tgfxKernelWeight2",
     "acc.x += tgfxKernelWeight2(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vertexColor.x);"},
    {"tgfxAlphaModulate",
     "acc += tgfxAlphaModulate(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxApplyAlphaThreshold",
     "acc += tgfxApplyAlphaThreshold(vec4(vertexColor, 0.0, 1.0), vertexColor.x);"},
    {"tgfxApplyLuma",
     "acc += tgfxApplyLuma(vec4(vertexColor, 0.0, 1.0), vertexColor.x, vertexColor.x, "
     "vertexColor.x);"},
    {"tgfxApplyColorMatrix",
     "acc += tgfxApplyColorMatrix(vec4(vertexColor, 0.0, 1.0), mat4(1.0), vec4(vertexColor, 0.0, "
     "1.0));"},
    {"tgfxMulAlpha",
     "acc += tgfxMulAlpha(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxRGBAAACombine",
     "acc += tgfxRGBAAACombine(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxColorSpaceXform",
     "acc += tgfxColorSpaceXform(vec4(vertexColor, 0.0, 1.0), 1, vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), 1, vec4(vertexColor, 0.0, 1.0), mat3(1.0), vec4(vertexColor, "
     "0.0, 1.0), vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), 1);"},
    {"tgfxApplyColorSpaceXform",
     "acc += tgfxApplyColorSpaceXform(vec4(vertexColor, 0.0, 1.0), 1, vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), 1, vec4(vertexColor, 0.0, 1.0), mat3(1.0), vec4(vertexColor, "
     "0.0, 1.0), vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), 1);"},
    {"tgfxTransferTF",
     "acc.xyz += tgfxTransferTF(vec3(vertexColor, 0.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), 1);"},
    {"tgfxYUVToRGBFullAlpha",
     "acc += tgfxYUVToRGBFullAlpha(vec3(vertexColor, 0.0), mat3(1.0), vertexColor.x);"},
    {"tgfxYUVToRGBFullOpaque", "acc += tgfxYUVToRGBFullOpaque(vec3(vertexColor, 0.0), mat3(1.0));"},
    {"tgfxYUVToRGBLimitedAlpha",
     "acc += tgfxYUVToRGBLimitedAlpha(vec3(vertexColor, 0.0), mat3(1.0), vertexColor.x);"},
    {"tgfxYUVToRGBLimitedOpaque",
     "acc += tgfxYUVToRGBLimitedOpaque(vec3(vertexColor, 0.0), mat3(1.0));"},
    {"tgfxDeviceCoord", "acc.xy += tgfxDeviceCoord(mat3(1.0), vertexColor);"},
    {"tgfxSmoothCornerArcCoeffs", "acc.xyz += tgfxSmoothCornerArcCoeffs(vertexColor.x);"},
    {"tgfxSmoothCornerCurveCoeffs", "acc += tgfxSmoothCornerCurveCoeffs(vertexColor.x);"},
    {"tgfxTransformPosition",
     "acc.xy += tgfxTransformPosition(mat3(1.0), vertexColor, vertexColor);"},
    {"tgfxGlassEdgeBand", "acc.x += tgfxGlassEdgeBand(vertexColor.x);"},
    {"tgfxGlassEdgeBandWeight", "acc.x += tgfxGlassEdgeBandWeight(vertexColor.x, vertexColor.x);"},
    {"tgfxGlassFaceLight", "acc.x += tgfxGlassFaceLight(vertexColor, vertexColor);"},
    {"tgfxReadSwizzle", "acc += tgfxReadSwizzle(vec4(vertexColor, 0.0, 1.0), 1);"},
    {"tgfxGlassRefractionOffsetSDF",
     "acc.xy += tgfxGlassRefractionOffsetSDF(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, "
     "1.0), vertexColor);"},
    {"tgfxGlassRefractionOffsetUDF",
     "acc.xy += tgfxGlassRefractionOffsetUDF(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, "
     "1.0), vertexColor);"},
    {"tgfxGlassRefractionSample",
     "acc += tgfxGlassRefractionSample(sTexture, vertexColor, vertexColor, 1);"},
    {"tgfxGlassRefractionSampleDispersion",
     "acc += tgfxGlassRefractionSampleDispersion(sTexture, vertexColor, vertexColor, "
     "vertexColor.x, 1);"},
    {"tgfxGlassRefractionSDFDispersionLight",
     "acc += tgfxGlassRefractionSDFDispersionLight(sTexture, vertexColor, vec4(vertexColor, 0.0, "
     "1.0), vec4(vertexColor, 0.0, 1.0), vertexColor, vec4(vertexColor, 0.0, 1.0), 1);"},
    {"tgfxGlassRefractionSDFDispersionNoLight",
     "acc += tgfxGlassRefractionSDFDispersionNoLight(sTexture, vertexColor, vec4(vertexColor, 0.0, "
     "1.0), vec4(vertexColor, 0.0, 1.0), vertexColor, 1);"},
    {"tgfxGlassRefractionSDFPlainLight",
     "acc += tgfxGlassRefractionSDFPlainLight(sTexture, vertexColor, vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vertexColor, vec4(vertexColor, 0.0, 1.0), 1);"},
    {"tgfxGlassRefractionSDFPlainNoLight",
     "acc += tgfxGlassRefractionSDFPlainNoLight(sTexture, vertexColor, vec4(vertexColor, 0.0, "
     "1.0), vec4(vertexColor, 0.0, 1.0), vertexColor, 1);"},
    {"tgfxGlassRefractionUDFDispersionLight",
     "acc += tgfxGlassRefractionUDFDispersionLight(sTexture, vertexColor, vec4(vertexColor, 0.0, "
     "1.0), vec4(vertexColor, 0.0, 1.0), vertexColor, vec4(vertexColor, 0.0, 1.0), 1);"},
    {"tgfxGlassRefractionUDFDispersionNoLight",
     "acc += tgfxGlassRefractionUDFDispersionNoLight(sTexture, vertexColor, vec4(vertexColor, 0.0, "
     "1.0), vec4(vertexColor, 0.0, 1.0), vertexColor, 1);"},
    {"tgfxGlassRefractionUDFPlainLight",
     "acc += tgfxGlassRefractionUDFPlainLight(sTexture, vertexColor, vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vertexColor, vec4(vertexColor, 0.0, 1.0), 1);"},
    {"tgfxGlassRefractionUDFPlainNoLight",
     "acc += tgfxGlassRefractionUDFPlainNoLight(sTexture, vertexColor, vec4(vertexColor, 0.0, "
     "1.0), vec4(vertexColor, 0.0, 1.0), vertexColor, 1);"},
    {"tgfxGlassSFDEllipse",
     "acc += tgfxGlassSFDEllipse(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vertexColor);"},
    {"tgfxGlassSFDEllipseNoEdgeLight",
     "acc += tgfxGlassSFDEllipseNoEdgeLight(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, "
     "1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxGlassSDFRounded",
     "acc += tgfxGlassSDFRounded(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vertexColor);"},
    {"tgfxGlassSDFRoundedNoEdgeLight",
     "acc += tgfxGlassSDFRoundedNoEdgeLight(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, "
     "1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxGlassUDFGeometry",
     "acc += tgfxGlassUDFGeometry(sTexture, sTexture, vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vertexColor, vec4(vertexColor, 0.0, 1.0), vertexColor.x, vertexColor, 1, 1);"},
    {"tgfxGlassUDFGeometryNoEdgeLight",
     "acc += tgfxGlassUDFGeometryNoEdgeLight(sTexture, vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vertexColor.x, vertexColor, 1);"},
    {"tgfxGlassUDFTentAdvance",
     "acc.xy += tgfxGlassUDFTentAdvance(vertexColor.x, vertexColor.x, vertexColor.x);"},
    {"tgfxGlassUDFTentContributionAlpha",
     "acc.x += tgfxGlassUDFTentContributionAlpha(vec4(vertexColor, 0.0, 1.0), vertexColor.x);"},
    {"tgfxGlassUDFTentContributionPacked",
     "acc.x += tgfxGlassUDFTentContributionPacked(vec4(vertexColor, 0.0, 1.0), vertexColor.x);"},
    {"tgfxGlassUDFTentPackEdgeLight", "acc += tgfxGlassUDFTentPackEdgeLight(vertexColor.x);"},
    {"tgfxGlassUDFTentPackFine", "acc += tgfxGlassUDFTentPackFine(vertexColor.x);"},
    {"tgfxGlassUDFTentTap",
     "acc.xy += tgfxGlassUDFTentTap(vertexColor.x, vertexColor.x, vertexColor.x, vertexColor.x);"},
    {"tgfxClampedGradient",
     "acc += tgfxClampedGradient(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxConicGradientT",
     "acc.x += tgfxConicGradientT(vertexColor, vertexColor.x, vertexColor.x);"},
    {"tgfxDiamondGradientT", "acc.x += tgfxDiamondGradientT(vertexColor);"},
    {"tgfxDualGradientColor",
     "acc += tgfxDualGradientColor(vertexColor.x, vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, "
     "0.0, 1.0), vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), vertexColor.x);"},
    {"tgfxLinearGradientT", "acc.x += tgfxLinearGradientT(vertexColor);"},
    {"tgfxRadialGradientT", "acc.x += tgfxRadialGradientT(vertexColor);"},
    {"tgfxSingleGradientColor",
     "acc += tgfxSingleGradientColor(vertexColor.x, vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, "
     "0.0, 1.0));"},
    {"tgfxUnrolledBinaryGradient",
     "acc += tgfxUnrolledBinaryGradient(vec4(vertexColor, 0.0, 1.0), 1, vec4(vertexColor, 0.0, "
     "1.0), vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxMix",
     "acc.xyz += tgfxMix(vec3(vertexColor, 0.0), vec3(vertexColor, 0.0), vertexColor.x);"},
    {"tgfxPow", "acc.x += tgfxPow(vertexColor.x, vertexColor.x);"},
    {"tgfxSmoothStep", "acc.x += tgfxSmoothStep(vertexColor.x, vertexColor.x, vertexColor.x);"},
    {"tgfxNoiseBcoords", "acc += tgfxNoiseBcoords(vertexColor, vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxNoiseChannel",
     "acc.x += tgfxNoiseChannel(sTexture, vec4(vertexColor, 0.0, 1.0), vertexColor, vertexColor, "
     "vertexColor.x);"},
    {"tgfxNoiseCoord", "acc.xy += tgfxNoiseCoord(vertexColor, vertexColor);"},
    {"tgfxNoiseGradDot",
     "acc.x += tgfxNoiseGradDot(vec4(vertexColor, 0.0, 1.0), vertexColor, vertexColor);"},
    {"tgfxTextureGrainFBM",
     "acc.xy += tgfxTextureGrainFBM(sTexture, vertexColor, vertexColor, vertexColor, "
     "vertexColor);"},
    {"tgfxTextureGrainGradient", "acc += tgfxTextureGrainGradient(sTexture, vertexColor);"},
    {"tgfxTextureGrainNoise",
     "acc.xy += tgfxTextureGrainNoise(sTexture, vertexColor, vertexColor);"},
    {"tgfxNoiseLatticeIdx", "acc.xy += tgfxNoiseLatticeIdx(vertexColor);"},
    {"tgfxNoiseOctave", "acc += tgfxNoiseOctave(sTexture, sTexture, vertexColor, vertexColor);"},
    {"tgfxPerlinNoiseFractal",
     "acc += tgfxPerlinNoiseFractal(sTexture, sTexture, vertexColor, vertexColor, 1);"},
    {"tgfxPerlinNoiseFractalStitch",
     "acc += tgfxPerlinNoiseFractalStitch(sTexture, sTexture, vertexColor, vertexColor, "
     "vertexColor, 1);"},
    {"tgfxPerlinNoiseTurbulence",
     "acc += tgfxPerlinNoiseTurbulence(sTexture, sTexture, vertexColor, vertexColor, 1);"},
    {"tgfxPerlinNoiseTurbulenceStitch",
     "acc += tgfxPerlinNoiseTurbulenceStitch(sTexture, sTexture, vertexColor, vertexColor, "
     "vertexColor, 1);"},
    {"tgfxNoisePremul", "acc += tgfxNoisePremul(vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxShapeBlurCDF", "acc.x += tgfxShapeBlurCDF(vertexColor.x);"},
    {"tgfxShapeBlurErf", "acc.x += tgfxShapeBlurErf(vertexColor.x);"},
    {"tgfxShapeBlurRectCoverage", "acc.x += tgfxShapeBlurRectCoverage(vertexColor, vertexColor);"},
    {"tgfxShapeBlurRRectCoverageHigh",
     "acc.x += tgfxShapeBlurRRectCoverageHigh(vertexColor, vertexColor, vertexColor);"},
    {"tgfxShapeBlurRRectCoverageLow",
     "acc.x += tgfxShapeBlurRRectCoverageLow(vertexColor, vertexColor, vertexColor);"},
    {"tgfxShapeBlurSliceCoverage",
     "acc.x += tgfxShapeBlurSliceCoverage(vertexColor.x, vertexColor.x, vertexColor.x, "
     "vertexColor.x, vertexColor.x, vertexColor.x);"},
    {"tgfxShapeMaskCoverage", "acc.x += tgfxShapeMaskCoverage(vertexColor.x);"},
    {"tgfxShapeMaskRectSDF", "acc.x += tgfxShapeMaskRectSDF(vertexColor, vertexColor);"},
    {"tgfxShapeMaskRRectSDF",
     "acc.x += tgfxShapeMaskRRectSDF(vertexColor, vertexColor, vertexColor);"},
    {"tgfxRectEffect",
     "acc += tgfxRectEffect(vec4(vertexColor, 0.0, 1.0), vertexColor, vec4(vertexColor, 0.0, 1.0), "
     "vertexColor.x, mat3(1.0));"},
    {"tgfxRRectEffect",
     "acc += tgfxRRectEffect(vec4(vertexColor, 0.0, 1.0), vertexColor, vec4(vertexColor, 0.0, "
     "1.0), vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), vertexColor.x, mat3(1.0));"},
    {"tgfxSmoothCornerBezierDist2",
     "acc.x += tgfxSmoothCornerBezierDist2(vertexColor, vertexColor, vertexColor, vertexColor, "
     "vertexColor);"},
    {"tgfxSmoothCornerBezierDist3",
     "acc.x += tgfxSmoothCornerBezierDist3(vertexColor, vertexColor, vertexColor, vertexColor, "
     "vertexColor);"},
    {"tgfxSmoothCornerBezierDistNormal3",
     "acc.xyz += tgfxSmoothCornerBezierDistNormal3(vertexColor, vertexColor, vertexColor, "
     "vertexColor, vertexColor);"},
    {"tgfxSmoothCornerBezierStep",
     "acc.x += tgfxSmoothCornerBezierStep(vertexColor.x, vertexColor, vertexColor, vertexColor, "
     "vertexColor);"},
    {"tgfxSmoothCornerCircleDistFillAA",
     "acc.x += tgfxSmoothCornerCircleDistFillAA(vertexColor, vertexColor.x, vec4(vertexColor, 0.0, "
     "1.0), vec3(vertexColor, 0.0));"},
    {"tgfxSmoothCornerCircleDistFillNonAA",
     "acc.x += tgfxSmoothCornerCircleDistFillNonAA(vertexColor, vertexColor.x, vec4(vertexColor, "
     "0.0, 1.0), vec3(vertexColor, 0.0));"},
    {"tgfxSmoothCornerCircleDistStroke",
     "acc.x += tgfxSmoothCornerCircleDistStroke(vertexColor, vertexColor.x, vec4(vertexColor, 0.0, "
     "1.0), vec3(vertexColor, 0.0));"},
    {"tgfxSmoothCornerCircleDistStrokeNormal",
     "acc.xyz += tgfxSmoothCornerCircleDistStrokeNormal(vertexColor, vertexColor.x, "
     "vec4(vertexColor, 0.0, 1.0), vec3(vertexColor, 0.0));"},
    {"tgfxSmoothCornerEllipseDistFillAA",
     "acc.x += tgfxSmoothCornerEllipseDistFillAA(vertexColor, vertexColor, vec4(vertexColor, 0.0, "
     "1.0), vec3(vertexColor, 0.0));"},
    {"tgfxSmoothCornerEllipseDistFillNonAA",
     "acc.x += tgfxSmoothCornerEllipseDistFillNonAA(vertexColor, vertexColor, vec4(vertexColor, "
     "0.0, 1.0), vec3(vertexColor, 0.0));"},
    {"tgfxSmoothCornerEllipseDistStroke",
     "acc.x += tgfxSmoothCornerEllipseDistStroke(vertexColor, vertexColor, vec4(vertexColor, 0.0, "
     "1.0), vec3(vertexColor, 0.0));"},
    {"tgfxSmoothCornerEllipseDistStrokeNormal",
     "acc.xyz += tgfxSmoothCornerEllipseDistStrokeNormal(vertexColor, vertexColor, "
     "vec4(vertexColor, 0.0, 1.0), vec3(vertexColor, 0.0));"},
    {"tgfxSmoothCornerEllipseImplicit",
     "acc.x += tgfxSmoothCornerEllipseImplicit(vertexColor, vertexColor);"},
    {"tgfxSmoothCornerEllipseSampsonDist",
     "acc.x += tgfxSmoothCornerEllipseSampsonDist(vertexColor, vertexColor);"},
    {"tgfxSmoothCornerRegionAt",
     "TgfxSmoothCornerRegion probed = tgfxSmoothCornerRegionAt(vertexColor, vec4(vertexColor, 0.0, "
     "1.0), vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, "
     "1.0)); acc.x += probed.dx.x;"},
    {"tgfxSmoothCornerTransitionImplicit",
     "acc.x += tgfxSmoothCornerTransitionImplicit(vertexColor, vertexColor.x, vertexColor.x, "
     "vertexColor.x, vertexColor.x);"},
    {"tgfxTextColorUnpremul", "acc += tgfxTextColorUnpremul(vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxTextCoverageFromAlpha", "acc += tgfxTextCoverageFromAlpha(vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxTiledAxisClamp",
     "acc.x += tgfxTiledAxisClamp(vertexColor.x, vertexColor.x, vertexColor.x);"},
    {"tgfxTiledAxisCoordMirrorRepeat",
     "acc += tgfxTiledAxisCoordMirrorRepeat(vertexColor.x, vertexColor.x, vertexColor.x);"},
    {"tgfxTiledAxisCoordPassThrough", "acc += tgfxTiledAxisCoordPassThrough(vertexColor.x);"},
    {"tgfxTiledAxisCoordRepeatMipmap",
     "acc += tgfxTiledAxisCoordRepeatMipmap(vertexColor.x, vertexColor.x, vertexColor.x);"},
    {"tgfxTiledAxisCoordRepeatNone",
     "acc += tgfxTiledAxisCoordRepeatNone(vertexColor.x, vertexColor.x, vertexColor.x);"},
    {"tgfxTiledBlend2",
     "acc += tgfxTiledBlend2(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vertexColor.x);"},
    {"tgfxTiledBlend4",
     "acc += tgfxTiledBlend4(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), vertexColor.x, vertexColor.x);"},
    {"tgfxTiledBorderLinearBoth",
     "acc += tgfxTiledBorderLinearBoth(vec4(vertexColor, 0.0, 1.0), vertexColor.x, "
     "vertexColor.x);"},
    {"tgfxTiledBorderLinearX",
     "acc += tgfxTiledBorderLinearX(vec4(vertexColor, 0.0, 1.0), vertexColor.x);"},
    {"tgfxTiledBorderLinearY",
     "acc += tgfxTiledBorderLinearY(vec4(vertexColor, 0.0, 1.0), vertexColor.x);"},
    {"tgfxTiledBorderNearestBoth",
     "acc += tgfxTiledBorderNearestBoth(vec4(vertexColor, 0.0, 1.0), vertexColor, "
     "vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxTiledBorderNearestX",
     "acc += tgfxTiledBorderNearestX(vec4(vertexColor, 0.0, 1.0), vertexColor, vec4(vertexColor, "
     "0.0, 1.0));"},
    {"tgfxTiledBorderNearestY",
     "acc += tgfxTiledBorderNearestY(vec4(vertexColor, 0.0, 1.0), vertexColor, vec4(vertexColor, "
     "0.0, 1.0));"},
    {"tgfxClampSubset", "acc.xy += tgfxClampSubset(vertexColor, vec4(vertexColor, 0.0, 1.0));"},
    {"tgfxTiledRepeatBlendBoth",
     "acc += tgfxTiledRepeatBlendBoth(vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), "
     "vec4(vertexColor, 0.0, 1.0), vec4(vertexColor, 0.0, 1.0), vertexColor.x, vertexColor.x);"},
    {"tgfxTiledRepeatCoord",
     "acc.x += tgfxTiledRepeatCoord(vertexColor.x, vertexColor.x, vertexColor.x);"},
};

// The operators the front end cannot lower yet, each with its reason beside it. The list only
// shrinks: a name leaves it when its construct lowers, and an operator that starts failing joins it
// with its reason so the gap stays visible.
static const std::vector<std::string> kKnownRefusals = {};  // (none: every operator lowers)

TEST(GlslFrontTest, LowersEveryShaderLibraryOperator) {
  std::string common =
      "#version 300 es\nprecision highp float;\nin vec2 vertexColor;\n"
      "out vec4 tgfx_FragColor;\nuniform sampler2D sTexture;\n";
  for (const auto* file : kOperatorFiles) {
    std::ifstream stream(ProjectPath::Absolute(file));
    ASSERT_TRUE(stream.is_open()) << file;
    common.append(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    common.append("\n");
  }
  std::string failures = {};
  for (const auto& entry : kOperatorCalls) {
    const auto source = common + "\nvoid main() {\n  vec4 acc = vec4(0.0);\n  {" + entry.call +
                        "\n  }\n  tgfx_FragColor = acc;\n}\n";
    ProgramIRBuilder builder = {};
    std::string error = {};
    const auto lowered =
        glslfront::BuildGlslStage(source, ShaderStage::Fragment, &builder, &error) &&
        ValidateProgramIRStage(builder.IR(), ShaderStage::Fragment, &error);
    const bool known = std::find(std::begin(kKnownRefusals), std::end(kKnownRefusals),
                                 entry.name) != std::end(kKnownRefusals);
    if (known) {
      EXPECT_FALSE(lowered) << entry.name << " lowers now: take it out of kKnownRefusals";
      continue;
    }
    if (!lowered) {
      failures += std::string("\n") + entry.name + ": " + error;
    }
  }
  EXPECT_TRUE(failures.empty()) << failures;
}

}  // namespace tgfx
