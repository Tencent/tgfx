/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except
//  in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include <iterator>
#include <unordered_map>
#include "core/Checksum.h"
#include "core/PathRef.h"
#include "core/PictureRecords.h"
#include "core/filters/ShaderMaskFilter.h"
#include "core/shapes/MatrixShape.h"
#include "core/shapes/PathShape.h"
#include "core/shapes/StrokeShape.h"
#include "core/utils/GeometryExtra.h"
#include "core/utils/MathExtra.h"
#include "core/utils/PlacementPtr.h"
#include "core/utils/RectToRectMatrix.h"
#include "core/utils/Types.h"
#include "tgfx/core/BytesKey.h"
#include "tgfx/core/Image.h"
#include "tgfx/core/ImageFilter.h"
#include "tgfx/core/Picture.h"

namespace tgfx {
// Only explicit rasterization requests pay for visiting the commands. Write the values read by
// playback, never the object representation (which includes pointers and padding).
class Picture::ContentHasher {
 public:
  struct Placement {
    const Picture* picture;
    Matrix matrix;
    bool operator==(const Placement& other) const {
      return picture == other.picture && matrix == other.matrix;
    }
  };

  struct PlacementHash {
    size_t operator()(const Placement& placement) const {
      auto key = std::hash<const Picture*>{}(placement.picture);
      for (int i = 0; i < 9; ++i) {
        auto value = placement.matrix[i];
        key = key * 31 + (value == 0 ? 0 : Float2Bits(value));
      }
      return key;
    }
  };

  struct Result {
    ContentHash hash;
    const Image* firstImage = nullptr;
    const Image* lastImage = nullptr;
  };

  using Memo = std::unordered_map<Placement, Result, PlacementHash>;

  static Result Compute(const Picture& picture, const Matrix& matrix, Memo& memo) {
    auto cached = picture.contentHash.load(std::memory_order_acquire);
    if (!cached) {
      auto content = std::make_unique<CachedContent>();
      ContentHasher().prepare(picture, content.get());
      if (picture.contentHash.compare_exchange_strong(cached, content.get(),
                                                      std::memory_order_acq_rel)) {
        cached = content.release();
      }
    }
    if (cached->samples.empty()) {
      return {cached->hash};
    }
    return ContentHasher().resolve(*cached, matrix, memo);
  }

 private:
  Memo* memo = nullptr;
  const Image* firstImage = nullptr;
  const Image* lastImage = nullptr;

  // OpsCompositor can batch consecutive draws of the same image at their maximum scale.
  // Key each draw at its own scale. A batch may use a higher resolution at playback.
  // Track shared instances across draw boundaries without predicting batch splits.
  void appendImages(const Image* first, const Image* last) {
    if (!first) {
      return;
    }
    if (lastImage) {
      write(static_cast<uint32_t>(lastImage == first));
    } else {
      firstImage = first;
    }
    lastImage = last;
  }

  // Retain references only to immutable records owned by this picture. Paths, clips and
  // other scale-independent data are hashed just once, even across different placements.
  void prepare(const Picture& picture, CachedContent* content) {
    const Matrix* matrix = nullptr;
    const SetBrush* fill = nullptr;
    bool brushChanged = false;
    bool lastShapeSampling = false;
    for (const auto& record : picture.records) {
      auto type = record->type();
      if (!writeRecord(*record)) {
        content->samples.clear();
        return;
      }
      if (type == PictureRecordType::SetMatrix) {
        matrix = &static_cast<const SetMatrix&>(*record).matrix;
        brushChanged = true;
      } else if (type == PictureRecordType::SetFill) {
        fill = &static_cast<const SetBrush&>(*record);
        brushChanged = true;
      } else if (type >= PictureRecordType::DrawFill && type != PictureRecordType::DrawPicture) {
        // One brush can be reused across both path and rect draws without another SetFill.
        bool shapeSampling =
            type == PictureRecordType::DrawPath || type == PictureRecordType::DrawShape;
        if ((brushChanged || shapeSampling != lastShapeSampling) && fill &&
            (fill->brush.shader || fill->brush.maskFilter)) {
          content->samples.push_back({fill, matrix, shapeSampling});
        }
        lastShapeSampling = shapeSampling;
        brushChanged = false;
      }
      switch (type) {
        case PictureRecordType::DrawImage:
        case PictureRecordType::DrawImageRect:
        case PictureRecordType::DrawImageRectToRect:
        case PictureRecordType::DrawPicture:
        case PictureRecordType::DrawLayer:
          content->samples.push_back({record.get(), matrix});
          break;
        default:
          break;
      }
    }
    flush();
    content->hash = hash;
  }

