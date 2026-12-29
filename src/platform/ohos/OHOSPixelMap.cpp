//
// Created on 2024/7/12.
//
// Node APIs are not fully supported. To solve the compilation error of the interface cannot be found,
// please include "napi/native_api.h".

#include "tgfx/platform/ohos/OHOSPixelMap.h"
#include <dlfcn.h>
#include <multimedia/image_framework/image/pixelmap_native.h>
#include <multimedia/image_framework/image_pixel_map_mdk.h>
#include <native_buffer/native_buffer.h>
#include "OHOSImageInfo.h"
#include "core/utils/Log.h"
#include "tgfx/core/ColorType.h"

namespace tgfx {

ImageInfo OHOSPixelMap::GetInfo(napi_env env, napi_value value) {
  NativePixelMap* pixelmap = OH_PixelMap_InitNativePixelMap(env, value);
  if (pixelmap == nullptr) {
    LOGE("OHOSBitmap::GetInfo() Failed to GetNativePixelMap");
    return {};
  }
  OhosPixelMapInfos info{};
  auto errorCode = OH_PixelMap_GetImageInfo(pixelmap, &info);
  if (errorCode != IMAGE_RESULT_SUCCESS) {
    LOGE("OHOSBitmap::GetInfo() Failed to GetPixelMapInfo");
    return {};
  }
  return ImageInfo::Make(static_cast<int>(info.width), static_cast<int>(info.height),
                         OHOSImageInfo::ToTGFXColorType(info.pixelFormat), AlphaType::Premultiplied,
                         info.rowSize, ColorSpace::SRGB());
}

Bitmap OHOSPixelMap::CopyBitmap(napi_env env, napi_value value) {
  NativePixelMap* pixelmap = OH_PixelMap_InitNativePixelMap(env, value);
  if (pixelmap == nullptr) {
    LOGE("OHOSBitmap::CopyBitmap() Failed to GetNativePixelMap");
    return {};
  }
  OhosPixelMapInfos info{};
  auto errorCode = OH_PixelMap_GetImageInfo(pixelmap, &info);
  if (errorCode != IMAGE_RESULT_SUCCESS) {
    LOGE("OHOSBitmap::CopyBitmap() Failed to GetPixelMapInfo");
    return {};
  }
  auto imageInfo = ImageInfo::Make(static_cast<int>(info.width), static_cast<int>(info.height),
                                   OHOSImageInfo::ToTGFXColorType(info.pixelFormat),
                                   AlphaType::Premultiplied, info.rowSize);

  bool alphaOnly =
      imageInfo.colorType() == ColorType::ALPHA_8 || imageInfo.colorType() == ColorType::Gray_8;

  Bitmap bitmap = {};
  if (!bitmap.allocPixels(imageInfo.width(), imageInfo.height(), alphaOnly)) {
    LOGE("OHOSBitmap::CopyBitmap() Bitmap Failed to allocPixels");
    return {};
  }
  void* pixel;
  errorCode = OH_PixelMap_AccessPixels(pixelmap, &pixel);
  if (errorCode != IMAGE_RESULT_SUCCESS) {
    LOGE("OHOSBitmap::CopyBitmap() OH_PixelMap_AccessPixels failed");
    return {};
  }
  bitmap.writePixels(imageInfo, pixel);
  OH_PixelMap_UnAccessPixels(pixelmap);
  return bitmap;
}

static bool CanSharePixels(OH_PixelmapNative* pixelmap, OH_NativeBuffer* buffer) {
  OH_NativeBuffer_Config config = {};
  OH_NativeBuffer_GetConfig(buffer, &config);
  // ImageKit can allocate DMA memory without HW_TEXTURE. Require a CPU-readable fallback
  // in case the driver cannot import the buffer as an EGL image.
  if (config.format != NATIVEBUFFER_PIXEL_FMT_RGBA_8888 ||
      (config.usage & NATIVEBUFFER_USAGE_CPU_READ) == 0 || config.stride <= 0) {
    return false;
  }
  // The buffer alone does not describe the PixelMap's alpha type or logical dimensions.
  OH_Pixelmap_ImageInfo* info = nullptr;
  if (OH_PixelmapImageInfo_Create(&info) != IMAGE_SUCCESS || info == nullptr) {
    return false;
  }
  uint32_t width = 0;
  uint32_t height = 0;
  int32_t format = 0;
  int32_t alpha = 0;
  // API 20 can report UNKNOWN for a premultiplied PixelMap. Follow CopyBitmap's
  // premultiplied input contract in that case.
  bool matches =
      OH_PixelmapNative_GetImageInfo(pixelmap, info) == IMAGE_SUCCESS &&
      OH_PixelmapImageInfo_GetWidth(info, &width) == IMAGE_SUCCESS &&
      OH_PixelmapImageInfo_GetHeight(info, &height) == IMAGE_SUCCESS &&
      OH_PixelmapImageInfo_GetPixelFormat(info, &format) == IMAGE_SUCCESS &&
      OH_PixelmapImageInfo_GetAlphaType(info, &alpha) == IMAGE_SUCCESS &&
      format == PIXEL_FORMAT_RGBA_8888 &&
      (alpha == PIXELMAP_ALPHA_TYPE_PREMULTIPLIED || alpha == PIXELMAP_ALPHA_TYPE_UNKNOWN) &&
      config.width == static_cast<int>(width) && config.height == static_cast<int>(height);
  OH_PixelmapImageInfo_Release(info);
  return matches;
}

HardwareBufferRef OHOSPixelMap::AcquireHardwareBuffer(napi_env env, napi_value value) {
  if (env == nullptr || value == nullptr || !HardwareBufferAvailable()) {
    return nullptr;
  }
  OH_PixelmapNative* pixelmap = nullptr;
  if (OH_PixelmapNative_ConvertPixelmapNativeFromNapi(env, value, &pixelmap) != IMAGE_SUCCESS ||
      pixelmap == nullptr) {
    return nullptr;
  }
  // GetNativeBuffer adds one reference on success. Non-DMA PixelMaps normally fail here.
  OH_NativeBuffer* buffer = nullptr;
  if (OH_PixelmapNative_GetNativeBuffer(pixelmap, &buffer) != IMAGE_SUCCESS) {
    buffer = nullptr;
  } else if (buffer != nullptr && !CanSharePixels(pixelmap, buffer)) {
    HardwareBufferRelease(buffer);
    buffer = nullptr;
  }
  // API 18 added Destroy to free the wrapper as well as its contents.
  using DestroyProc = Image_ErrorCode (*)(OH_PixelmapNative**);
  static auto destroy =
      reinterpret_cast<DestroyProc>(dlsym(RTLD_DEFAULT, "OH_PixelmapNative_Destroy"));
  if (destroy != nullptr) {
    destroy(&pixelmap);
  } else {
    OH_PixelmapNative_Release(pixelmap);
  }
  return buffer;
}
}  // namespace tgfx
