#include "PerfLog.h"
#include "DessenFs.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>

extern "C" {
#include "dessen.h"
uint32_t eenk_heap_used(void);
uint32_t eenk_heap_capacity(void);
}

namespace eenk_dsn {

std::string PerfLog::_path;
std::string PerfLog::_buf;
PerfCounters PerfLog::_counters;
bool PerfLog::_dirty = false;

uint32_t PerfLog::nowSec() {
  return dsn_time();
}

void PerfLog::init() {
  _counters = PerfCounters{};
  _buf.clear();
  _path = appDir() + "/eenk.log";

  // Keep the tail of any previous log so multiple on-device runs stay visible.
  const size_t prevSize = fileSize(_path.c_str());
  if (prevSize > 0) {
    const size_t startOff = (prevSize > kKeepTailBytes) ? (prevSize - kKeepTailBytes) : 0;
    const size_t want = prevSize - startOff;
    std::string tail(want, '\0');
    int got = dsn_fs_read_at(_path.c_str(), static_cast<int>(_path.size()),
                             static_cast<unsigned>(startOff), &tail[0], static_cast<int>(want));
    if (got > 0) {
      tail.resize(static_cast<size_t>(got));
      if (startOff > 0) {
        size_t nl = tail.find('\n');
        if (nl != std::string::npos) tail.erase(0, nl + 1);
      }
      _buf = std::move(tail);
    }
  }

  // Don't count our own startup log read in app telemetry.
  _counters = PerfCounters{};
  logf("=== session start heap=%u/%uKB ===",
       static_cast<unsigned>(eenk_heap_used() / 1024),
       static_cast<unsigned>(eenk_heap_capacity() / 1024));
  flush();
}

void PerfLog::logf(const char* fmt, ...) {
  char line[320];
  const uint32_t t = nowSec();
  int prefix = std::snprintf(line, sizeof(line), "[t=%u] ", static_cast<unsigned>(t));
  if (prefix < 0) prefix = 0;
  if (prefix >= static_cast<int>(sizeof(line))) prefix = static_cast<int>(sizeof(line)) - 1;

  va_list ap;
  va_start(ap, fmt);
  int body = std::vsnprintf(line + prefix, sizeof(line) - static_cast<size_t>(prefix), fmt, ap);
  va_end(ap);

  int total = prefix + (body > 0 ? body : 0);
  if (total >= static_cast<int>(sizeof(line)) - 1) {
    total = static_cast<int>(sizeof(line)) - 2;
  }
  line[total++] = '\n';
  line[total] = '\0';

  if (_buf.size() + static_cast<size_t>(total) > kMaxLogBytes) {
    size_t cut = _buf.size() / 2;
    size_t nl = _buf.find('\n', cut);
    _buf.erase(0, nl != std::string::npos ? nl + 1 : cut);
  }
  _buf.append(line, static_cast<size_t>(total));
  _dirty = true;
}

void PerfLog::flush() {
  if (!_dirty || _path.empty()) return;
  dsn_fs_write(_path.c_str(), static_cast<int>(_path.size()),
               _buf.data(), static_cast<int>(_buf.size()));
  _dirty = false;
}

}  // namespace eenk_dsn