  Result resolve(const CachedContent& content, const Matrix& initialMatrix, Memo& placements) {
    memo = &placements;
    hash = content.hash;
    for (const auto& sample : content.samples) {
      auto matrix = initialMatrix;
      if (sample.matrix) {
        matrix.preConcat(*sample.matrix);
      }
      if (!writeSample(sample, matrix)) {
        return {};
      }
    }
    flush();
    return {hash, firstImage, lastImage};
  }

  // Two independently seeded streams over fixed-size blocks keep scratch space bounded even for
  // long paths. The all-zero result is reserved for pictures without a usable content key.
  ContentHash hash = {0x243f6a8885a308d3ULL, 0x13198a2e03707344ULL};
  uint32_t words[48] = {};
  size_t count = 0;

  void flush() {
    if (count > 0) {
      auto size = count * sizeof(uint32_t);
      hash.low = checksum::Hash64(words, size, hash.low);
      hash.high = checksum::Hash64(words, size, hash.high);
      count = 0;
    }
  }

  void write(uint32_t value) {
    words[count++] = value;
    if (count == std::size(words)) {
      flush();
    }
  }

  void write(float value) {
    write(value == 0 ? 0u : Float2Bits(value));
  }

  // Reuse the largest temporary key across all resources in this recording.
  BytesKey resourceKey = {};

  void writeResourceKey() {
    write(static_cast<uint32_t>(resourceKey.size()));
    for (size_t i = 0; i < resourceKey.size(); ++i) {
      write(resourceKey.data()[i]);
    }
  }

  template <typename T>
  bool writeResource(const std::shared_ptr<T>& resource) {
    if (!resource) {
      // Supported keys always start with a type. Zero words denotes an absent resource.
      write(0u);
      return true;
    }
    resourceKey.clear();
    if (!resource->writeKey(&resourceKey) || !resourceKey.isValid()) {
      return false;
    }
    writeResourceKey();
    return true;
  }

  void write(const Color& color) {
    write(color.red);
    write(color.green);
    write(color.blue);
    write(color.alpha);
  }

  void write(const Rect& rect) {
    write(rect.left);
    write(rect.top);
    write(rect.right);
    write(rect.bottom);
  }

  void write(const RRect& rect) {
    write(rect.rect());
    for (const auto& radius : rect.radii()) {
      write(radius.x);
      write(radius.y);
    }
    write(rect.smoothness());
  }

  void write(const Matrix& matrix) {
    for (int i = 0; i < 9; ++i) {
      write(matrix[i]);
    }
  }

  void write(const Stroke& stroke) {
    write(stroke.width);
    write(static_cast<uint32_t>(stroke.cap));
    write(static_cast<uint32_t>(stroke.join));
    write(stroke.miterLimit);
  }

  void write(const Path& path) {
    write(static_cast<uint32_t>(path.getFillType()));
    // Path::Iterator adds closing lines and drops trailing moves. Preserve the original verbs
    // and points, including any that only affect the path bounds.
    pk::SkPath::RawIter iter(PathRef::ReadAccess(path));
    pk::SkPoint points[4];
    while (true) {
      auto verb = iter.next(points);
      write(static_cast<uint32_t>(verb));
      int pointCount = 0;
      switch (verb) {
        case pk::SkPath::kMove_Verb:
          write(points[0].x());
          write(points[0].y());
          continue;
        case pk::SkPath::kLine_Verb:
          pointCount = 2;
          break;
        case pk::SkPath::kConic_Verb:
          write(iter.conicWeight());
          [[fallthrough]];
        case pk::SkPath::kQuad_Verb:
          pointCount = 3;
          break;
        case pk::SkPath::kCubic_Verb:
          pointCount = 4;
          break;
        case pk::SkPath::kClose_Verb:
          continue;
        case pk::SkPath::kDone_Verb:
          return;
      }
      // Point zero repeats the previous endpoint.
      for (int i = 1; i < pointCount; ++i) {
        write(points[i].x());
        write(points[i].y());
      }
    }
  }

