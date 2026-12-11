#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "secretsimage/error.hpp"
#include "secretsimage/image.hpp"
#include "secretsimage/ocr.hpp"
#include "secretsimage/pipeline.hpp"

namespace secretsimage {

// Optional process label for the clipboard audit. Window titles are never requested.
struct ForegroundApp {
    std::string process_name;   // e.g. "WINWORD.EXE", "Code", "firefox"
};

[[nodiscard]] ForegroundApp query_foreground_app() noexcept;

// Platform clipboard holding at most one image. Implementations exist for
// Windows (Win32), macOS (NSPasteboard) and Linux/X11 (CLIPBOARD selection).
class IClipboard {
  public:
    virtual ~IClipboard() = default;
    IClipboard(const IClipboard&) = delete;
    IClipboard& operator=(const IClipboard&) = delete;
    IClipboard(IClipboard&&) = delete;
    IClipboard& operator=(IClipboard&&) = delete;

    // Monotonic counter bumped by the OS on every clipboard change, or 0
    // when the platform cannot provide one (the watcher then falls back
    // to hashing the image bytes).
    [[nodiscard]] virtual std::uint64_t change_sequence() = 0;
    [[nodiscard]] virtual Result<std::optional<Image>> read_image() = 0;
    [[nodiscard]] virtual Result<void> write_image(const Image& image) = 0;
    // Gives event-driven backends (X11 selection ownership) a chance to
    // serve paste requests for content written earlier. Called regularly
    // by the watcher loop; no-op on Windows and macOS.
    virtual void pump_events() {}

  protected:
    IClipboard() = default;
};

[[nodiscard]] Result<std::unique_ptr<IClipboard>> make_platform_clipboard();

struct WatchOptions {
    PipelineOptions pipeline;
    // A host may present this private preview. True means the user explicitly
    // approved and the host successfully published the protected image.
    std::function<bool(const Image &, const PipelineResult &)> on_review_ready;
    std::filesystem::path audit_log_path;  // JSON lines; empty disables file logging
    int poll_interval_ms = 200;
    int timeout_seconds = 0;  // 0 = run until stopped by signal/callback
    // Invoked with a human readable status line (counts and kinds only,
    // never secret text). Return false to stop watching.
    std::function<bool(const std::string&)> on_event;
    std::filesystem::path profile_path;
};

// Observes external images and offers a private, sanitized preview. Passive
// monitoring cannot protect data another application already copied.
class ClipboardWatcher {
  public:
    ClipboardWatcher(std::unique_ptr<IClipboard> clipboard, IOcrEngine& ocr_engine,
                     WatchOptions options);

    [[nodiscard]] Result<void> run();
    void stop() noexcept;

    // Processes one clipboard change if pending. Exposed for tests and for
    // hosts that own their own event loop. Returns true if an image was
    // seen (redacted or already ours/clean).
    [[nodiscard]] Result<bool> poll_once();

  private:
    std::unique_ptr<IClipboard> clipboard_;
    IOcrEngine& ocr_engine_;
    WatchOptions options_;
    AuditLog audit_;
    std::uint64_t last_sequence_ = 0;
    bool have_sequence_ = false;
    std::string last_written_sha256_;
    std::string last_seen_sha256_;
    std::atomic<bool> stop_requested_{false};
};

}  // namespace secretsimage
