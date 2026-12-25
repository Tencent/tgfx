/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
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

#include "tgfx/core/UTF.h"
#include "StrictUTF8.h"

namespace tgfx {
static int utf8_byte_type(uint8_t c) {
  if (c < 0x80) {
    return 1;
  } else if (c < 0xC0) {
    return 0;
  } else if (c >= 0xF5 || (c & 0xFE) == 0xC0) {
    return -1;
  } else {
    int value = (((0xe5 << 24) >> ((unsigned)c >> 4 << 1)) & 3) + 1;
    return value;
  }
}

static bool utf8_type_is_valid_leading_byte(int type) {
  return type > 0;
}

static bool utf8_byte_is_continuation(uint8_t c) {
  return utf8_byte_type(c) == 0;
}

int UTF::CountUTF8(const char* utf8, size_t byteLength) {
  if (!utf8) {
    return -1;
  }
  int count = 0;
  const char* stop = utf8 + byteLength;
  while (utf8 < stop) {
    int type = utf8_byte_type(*(const uint8_t*)utf8);
    if (!utf8_type_is_valid_leading_byte(type) || utf8 + type > stop) {
      return -1;
    }
    while (type-- > 1) {
      ++utf8;
      if (!utf8_byte_is_continuation(*(const uint8_t*)utf8)) {
        return -1;
      }
    }
    ++utf8;
    ++count;
  }
  return count;
}

template <typename T>
static int32_t next_fail(const T** ptr, const T* end) {
  *ptr = end;
  return -1;
}

static constexpr inline int32_t left_shift(int32_t value, int32_t shift) {
  return (int32_t)((uint32_t)value << shift);
}

int32_t UTF::NextUTF8(const char** ptr, const char* end) {
  if (!ptr || !end) {
    return -1;
  }
  const uint8_t* p = (const uint8_t*)*ptr;
  if (!p || p >= (const uint8_t*)end) {
    return next_fail(ptr, end);
  }
  int c = *p;
  int hic = c << 24;

  if (!utf8_type_is_valid_leading_byte(utf8_byte_type((uint8_t)c))) {
    return next_fail(ptr, end);
  }
  if (hic < 0) {
    uint32_t mask = (uint32_t)~0x3F;
    hic = left_shift(hic, 1);
    do {
      ++p;
      if (p >= (const uint8_t*)end) {
        return next_fail(ptr, end);
      }
      uint8_t nextByte = *p;
      if (!utf8_byte_is_continuation(nextByte)) {
        return next_fail(ptr, end);
      }
      c = (c << 6) | (nextByte & 0x3F);
      mask <<= 5;
    } while ((hic = left_shift(hic, 1)) < 0);
    c &= ~mask;
  }
  *ptr = (char*)p + 1;
  return c;
}

int32_t NextStrictUTF8(const char** ptr, const char* end) {
  if (!ptr || !end) {
    return -1;
  }
  const auto* p = reinterpret_cast<const uint8_t*>(*ptr);
  const auto* endPtr = reinterpret_cast<const uint8_t*>(end);
  if (!p || p >= endPtr) {
    return next_fail(ptr, end);
  }
  const uint8_t lead = *p;
  if (lead < 0x80) {
    *ptr = reinterpret_cast<const char*>(p + 1);
    return lead;
  }
  size_t length = 0;
  uint8_t secondMin = 0x80;
  uint8_t secondMax = 0xBF;
  if (lead >= 0xC2 && lead <= 0xDF) {
    length = 2;
  } else if (lead == 0xE0) {
    length = 3;
    secondMin = 0xA0;
  } else if (lead >= 0xE1 && lead <= 0xEC) {
    length = 3;
  } else if (lead == 0xED) {
    length = 3;
    secondMax = 0x9F;
  } else if (lead == 0xEE || lead == 0xEF) {
    length = 3;
  } else if (lead == 0xF0) {
    length = 4;
    secondMin = 0x90;
  } else if (lead >= 0xF1 && lead <= 0xF3) {
    length = 4;
  } else if (lead == 0xF4) {
    length = 4;
    secondMax = 0x8F;
  } else {
    return next_fail(ptr, end);
  }
  if (static_cast<size_t>(endPtr - p) < length) {
    return next_fail(ptr, end);
  }
  const uint8_t second = p[1];
  if (second < secondMin || second > secondMax) {
    return next_fail(ptr, end);
  }
  uint32_t scalar = lead & (0x7F >> length);
  scalar = (scalar << 6) | (second & 0x3F);
  for (size_t i = 2; i < length; ++i) {
    const uint8_t byte = p[i];
    if ((byte & 0xC0) != 0x80) {
      return next_fail(ptr, end);
    }
    scalar = (scalar << 6) | (byte & 0x3F);
  }
  *ptr = reinterpret_cast<const char*>(p + length);
  return static_cast<int32_t>(scalar);
}

std::string UTF::ToUTF8(int32_t unichar) {
  if ((uint32_t)unichar > 0x10FFFF) {
    return "";
  }
  if (unichar <= 127) {
    return {(char)unichar};
  }
  char tmp[4];
  char* p = tmp;
  size_t count = 1;
  while (unichar > 0x7F >> count) {
    *p++ = (char)(0x80 | (unichar & 0x3F));
    unichar >>= 6;
    count += 1;
  }
  char utf8[4];
  p = tmp;
  char* to = utf8 + count;
  while (p < tmp + count - 1) {
    *--to = *p++;
  }
  *--to = (char)(~(0xFF >> count) | unichar);
  return {utf8, count};
}

std::wstring UTF::ToUTF16(int32_t uni) {
  if (static_cast<uint32_t>(uni) > 0x10FFFF) {
    return L"";
  }
  size_t extra = (uni > 0xFFFF);
  wchar_t utf16[2];
  if (extra) {
    utf16[0] = static_cast<wchar_t>((0xD800 - 64) + (uni >> 10));
    utf16[1] = static_cast<wchar_t>(0xDC00 | (uni & 0x3FF));
  } else {
    utf16[0] = static_cast<wchar_t>(uni);
  }

  return {utf16, 1 + extra};
}
}  // namespace tgfx
