#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace eenk_dsn {

struct PerfCounters {
  uint32_t fsReadCalls = 0;
  uint32_t fsReadBytes = 0;
  uint32_t fsWriteCalls = 0;
  uint32_t fsWriteBytes = 0;
  uint32_t measureCalls = 0;
  uint32_t measureBytes = 0;
  uint32_t textCalls = 0;
  uint32_t bitmapCalls = 0;
  uint32_t bitmapBytes = 0;

  PerfCounters operator-(const PerfCounters& o) const {
    return {
        fsReadCalls - o.fsReadCalls,
        fsReadBytes - o.fsReadBytes,
        fsWriteCalls - o.fsWriteCalls,
        fsWriteBytes - o.fsWriteBytes,
        measureCalls - o.measureCalls,
        measureBytes - o.measureBytes,
        textCalls - o.textCalls,
        bitmapCalls - o.bitmapCalls,
        bitmapBytes - o.bitmapBytes,
    };
  }
};

// Lightweight structured logger that buffers telemetry in RAM and flushes to
// <appDir>/eenk.log via dsn_fs_write() (since dessen has no serial log syscall).
class PerfLog {
 public:
  static void init();
  static void logf(const char* fmt, ...);
  static void flush();

  static uint32_t nowSec();
  static PerfCounters& counters() { return _counters; }
  static PerfCounters snapshot() { return _counters; }

 private:
  static constexpr size_t kMaxLogBytes = 48u * 1024;
  static constexpr size_t kKeepTailBytes = 12u * 1024;

  static std::string _path;
  static std::string _buf;
  static PerfCounters _counters;
  static bool _dirty;
};

}  // namespace eenk_dsn