  bool writeShape(const Shape* shape) {
    auto type = Types::Get(shape);
    write(static_cast<uint32_t>(type));
    switch (type) {
      case Types::ShapeType::Path:
        write(static_cast<const PathShape*>(shape)->path);
        return true;
      case Types::ShapeType::Stroke: {
        auto stroke = static_cast<const StrokeShape*>(shape);
        write(stroke->stroke);
        return writeShape(stroke->shape.get());
      }
      case Types::ShapeType::Matrix: {
        auto transformed = static_cast<const MatrixShape*>(shape);
        write(transformed->matrix);
        return writeShape(transformed->shape.get());
      }
      default:
        return false;
    }
  }

  void write(const ClipStack& clip) {
    write(static_cast<uint32_t>(clip.state()));
    write(clip.bounds());
    const auto& elements = clip.elements();
    for (size_t i = clip.oldestValidIndex(); i < elements.size(); ++i) {
      const auto& element = elements[i];
      if (!element.isValid()) {
        continue;
      }
      const auto& shape = element.shape();
      write(static_cast<uint32_t>(shape.type()));
      switch (shape.type()) {
        case GeometryShape::Type::Rect:
          write(shape.rect());
          break;
        case GeometryShape::Type::RRect:
          write(shape.rRect());
          break;
        case GeometryShape::Type::Path:
          write(shape.path());
          break;
        case GeometryShape::Type::Empty:
          break;
      }
      write(element.matrix());
      write(static_cast<uint32_t>(element.antiAlias()));
    }
    write(UINT32_MAX);
  }

  bool writePicture(const Picture& picture, const Matrix& matrix) {
    auto [entry, inserted] = memo->try_emplace(Placement{&picture, matrix});
    // The same subtree can appear exponentially many times. Keep one result per placement
    // for this lookup only. Element references survive rehashing while resolving children.
    auto& child = entry->second;
    if (inserted) {
      child = Compute(picture, matrix, *memo);
    }
    if (!child.hash.isValid()) {
      return false;
    }
    appendImages(child.firstImage, child.lastImage);
    write(static_cast<uint32_t>(child.hash.low));
    write(static_cast<uint32_t>(child.hash.low >> 32));
    write(static_cast<uint32_t>(child.hash.high));
    write(static_cast<uint32_t>(child.hash.high >> 32));
    return true;
  }

  bool writeSample(const SamplingRecord& sample, Matrix matrix) {
    const auto& record = *sample.record;
    switch (record.type()) {
      case PictureRecordType::DrawPicture:
        return writePicture(*static_cast<const DrawPicture&>(record).picture, matrix);
      case PictureRecordType::DrawLayer:
        return writePicture(*static_cast<const DrawLayer&>(record).picture, matrix);
      case PictureRecordType::SetFill: {
        const auto& brush = static_cast<const SetBrush&>(record).brush;
        auto scale = sample.shapeSampling ? GetShapeDrawScale(matrix) : matrix.getMaxScale();
        if (brush.shader && !writeShader(brush.shader.get(), scale)) {
          return false;
        }
        if (brush.maskFilter) {
          auto mask = static_cast<const ShaderMaskFilter*>(brush.maskFilter.get());
          return writeShader(mask->getShader().get(), scale);
        }
        return true;
      }
      case PictureRecordType::DrawImageRectToRect: {
        const auto& draw = static_cast<const DrawImageRectToRect&>(record);
        matrix.preConcat(MakeRectToRectMatrix(draw.rect, draw.dstRect));
      }
        [[fallthrough]];
      case PictureRecordType::DrawImage:
      case PictureRecordType::DrawImageRect: {
        const auto& draw = static_cast<const DrawImage&>(record);
        appendImages(draw.image.get(), draw.image.get());
        resourceKey.clear();
        if (!draw.image->writeSamplingKey(&resourceKey, draw.sampling, matrix.getMaxScale())) {
          return false;
        }
        writeResourceKey();
        return true;
      }
      default:
        return false;
    }
  }

