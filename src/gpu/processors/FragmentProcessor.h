/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except in
//  compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the License for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <functional>
#include "gpu/CoordTransform.h"
#include "gpu/FragmentShaderBuilder.h"
#include "gpu/SamplerState.h"
#include "gpu/SamplingArgs.h"
#include "gpu/UniformData.h"
#include "gpu/emit/FPEmit.h"
#include "gpu/emit/ShaderCtx.h"
#include "gpu/ir/CoordValue.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/processors/Processor.h"
#include "gpu/proxies/TextureProxy.h"
#include "gpu/resources/TextureView.h"
#include "tgfx/core/Canvas.h"
#include "tgfx/core/Image.h"

namespace tgfx {
class AOTNodeBuilder;
class AOTNodeID;
class ProgramInfo;
class Image;
class Shader;

class FPArgs {
 public:
  FPArgs() = default;

  FPArgs(Context* context, uint32_t renderFlags, const Rect& drawRect, float drawScale = 1.0f)
      : context(context), renderFlags(renderFlags), drawRect(drawRect), drawScale(drawScale) {
  }

  Context* context = nullptr;
  uint32_t renderFlags = 0;
  Rect drawRect = {};
  float drawScale = 1.0f;
};

class FragmentProcessor : public Processor {
 public:
  /**
   * Creates a fragment processor that will draw the given image with the given options. The both
   * tileModeX and tileModeY are set to TileMode::Clamp.
   */
  static PlacementPtr<FragmentProcessor> Make(
      std::shared_ptr<Image> image, const FPArgs& args, const SamplingOptions& sampling,
      SrcRectConstraint constraint = SrcRectConstraint::Fast, const Matrix* uvMatrix = nullptr);

  /**
   * Creates a fragment processor that will draw the given image with the given options.
   */
  static PlacementPtr<FragmentProcessor> Make(std::shared_ptr<Image> image, const FPArgs& args,
                                              TileMode tileModeX, TileMode tileModeY,
                                              const SamplingOptions& sampling,
                                              SrcRectConstraint constraint,
                                              const Matrix* uvMatrix = nullptr);
  /**
   * Creates a fragment processor that will draw the given image with the given options.
   * The samplingArgs contains additional information about how to sample the image.
   */
  static PlacementPtr<FragmentProcessor> Make(std::shared_ptr<Image> image, const FPArgs& args,
                                              const SamplingArgs& samplingArgs,
                                              const Matrix* uvMatrix = nullptr);

  /**
   * Creates a fragment processor that will draw the given Shader with the given options.
   */
  static PlacementPtr<FragmentProcessor> Make(
      std::shared_ptr<Shader> shader, const FPArgs& args, const Matrix* uvMatrix = nullptr,
      const std::shared_ptr<ColorSpace>& dstColorSpace = nullptr);

  /**
   *  In many instances (e.g., Shader::asFragmentProcessor() implementations) it is desirable to
   *  only consider the input color's alpha. However, there is a competing desire to have reusable
   *  FragmentProcessor subclasses that can be used in other scenarios where the entire input
   *  color is considered or ignored. This function exists to filter the input color and pass it to
   *  an FP. It does so by returning a parent FP that multiplies the passed in FPs output by the
   *  parent's input alpha. The passed in FP will not receive an input color.
   */
  static PlacementPtr<FragmentProcessor> MulChildByInputAlpha(
      BlockAllocator* allocator, PlacementPtr<FragmentProcessor> child);

  /**
   * Returns the input color, modulated by the child's alpha. The passed in FP will not receive an
   * input color.
   * @param inverted false: output = input * child.a; true: output = input * (1 - child.a)
   */
  static PlacementPtr<FragmentProcessor> MulInputByChildAlpha(BlockAllocator* allocator,
                                                              PlacementPtr<FragmentProcessor> child,
                                                              bool inverted = false);

  /**
   * Returns a fragment processor that composes two fragment processors into second(first(x)).
   * This is equivalent to running them in series (first, then second). This is not the same as
   * transfer-mode composition; there is no blending step.
   */
  static PlacementPtr<FragmentProcessor> Compose(BlockAllocator* allocator,
                                                 PlacementPtr<FragmentProcessor> first,
                                                 PlacementPtr<FragmentProcessor> second);

