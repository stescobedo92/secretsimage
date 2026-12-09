#pragma once

#include "secretsimage/error.hpp"
#include <QFile>
#include <QTemporaryDir>
#include <filesystem>
#include <memory>
#include <span>
#include <vector>

namespace secretsimage {
using Path = std::filesystem::path;
QString qpath(const Path &path);
Result<std::vector<std::uint8_t>> read_bytes(const Path &path, std::size_t maximum);
Result<void> validate_destinations(const std::vector<Path> &inputs,
                                   const std::vector<Path> &outputs);

// Stage sanitized data beside its destination. Atomic replacement does not
// follow the destination's final symlink or truncate an existing hard link.
class StagedOutput {
  public:
    explicit StagedOutput(Path destination);
    Result<void> open();
    Result<void> write(std::span<const std::uint8_t> bytes);
    Result<void> commit();
    QIODevice *device() { return &file_; }

  private:
    Path destination_;
    std::unique_ptr<QTemporaryDir> directory_;
    QFile file_;
};
} // namespace secretsimage
