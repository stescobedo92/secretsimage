#include "secretsimage/audit.hpp"
#include <algorithm>
#include <fcntl.h>
#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "secretsimage/files.hpp"
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <sstream>

namespace secretsimage {
namespace {

std::string json_escape(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 8);
    for (char raw : text) {
        const auto ch = static_cast<unsigned char>(raw);
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (ch < 0x20U) {
                    char buffer[8];
                    std::snprintf(buffer, sizeof(buffer), "\\u%04x", static_cast<unsigned>(ch));
                    out += buffer;
                } else {
                    out += static_cast<char>(ch);
                }
        }
    }
    return out;
}

void append_box(std::ostringstream& out, const char* key, Box box) {
    out << '"' << key << "\":{\"x\":" << box.x << ",\"y\":" << box.y << ",\"width\":" << box.width
        << ",\"height\":" << box.height << '}';
}

}  // namespace

std::string utc_now_iso8601() {
    const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm utc{};
#if defined(_WIN32)
    if (gmtime_s(&utc, &now) != 0) return {};
#else
    if (gmtime_r(&now, &utc) == nullptr) return {};
#endif
    char buffer[32];
    if (std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &utc) == 0) return {};
    return buffer;
}

std::string audit_to_json(const AuditRecord& record) {
    std::ostringstream out;
    out << "{\n";
    out << "  \"tool\": \"secretsimage\",\n";
    out << "  \"version\": \"" << json_escape(record.tool_version) << "\",\n";
    out << "  \"timestamp_utc\": \"" << json_escape(record.timestamp_utc) << "\",\n";
    out << "  \"source\": \"" << json_escape(record.source) << "\",\n";
    out << "  \"input\": \"" << json_escape(record.input_label) << "\",\n";
    out << "  \"output\": \"" << json_escape(record.output_label) << "\",\n";
    out << "  \"foreground_app\": \"" << json_escape(record.foreground_app) << "\",\n";
    out << "  \"image_width\": " << record.image_width << ",\n";
    out << "  \"image_height\": " << record.image_height << ",\n";
    out << "  \"approval\": \"" << json_escape(record.approval) << "\",\n";
    out << "  \"profile_sha256\": \"" << json_escape(record.profile_sha256) << "\",\n";
    out << "  \"input_hash_kind\": \"" << json_escape(record.input_hash_kind) << "\",\n";
    out << "  \"output_hash_kind\": \"" << json_escape(record.output_hash_kind) << "\",\n";
    out << "  \"input_sha256\": \"" << json_escape(record.input_sha256) << "\",\n";
    out << "  \"output_sha256\": \"" << json_escape(record.output_sha256) << "\",\n";
    out << "  \"elapsed_ms\": " << record.elapsed_ms << ",\n";
    out << "  \"note\": \"secret values are never logged; only kind, box and length\",\n";
    out << "  \"findings\": [";
    for (std::size_t i = 0; i < record.findings.size(); ++i) {
        const Finding& finding = record.findings[i];
        if (i != 0) out << ',';
        out << "\n    {\"kind\": \"" << to_string(finding.kind)
            << "\", \"matched_length\": " << finding.matched_length << ", ";
        append_box(out, "box", finding.box);
        out << '}';
    }
    out << (record.findings.empty() ? "],\n" : "\n  ],\n");
    out << "  \"painted_boxes\": [";
    for (std::size_t i = 0; i < record.painted_boxes.size(); ++i) {
        if (i != 0) out << ',';
        out << "\n    {";
        append_box(out, "box", record.painted_boxes[i]);
        out << '}';
    }
    out << (record.painted_boxes.empty() ? "]\n" : "\n  ]\n");
    out << "}\n";
    return out.str();
}

Result<void> AuditLog::open(const Path &path) {
    if (file_.isOpen())
        return failure(ErrorCode::kIoError, "audit log already open");
#ifdef _WIN32
    HANDLE handle = CreateFileW(path.c_str(), FILE_APPEND_DATA | FILE_READ_ATTRIBUTES,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                                FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    BY_HANDLE_FILE_INFORMATION info{};
    if (handle == INVALID_HANDLE_VALUE)
        return failure(ErrorCode::kIoError, "cannot open audit log");
    if (GetFileType(handle) != FILE_TYPE_DISK || !GetFileInformationByHandle(handle, &info) ||
        info.nNumberOfLinks != 1 ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))) {
        CloseHandle(handle);
        return failure(ErrorCode::kIoError, "unsafe audit destination");
    }
    const int fd =
        _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_WRONLY | _O_BINARY | _O_APPEND);
    if (fd < 0)
        CloseHandle(handle);
#else
    const auto directory = std::filesystem::absolute(path).parent_path();
    const int parent = ::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (parent < 0)
        return failure(ErrorCode::kIoError, "cannot open audit directory");
    struct stat info{};
    const bool safe = ::fstat(parent, &info) == 0 && info.st_uid == ::geteuid() &&
                      (info.st_mode & (S_IWGRP | S_IWOTH)) == 0;
    const int fd =
        safe ? ::openat(parent, path.filename().c_str(),
                        O_CREAT | O_WRONLY | O_APPEND | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600)
             : -1;
    ::close(parent);
    if (fd >= 0 && (::fstat(fd, &info) || !S_ISREG(info.st_mode) || info.st_uid != ::geteuid() ||
                    info.st_nlink != 1)) {
        ::close(fd);
        return failure(ErrorCode::kIoError, "unsafe audit destination");
    }
#endif
    if (fd < 0)
        return failure(ErrorCode::kIoError, "cannot securely open audit destination");
    if (!file_.open(fd, QIODevice::WriteOnly | QIODevice::Unbuffered,
                    QFileDevice::AutoCloseHandle)) {
#ifdef _WIN32
        _close(fd);
#else
        ::close(fd);
#endif
        return failure(ErrorCode::kIoError, "cannot attach audit descriptor");
    }
    return {};
}

Result<void> AuditLog::append(const AuditRecord &record) {
    auto json = audit_to_json(record);
    std::replace(json.begin(), json.end(), '\n', ' ');
    json.push_back('\n');
    const auto length = static_cast<qint64>(json.size());
    if (file_.write(json.data(), length) != length || !file_.flush())
        return failure(ErrorCode::kIoError, "cannot persist audit record");
    return {};
}

Result<void> append_audit_json_line(const Path &path, const AuditRecord &record) {
    AuditLog log;
    if (auto open = log.open(path); !open)
        return open;
    return log.append(record);
}

Result<void> write_audit_json(const std::filesystem::path &path, const AuditRecord &record) {
    StagedOutput output(path);
    if (auto opened = output.open(); !opened)
        return opened;
    const auto json = audit_to_json(record);
    if (auto written =
            output.write({reinterpret_cast<const std::uint8_t *>(json.data()), json.size()});
        !written)
        return written;
    return output.commit();
}

}  // namespace secretsimage
