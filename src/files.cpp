#include "secretsimage/files.hpp"

#include <QDir>
#include <QFileInfo>
#include <fstream>
#ifdef _WIN32
#include <windows.h>
#endif

namespace secretsimage {
QString qpath(const Path &path) { return QString::fromStdU16String(path.u16string()); }

Result<std::vector<std::uint8_t>> read_bytes(const Path &path, std::size_t maximum) {
    std::ifstream file(path, std::ios::ate | std::ios::binary);
    const auto length = file.tellg();
    if (length <= 0 || static_cast<std::uintmax_t>(length) > maximum)
        return failure(ErrorCode::kIoError, "unreadable, empty or oversized input file");
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(length));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(length)) ||
        file.peek() != std::char_traits<char>::eof())
        return failure(ErrorCode::kIoError, "input changed or could not be read");
    return bytes;
}

Result<void> validate_destinations(const std::vector<Path> &inputs,
                                   const std::vector<Path> &outputs) {
    std::vector<Path> used = inputs;
    for (const auto &out : outputs) {
        if (out.empty())
            return failure(ErrorCode::kInvalidArgument, "empty output path");
        std::error_code ec;
        if (std::filesystem::is_symlink(std::filesystem::symlink_status(out, ec)) ||
            (std::filesystem::exists(out) && !std::filesystem::is_regular_file(out)))
            return failure(ErrorCode::kInvalidArgument, "output must be a regular file");
        for (const auto &other : used) {
            if (std::filesystem::exists(out) && std::filesystem::exists(other) &&
                std::filesystem::equivalent(out, other))
                return failure(ErrorCode::kInvalidArgument,
                               "input, output and report paths must be distinct");
            auto canonical = [](const Path &path) {
                return qpath(std::filesystem::weakly_canonical(std::filesystem::absolute(path)));
            };
#if defined(_WIN32) || defined(__APPLE__)
            constexpr auto sensitivity = Qt::CaseInsensitive;
#else
            constexpr auto sensitivity = Qt::CaseSensitive;
#endif
            if (canonical(out).compare(canonical(other), sensitivity) == 0)
                return failure(ErrorCode::kInvalidArgument, "duplicate input/output destination");
        }
        used.push_back(out);
    }
    return {};
}

StagedOutput::StagedOutput(Path destination) : destination_(std::move(destination)) {}

Result<void> StagedOutput::open() {
    const QString parent = QFileInfo(qpath(destination_)).absolutePath();
    if (!QDir().mkpath(parent))
        return failure(ErrorCode::kIoError, "cannot create output directory");
    directory_ = std::make_unique<QTemporaryDir>(QDir(parent).filePath(".secretsimage-XXXXXX"));
    if (!directory_->isValid())
        return failure(ErrorCode::kIoError, "cannot create private output staging directory");
    file_.setFileName(directory_->filePath("content"));
    if (!file_.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return failure(ErrorCode::kIoError, "cannot create output staging file");
    return {};
}
Result<void> StagedOutput::write(std::span<const std::uint8_t> bytes) {
    const auto size = static_cast<qint64>(bytes.size());
    if (file_.write(reinterpret_cast<const char *>(bytes.data()), size) != size)
        return failure(ErrorCode::kIoError, "failed to write staged output");
    return {};
}
Result<void> StagedOutput::commit() {
    if (!file_.flush() || file_.error() != QFileDevice::NoError)
        return failure(ErrorCode::kIoError, "failed to flush staged output");
    const Path source(file_.fileName().toStdU16String());
    file_.close();
#ifdef _WIN32
    if (!MoveFileExW(source.c_str(), destination_.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
#else
    std::error_code ec;
    std::filesystem::rename(source, destination_, ec);
    if (ec)
#endif
        return failure(ErrorCode::kIoError, "failed to publish staged output");
    return {};
}
} // namespace secretsimage