  size_t numTextureSamplers() const {
    return onCountTextureSamplers();
  }

  std::shared_ptr<Texture> textureAt(size_t i) const {
    return onTextureAt(i);
  }

  SamplerState samplerStateAt(size_t i) const {
    return onSamplerStateAt(i);
  }

  void computeProcessorKey(Context* context, BytesKey* bytesKey) const override;

  size_t numChildProcessors() const {
    return childProcessors.size();
  }

  const FragmentProcessor* childProcessor(size_t index) const {
    return childProcessors[index].get();
  }

  size_t numCoordTransforms() const {
    return coordTransforms.size();
  }

  /**
   * Returns the coordinate transformation at index. index must be valid according to
   * numCoordTransforms().
   */
  const CoordTransform* coordTransform(size_t index) const {
    return coordTransforms[index];
  }

  /**
   * Pre-order traversal of a FP hierarchy, or of the forest of FPs in a ProgramInfo. In the latter
   * case the tree rooted at each FP in the ProgramInfo is visited successively.
   */
  class Iter {
   public:
    Iter() = default;

    explicit Iter(const FragmentProcessor* fp) {
      fpStack.push_back(fp);
    }

    explicit Iter(const ProgramInfo* programInfo);

    const FragmentProcessor* next();

   private:
    std::vector<const FragmentProcessor*> fpStack;
  };

  /**
   * Iterates over all the CoordTransforms owned by the forest of FragmentProcessors in a
   * ProgramInfo.
   */
  class CoordTransformIter {
   public:
    explicit CoordTransformIter(const ProgramInfo* programInfo);

    const CoordTransform* next();

   private:
    const FragmentProcessor* currFP = nullptr;
    size_t currentIndex = 0;
    FragmentProcessor::Iter fpIter;
  };

  template <typename T, size_t (FragmentProcessor::*COUNT)() const>
  class BuilderInputProvider {
   public:
    BuilderInputProvider(const FragmentProcessor* fp, const T* t) : fragmentProcessor(fp), t(t) {
    }

    const T& operator[](size_t i) const {
      return t[i];
    }

    /// The contiguous storage behind operator[], so a view that only reads the parent's own inputs
    /// can hold a plain pointer instead of this template.
    const T* data() const {
      return t;
    }

    size_t count() const {
      return (fragmentProcessor->*COUNT)();
    }

    BuilderInputProvider childInputs(size_t childIndex) const {
      const FragmentProcessor* child = fragmentProcessor->childProcessor(childIndex);
      FragmentProcessor::Iter iter(fragmentProcessor);
      int numToSkip = 0;
      while (true) {
        const FragmentProcessor* processor = iter.next();
        if (processor == child) {
          return BuilderInputProvider(child, t + numToSkip);
        }
        numToSkip += (processor->*COUNT)();
      }
    }

   private:
    const FragmentProcessor* fragmentProcessor;
    const T* t;
  };

  using TransformedCoordVars =
      BuilderInputProvider<CoordValue, &FragmentProcessor::numCoordTransforms>;
  using TextureSamplers =
      BuilderInputProvider<SamplerHandle, &FragmentProcessor::numTextureSamplers>;

  /// One shader-tiled texture read described as values: the sampling uniforms it registered and
  /// the axis modes, so a caller that replaces the read with a function call can name them.
  struct TiledReadDescription {
    ValueID subset = INVALID_VALUE_ID;
    ValueID clamp = INVALID_VALUE_ID;
    ValueID dimensions = INVALID_VALUE_ID;
    int shaderModeX = 0;
    int shaderModeY = 0;
    /// The sampling resolves to a plain read (both axes clamp): no tiling math applies.
    bool plainRead = false;
    /// The read needs the repeat seam blend (the linear repeat modes).
    bool seamBlend = false;
    /// The read needs the clamp-to-border pass.
    bool borderPass = false;
  };

