// Single translation unit that instantiates the vendored stb image codecs.
// Everything else includes only our own image.hpp.
#include "stb_decode_memory.hpp"

namespace {
secretsimage::detail::DecodeMemory decode_memory(768U * 1024U * 1024U);
}

#define STBI_MALLOC(size) decode_memory.resize(nullptr, size)
#define STBI_REALLOC(pointer, size) decode_memory.resize(pointer, size)
#define STBI_FREE(pointer) decode_memory.release(pointer)
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_MAX_DIMENSIONS 32768
#define STB_IMAGE_IMPLEMENTATION
#define STBI_WINDOWS_UTF8
#include "stb_image.h"  // NOLINT

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"  // NOLINT
