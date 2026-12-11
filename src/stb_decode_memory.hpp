#pragma once

#include <cstddef>
#include <cstdlib>
#include <mutex>

namespace secretsimage::detail {

class DecodeMemory {
  public:
    explicit DecodeMemory(std::size_t limit) : limit_(limit) {}

    void *resize(void *pixels, std::size_t bytes) {
        if (bytes == 0) {
            release(pixels);
            return nullptr;
        }
        std::lock_guard lock(mutex_);
        auto *previous = pixels ? static_cast<Block *>(pixels) - 1 : nullptr;
        const std::size_t previous_size = previous ? previous->size : 0;
        if (previous && bytes <= previous_size - sizeof(Block))
            return pixels;
        // realloc may briefly hold both buffers. Count the old block until it succeeds.
        const std::size_t available = limit_ - used_;
        if (available < sizeof(Block) || bytes > available - sizeof(Block))
            return nullptr;
        const auto size = sizeof(Block) + bytes;
        auto *block = static_cast<Block *>(std::realloc(previous, size));
        if (!block)
            return nullptr;
        used_ = used_ - previous_size + size;
        block->size = size;
        return block + 1;
    }

    void release(void *pixels) {
        if (!pixels)
            return;
        auto *block = static_cast<Block *>(pixels) - 1;
        std::lock_guard lock(mutex_);
        used_ -= block->size;
        std::free(block);
    }

  private:
    struct alignas(std::max_align_t) Block {
        std::size_t size;
    };
    std::mutex mutex_;
    const std::size_t limit_;
    std::size_t used_ = 0;
};

} // namespace secretsimage::detail