  bool writeShader(const Shader* shader, float scale) {
    resourceKey.clear();
    if (!shader || !shader->writeSamplingKey(&resourceKey, scale) || !resourceKey.isValid()) {
      return false;
    }
    writeResourceKey();
    return true;
  }

  bool writeImageRect(const DrawImageRect& record) {
    write(record.rect);
    write(static_cast<uint32_t>(record.constraint));
    write(record.strictRect);
    return true;
  }

  bool writeRecord(const PictureRecord& record) {
    const auto type = record.type();
    write(static_cast<uint32_t>(type));
    switch (type) {
      case PictureRecordType::SetMatrix:
        write(static_cast<const SetMatrix&>(record).matrix);
        break;
      case PictureRecordType::SetClip:
        write(static_cast<const SetClip&>(record).clip);
        break;
      case PictureRecordType::SetColor:
        write(static_cast<const SetColor&>(record).color);
        break;
      case PictureRecordType::SetFill: {
        const auto& brush = static_cast<const SetBrush&>(record).brush;
        write(brush.color);
        write(static_cast<uint32_t>(brush.blendMode));
        write(static_cast<uint32_t>(brush.antiAlias));
        write(static_cast<uint32_t>(brush.shader != nullptr));
        if (!writeResource(brush.colorFilter)) {
          return false;
        }
        write(static_cast<uint32_t>(brush.maskFilter != nullptr));
        if (brush.maskFilter) {
          if (Types::Get(brush.maskFilter.get()) != Types::MaskFilterType::Shader) {
            return false;
          }
          auto mask = static_cast<const ShaderMaskFilter*>(brush.maskFilter.get());
          write(static_cast<uint32_t>(mask->isInverted()));
        }
        break;
      }
      case PictureRecordType::SetStrokeWidth:
        write(static_cast<const SetStrokeWidth&>(record).width);
        break;
      case PictureRecordType::SetStroke:
        write(static_cast<const SetStroke&>(record).stroke);
        break;
      case PictureRecordType::SetHasStroke:
        write(static_cast<uint32_t>(static_cast<const SetHasStroke&>(record).hasStroke));
        break;
      case PictureRecordType::DrawFill:
        break;
      case PictureRecordType::DrawRect:
        write(static_cast<const DrawRect&>(record).rect);
        break;
      case PictureRecordType::DrawRRect:
        write(static_cast<const DrawRRect&>(record).rRect);
        break;
      case PictureRecordType::DrawPath:
        write(static_cast<const DrawPath&>(record).path);
        break;
      case PictureRecordType::DrawShape:
        return writeShape(static_cast<const DrawShape&>(record).shape.get());
      case PictureRecordType::DrawImage:
        break;
      case PictureRecordType::DrawImageRect:
        return writeImageRect(static_cast<const DrawImageRect&>(record));
      case PictureRecordType::DrawImageRectToRect: {
        const auto& imageRecord = static_cast<const DrawImageRectToRect&>(record);
        if (!writeImageRect(imageRecord)) {
          return false;
        }
        write(imageRecord.dstRect);
        return true;
      }
      case PictureRecordType::DrawPicture:
        break;
      case PictureRecordType::DrawLayer: {
        const auto& layer = static_cast<const DrawLayer&>(record);
        return writeResource(layer.filter);
      }
      default:
        // Unsupported resources must invalidate the entire parent, including nested pictures.
        return false;
    }
    return true;
  }
};

Picture::ContentHash Picture::getContentHash(const Matrix& matrix) const {
  ContentHasher::Memo memo;
  return ContentHasher::Compute(*this, matrix, memo).hash;
}
}  // namespace tgfx