  struct EmitArgs {
    EmitArgs(FragmentShaderBuilder* fragBuilder, ProgramBuilder* programBuilder,
             std::string outputColor, ValueID inputSubsetValue,
             const TransformedCoordVars* transformedCoords, const TextureSamplers* textureSamplers,
             ProgramIRBuilder* irBuilder = nullptr, ValueID inputValue = INVALID_VALUE_ID,
             ValueID outputValue = INVALID_VALUE_ID,
             const std::vector<ValueID>* samplerValues = nullptr, bool isCoverage = false)
        : fragBuilder(fragBuilder), programBuilder(programBuilder),
          outputColor(std::move(outputColor)), transformedCoords(transformedCoords),
          textureSamplers(textureSamplers), inputSubsetValue(inputSubsetValue),
          irBuilder(irBuilder), inputValue(inputValue), outputValue(outputValue),
          samplerValues(samplerValues), isCoverage(isCoverage),
          emit(irBuilder, inputValue, outputValue, inputSubsetValue, coordinateOverride, isCoverage,
               transformedCoords != nullptr ? transformedCoords->data() : nullptr,
               transformedCoords != nullptr ? transformedCoords->count() : 0,
               textureSamplers != nullptr ? textureSamplers->data() : nullptr,
               textureSamplers != nullptr ? textureSamplers->count() : 0, samplerValues) {
      ctx.ir = irBuilder;
      ctx.programBuilder = programBuilder;
      ctx.rawInput = inputValue;
      ctx.rawOutput = outputValue;
      ctx.rawSubset = inputSubsetValue;
      ctx.rawIsCoverage = isCoverage;
      ctx.rawCoords = transformedCoords != nullptr ? transformedCoords->data() : nullptr;
      ctx.rawCoordCount = transformedCoords != nullptr ? transformedCoords->count() : 0;
      ctx.rawSamplers = textureSamplers != nullptr ? textureSamplers->data() : nullptr;
      ctx.rawSamplerCount = textureSamplers != nullptr ? textureSamplers->count() : 0;
      ctx.rawSamplerValues = samplerValues;
    }

    /**
     * Interface used to emit code in the shaders.
     */
    FragmentShaderBuilder* fragBuilder;
    ProgramBuilder* programBuilder;
    /**
     * A predefined vec4 in the FS in which the stage should place its output color (or coverage).
     */
    const std::string outputColor;
    /**
     * Fragment shader variables containing the coords computed using each of the
     * FragmentProcessor's CoordTransforms.
     */
    const TransformedCoordVars* transformedCoords;
    /**
     * Contains one entry for each Texture of the Processor. These can be passed to the builder to
     * emit texture reads in the generated code.
     */
    const TextureSamplers* textureSamplers;
    ValueID inputSubsetValue = INVALID_VALUE_ID;
    ProgramIRBuilder* irBuilder = nullptr;
    ValueID inputValue = INVALID_VALUE_ID;
    ValueID outputValue = INVALID_VALUE_ID;
    /// The coordinate a parent supplies in place of the processor's own first transformed
    /// coordinate: a blur evaluates its child at each tap of a runtime loop.
    ValueID coordinateOverride = INVALID_VALUE_ID;
    const std::vector<ValueID>* samplerValues = nullptr;
    bool isCoverage = false;
    /// The typed view of the same emission. A processor reads its inputs and writes its output
    /// through this instead of the raw fields above; the two name the same builder and the same
    /// values, so a processor may mix them while it migrates.
    FPEmit emit = {};
    /// The one emission surface every processor kind shares. It names the same builder and the same
    /// values as the fields above, so a processor may read through it while the stage-specific
    /// views are retired.
    ShaderCtx ctx = {};

    ValueID samplerValue(SamplerHandle handle) const {
      if (samplerValues == nullptr || handle.toIndex() >= samplerValues->size()) {
        return INVALID_VALUE_ID;
      }
      return (*samplerValues)[handle.toIndex()];
    }

    /// Assigns the coordinate override on the raw field and the typed views together. The views
    /// copied the field when this object was constructed, so a child emission that writes the raw
    /// field alone would leave coordOverride() answering with the invalid value.
    void setCoordinateOverride(ValueID override) {
      coordinateOverride = override;
      emit.setCoordinateOverride(override);
      ctx.rawCoordinateOverride = override;
    }
  };

  /**
   * Called when the program stage should insert its code into the shaders. The code in each shader
   * will be in its own block ({}) and so locally scoped names will not collide across stages.
   */
  virtual void emitCode(EmitArgs& args) const = 0;

  /**
   * Registers and describes this processor's read when the whole read is a shader-tiled texture
   * sample a caller can spell as argument values. The caller switches this processor's name
   * mangling first, so the uniforms land under the names its own setData writes.
   */
  virtual bool describeTiledRead(EmitArgs& args, SamplerHandle sampler,
                                 TiledReadDescription* description) const {
    (void)args;
    (void)sampler;
    (void)description;
    return false;
  }

  void setData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const;

  /**
   * The IR-aware child emission: same child scoping and mangling as internalEmitChild, plus the
   * value wiring. inputColorValue is the parent-side value the child's input resolves to;
   * INVALID_VALUE_ID uses the parent's input value. coordinateOverride replaces the child's own
   * first transformed coordinate; INVALID_VALUE_ID keeps it. Returns the child's output value id.
   */
  ValueID emitChildIR(size_t childIndex, std::string debugName, EmitArgs& parentArgs,
                     ValueID inputColorValue, ValueID coordinateOverride = INVALID_VALUE_ID) const;

  /**
   * The typed child emission: the same child scoping, mangling and value wiring as emitChildIR, with
   * the input color and the result carried as typed handles. An invalid input handle keeps the
   * parent's own input value.
   */
  Value<Float4> emitChild(size_t childIndex, std::string debugName, EmitArgs& parentArgs,
                          Value<Float4> inputColor = {}) const;

  /**
   * The typed child emission at a coordinate the parent supplies: the coordinate replaces the
   * child's own first transformed coordinate, which is how a parent evaluates one child once per
   * loop iteration. An invalid input handle keeps the parent's own input value.
   */
  Value<Float4> emitChildAt(size_t childIndex, std::string debugName, EmitArgs& parentArgs,
                            Value<Float2> coordinate, Value<Float4> inputColor = {}) const;

  /**
   * The child's own transformed coordinate at coordIndex, as a float2 value. A coordinate of another
   * type reports through the builder and yields the invalid handle: a parent that needs the raw
   * vec2 must not silently take a perspective varying.
   */
  Value<Float2> childCoord2D(size_t childIndex, size_t coordIndex, EmitArgs& parentArgs) const;

 protected:
  std::vector<PlacementPtr<FragmentProcessor>> childProcessors = {};

  explicit FragmentProcessor(uint32_t classID) : Processor(classID) {
  }

  /**
   * FragmentProcessor subclasses call this from their constructor to register any child
   * FragmentProcessors they have. This must be called AFTER all texture accesses and coord
   * transforms have been added.
   * This is for processors whose shader code will be composed of nested processors whose output
   * colors will be combined somehow to produce its output color. Registering these child
   * processors lets the program writers walk them for transformed coords and texture accesses.
   */
  size_t registerChildProcessor(PlacementPtr<FragmentProcessor> child);

  /**
   * Fragment Processor subclasses call this from their constructor to register coordinate
   * transformations. Coord transforms provide a mechanism for a processor to receive coordinates
   * in their FS code. The matrix expresses a transformation from local space. For a given
   * fragment the matrix will be applied to the local coordinate that maps to the fragment.
   *
   * This must only be called from the constructor because Processors are immutable. The
   * processor subclass manages the lifetime of the transformations (this function only stores a
   * pointer). The CoordTransform is typically a member field of the Processor subclass.
   *
   * A processor subclass that has multiple methods of construction should always add its coord
   * transforms in a consistent order.
   */
  void addCoordTransform(const CoordTransform* transform) {
    coordTransforms.push_back(transform);
  }

  virtual void onSetData(UniformData*, UniformData*) const {
  }

 private:
  virtual void onComputeProcessorKey(BytesKey*) const {
  }

  virtual size_t onCountTextureSamplers() const {
    return 0;
  }

  virtual std::shared_ptr<Texture> onTextureAt(size_t) const {
    return nullptr;
  }

  virtual SamplerState onSamplerStateAt(size_t) const {
    return {};
  }

  void internalEmitChild(size_t childIndex, const std::string& outputColor, EmitArgs& args,
                         ValueID inputColorValue = INVALID_VALUE_ID,
                         ValueID coordinateOverride = INVALID_VALUE_ID,
                         ValueID* childOutputValue = nullptr) const;

  std::vector<const CoordTransform*> coordTransforms;
};
}  // namespace tgfx
