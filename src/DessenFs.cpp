#include "DessenFs.h"
#include "PerfLog.h"

#include <algorithm>
#include <cstring>

extern "C" {
#include "dessen.h"
}

namespace eenk_dsn {

namespace {

int trackedReadAt(const char* path, int plen, unsigned offset, void* data, int len) {
  int got = dsn_fs_read_at(path, plen, offset, data, len);
  PerfLog::counters().fsReadCalls++;
  if (got > 0) PerfLog::counters().fsReadBytes += static_cast<uint32_t>(got);
  return got;
}

class VectorWriter final : public eenk::IWriter {
 public:
  explicit VectorWriter(std::vector<uint8_t>& out) : _out(out) {}

  bool write(const void* data, size_t size) override {
    if (size == 0) return true;
    const auto* bytes = static_cast<const uint8_t*>(data);
    _out.insert(_out.end(), bytes, bytes + size);
    return true;
  }

 private:
  std::vector<uint8_t>& _out;
};

// Memory-backed staging for SaveStore's atomic ".tmp -> .sav" write pattern plus
// a read-through cache of the latest written save file. On dessen, dsn_fs_write()
// already writes a whole file in one host call, so staging ".tmp" in RAM avoids a
// redundant 2x SD write + FAT delete on every turn, and serving subsequent reads
// of existing checkpoints from RAM eliminates ~11 SD read syscalls per save.
std::string g_pendingTmpPath;
std::vector<uint8_t> g_pendingTmpBytes;

std::string g_saveCachePath;
std::vector<uint8_t> g_saveCacheBytes;

void clearPendingTmp() {
  g_pendingTmpPath.clear();
  std::vector<uint8_t>().swap(g_pendingTmpBytes);
}

void clearSaveCache(const char* path = nullptr) {
  if (!path || (!g_saveCachePath.empty() && g_saveCachePath == path)) {
    g_saveCachePath.clear();
    std::vector<uint8_t>().swap(g_saveCacheBytes);
  }
}

bool endsWithTmp(const char* path) {
  if (!path) return false;
  const size_t n = std::strlen(path);
  return n >= 4 && std::memcmp(path + n - 4, ".tmp", 4) == 0;
}

class MemoryReader final : public eenk::IReader {
 public:
  MemoryReader(const uint8_t* data, size_t len) : _data(data), _len(len) {}

  size_t read(void* buf, size_t size) override {
    if (!buf || size == 0 || _pos >= _len) return 0;
    const size_t take = std::min(size, _len - _pos);
    std::memcpy(buf, _data + _pos, take);
    _pos += take;
    return take;
  }

  bool seek(size_t offset) override {
    if (offset > _len) return false;
    _pos = offset;
    return true;
  }

  size_t tell() const override { return _pos; }
  size_t size() const override { return _len; }

 private:
  const uint8_t* _data;
  size_t _len;
  size_t _pos = 0;
};

bool writeWholeFile(const char* path, const uint8_t* data, size_t size) {
  if (!path || !path[0]) return false;
  const int plen = static_cast<int>(std::strlen(path));
  int rc = dsn_fs_write(path, plen, data, static_cast<int>(size));
  PerfLog::counters().fsWriteCalls++;
  if (rc >= 0) PerfLog::counters().fsWriteBytes += static_cast<uint32_t>(size);
  return rc >= 0;
}

}  // namespace

std::string appDir() {
  char buf[256];
  int n = dsn_fs_app_dir(buf, sizeof(buf) - 1);
  if (n <= 0) return "/app";
  buf[n] = '\0';
  while (n > 1 && buf[n - 1] == '/') buf[--n] = '\0';
  return std::string(buf, static_cast<size_t>(n));
}

bool fileExists(const char* path) {
  if (!path || !path[0]) return false;
  uint8_t probe = 0;
  int n = trackedReadAt(path, static_cast<int>(std::strlen(path)), 0, &probe, 1);
  return n >= 0;
}

size_t fileSize(const char* path) {
  if (!path || !path[0]) return 0;
  const int plen = static_cast<int>(std::strlen(path));
  uint8_t probe = 0;
  if (trackedReadAt(path, plen, 0, &probe, 1) <= 0) return 0;

  // Exponential gallop to find an upper bound past EOF.
  // Start at 32 KB when the file is at least that large to cut probe syscalls
  // on typical story/media files from ~20 down to ~6.
  size_t lo = 1;
  size_t hi = 32768;
  constexpr size_t kMaxProbe = 16u * 1024 * 1024;
  if (trackedReadAt(path, plen, static_cast<unsigned>(hi), &probe, 1) > 0) {
    lo = hi + 1;
    hi *= 2;
    while (hi < kMaxProbe) {
      int got = trackedReadAt(path, plen, static_cast<unsigned>(hi), &probe, 1);
      if (got <= 0) break;
      lo = hi + 1;
      hi = std::min(kMaxProbe, hi * 2);
    }
  }
  // Binary search exact EOF in [lo, hi].
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    int got = trackedReadAt(path, plen, static_cast<unsigned>(mid), &probe, 1);
    if (got > 0) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return lo;
}

bool readWholeFile(const char* path, std::vector<uint8_t>& out, size_t maxBytes) {
  out.clear();
  if (!path || !path[0] || maxBytes == 0) return false;
  const int plen = static_cast<int>(std::strlen(path));

  // Fast path: read up to 64 KB directly in a single SD syscall so fonts,
  // saves, and small stories skip fileSize()'s ~16-probe EOF binary search.
  constexpr size_t kChunk = 65536;
  const size_t firstCap = std::min(kChunk, maxBytes);
  out.resize(firstCap);
  const int firstGot = trackedReadAt(path, plen, 0, out.data(), static_cast<int>(firstCap));
  if (firstGot <= 0) {
    out.clear();
    return false;
  }
  if (static_cast<size_t>(firstGot) < firstCap) {
    out.resize(static_cast<size_t>(firstGot));
    return true;
  }
  if (firstCap == maxBytes) {
    uint8_t extra = 0;
    if (trackedReadAt(path, plen, static_cast<unsigned>(maxBytes), &extra, 1) > 0) {
      out.clear();
      return false;
    }
    return true;
  }

  // File is >= 64 KB: query exact size to pre-size once without doubling peak heap.
  const size_t sz = fileSize(path);
  if (sz == 0 || sz > maxBytes) {
    out.clear();
    return false;
  }
  out.resize(sz);

  size_t offset = static_cast<size_t>(firstGot);
  while (offset < sz) {
    size_t want = std::min(kChunk, sz - offset);
    int got = trackedReadAt(path, plen, static_cast<unsigned>(offset),
                            out.data() + offset, static_cast<int>(want));
    if (got <= 0) {
      out.clear();
      return false;
    }
    offset += static_cast<size_t>(got);
  }
  return true;
}

bool listDir(const char* dirPath, std::vector<std::string>& outEntries) {
  outEntries.clear();
  if (!dirPath || !dirPath[0]) return false;
  const int plen = static_cast<int>(std::strlen(dirPath));

  // Grow buffer if DSN_ERR_TOO_BIG is returned.
  for (size_t cap = 4096; cap <= 65536; cap *= 2) {
    std::vector<char> raw(cap);
    int n = dsn_fs_list(dirPath, plen, raw.data(), static_cast<int>(cap));
    if (n == DSN_ERR_TOO_BIG) continue;
    if (n < 0) return false;
    size_t start = 0;
    for (int i = 0; i < n; ++i) {
      if (raw[i] == '\n') {
        if (static_cast<size_t>(i) > start) {
          outEntries.emplace_back(raw.data() + start, static_cast<size_t>(i) - start);
        }
        start = static_cast<size_t>(i) + 1;
      }
    }
    if (start < static_cast<size_t>(n)) {
      outEntries.emplace_back(raw.data() + start, static_cast<size_t>(n) - start);
    }
    std::sort(outEntries.begin(), outEntries.end());
    return true;
  }
  return false;
}

std::string makeAppSavePath(const char* storyBinPath) {
  // Derive a flat filename inside appDir() using the story folder (if inside /stories/<folder>/...)
  // or basename stem, sanitized to safe filename characters.
  std::string path = storyBinPath ? storyBinPath : "story";
  size_t lastSlash = path.find_last_of('/');
  std::string stem = (lastSlash == std::string::npos) ? path : path.substr(lastSlash + 1);
  size_t dot = stem.find_last_of('.');
  if (dot != std::string::npos) stem.resize(dot);

  if (lastSlash != std::string::npos && lastSlash > 0) {
    size_t prevSlash = path.find_last_of('/', lastSlash - 1);
    std::string parent = (prevSlash == std::string::npos)
                             ? path.substr(0, lastSlash)
                             : path.substr(prevSlash + 1, lastSlash - prevSlash - 1);
    const std::string ad = appDir();
    const size_t adSlash = ad.find_last_of('/');
    const std::string appLeaf = (adSlash == std::string::npos) ? ad : ad.substr(adSlash + 1);
    if (!parent.empty() && parent != "stories" && parent != "eenk" && parent != appLeaf) {
      stem = parent;
    }
  }

  std::string clean;
  clean.reserve(stem.size());
  for (unsigned char c : stem) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '_') {
      clean.push_back(static_cast<char>(c));
    } else {
      clean.push_back('_');
    }
  }
  if (clean.empty()) clean = "story";
  if (clean.size() > 64) clean.resize(64);

  return appDir() + "/save-" + clean + ".sav";
}

uint32_t fastHash32(const uint8_t* data, size_t len) {
  if (!data || len == 0) return 0;
  uint8_t digest[32];
  if (dsn_hash(DSN_HASH_SHA256, data, static_cast<int>(len), digest, sizeof(digest)) == 32) {
    uint32_t h = static_cast<uint32_t>(digest[0]) | (static_cast<uint32_t>(digest[1]) << 8) |
                 (static_cast<uint32_t>(digest[2]) << 16) | (static_cast<uint32_t>(digest[3]) << 24);
    return h ? h : 1u;
  }
  // Fallback FNV-1a if host lacks crypto service
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < len; ++i) {
    h ^= data[i];
    h *= 16777619u;
  }
  return h;
}

std::string loadActiveStory() {
  const std::string p = appDir() + "/active_story";
  char buf[256];
  int n = trackedReadAt(p.c_str(), static_cast<int>(p.size()), 0, buf, static_cast<int>(sizeof(buf) - 1));
  if (n <= 0) return {};
  buf[n] = '\0';
  while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = '\0';
  if (n == 0 || !fileExists(buf)) return {};
  return std::string(buf, static_cast<size_t>(n));
}

void saveActiveStory(const std::string& storyBinPath) {
  if (storyBinPath.empty()) return;
  const std::string p = appDir() + "/active_story";
  writeWholeFile(p.c_str(), reinterpret_cast<const uint8_t*>(storyBinPath.data()), storyBinPath.size());
}

void clearActiveStory() {
  const std::string p = appDir() + "/active_story";
  dsn_fs_delete(p.c_str(), static_cast<int>(p.size()));
}

DessenFileReader::DessenFileReader(std::string path) : _path(std::move(path)) {}

size_t DessenFileReader::read(void* buf, size_t size) {
  if (!buf || size == 0 || _path.empty()) return 0;
  auto* dst = static_cast<uint8_t*>(buf);
  size_t total = 0;

  while (total < size) {
    if (_pos >= _bufStart && _pos < _bufStart + _bufLen) {
      size_t avail = (_bufStart + _bufLen) - _pos;
      size_t take = std::min(size - total, avail);
      std::memcpy(dst + total, _buf + (_pos - _bufStart), take);
      _pos += take;
      total += take;
      continue;
    }

    if (_eof && _pos >= _bufStart + _bufLen) break;

    // Large direct read bypasses internal buffer.
    if (size - total >= kBufSize) {
      int got = trackedReadAt(_path.c_str(), static_cast<int>(_path.size()),
                              static_cast<unsigned>(_pos), dst + total,
                              static_cast<int>(size - total));
      if (got <= 0) {
        _eof = true;
        break;
      }
      _pos += static_cast<size_t>(got);
      total += static_cast<size_t>(got);
      if (static_cast<size_t>(got) < size - total) _eof = true;
      continue;
    }

    int got = trackedReadAt(_path.c_str(), static_cast<int>(_path.size()),
                            static_cast<unsigned>(_pos), _buf, static_cast<int>(kBufSize));
    if (got <= 0) {
      _eof = true;
      break;
    }
    _bufStart = _pos;
    _bufLen = static_cast<size_t>(got);
    _eof = (_bufLen < kBufSize);
  }

  return total;
}

bool DessenFileReader::seek(size_t offset) {
  _pos = offset;
  if (_pos < _bufStart || _pos > _bufStart + _bufLen) {
    _eof = false;
  }
  return true;
}

size_t DessenFileReader::size() const {
  if (!_hasSize) {
    _cachedSize = fileSize(_path.c_str());
    _hasSize = true;
  }
  return _cachedSize;
}

eenk::FileSystemOps makeEenkFileSystemOps() {
  eenk::FileSystemOps ops;

  ops.fileExists = [](const char* path) -> bool {
    if (!path || !path[0]) return false;
    if (!g_saveCachePath.empty() && g_saveCachePath == path) return true;
    if (!g_pendingTmpPath.empty() && g_pendingTmpPath == path) return true;
    return fileExists(path);
  };

  ops.readStream = [](const char* path, const std::function<bool(eenk::IReader&)>& fn) -> bool {
    if (!path || !path[0]) return false;
    if (!g_saveCachePath.empty() && g_saveCachePath == path) {
      MemoryReader reader(g_saveCacheBytes.data(), g_saveCacheBytes.size());
      return fn(reader);
    }
    if (!g_pendingTmpPath.empty() && g_pendingTmpPath == path) {
      MemoryReader reader(g_pendingTmpBytes.data(), g_pendingTmpBytes.size());
      return fn(reader);
    }
    // Load the save file in a single fast read and cache it in RAM so subsequent
    // checkpoint rewrites during gameplay need 0 SD reads.
    std::vector<uint8_t> bytes;
    if (!readWholeFile(path, bytes, 512u * 1024)) return false;
    g_saveCachePath = path;
    g_saveCacheBytes = std::move(bytes);
    MemoryReader reader(g_saveCacheBytes.data(), g_saveCacheBytes.size());
    return fn(reader);
  };

  ops.writeStream = [](const char* path, const std::function<bool(eenk::IWriter&)>& fn) -> bool {
    if (!path || !path[0]) return false;
    std::vector<uint8_t> bytes;
    bytes.reserve(8192);
    VectorWriter writer(bytes);
    if (!fn(writer)) return false;
    // Stage ".tmp" saves in RAM; renameFile() performs the single real dsn_fs_write().
    if (endsWithTmp(path)) {
      g_pendingTmpPath = path;
      g_pendingTmpBytes = std::move(bytes);
      return true;
    }
    if (!writeWholeFile(path, bytes.data(), bytes.size())) return false;
    g_saveCachePath = path;
    g_saveCacheBytes = std::move(bytes);
    return true;
  };

  ops.renameFile = [](const char* oldPath, const char* newPath) -> bool {
    if (!oldPath || !newPath) return false;
    if (!g_pendingTmpPath.empty() && g_pendingTmpPath == oldPath) {
      if (!writeWholeFile(newPath, g_pendingTmpBytes.data(), g_pendingTmpBytes.size())) {
        clearPendingTmp();
        clearSaveCache(newPath);
        return false;
      }
      g_saveCachePath = newPath;
      g_saveCacheBytes = std::move(g_pendingTmpBytes);
      g_pendingTmpPath.clear();
      return true;
    }
    std::vector<uint8_t> bytes;
    if (!readWholeFile(oldPath, bytes, 512u * 1024)) return false;
    if (!writeWholeFile(newPath, bytes.data(), bytes.size())) {
      clearSaveCache(newPath);
      return false;
    }
    g_saveCachePath = newPath;
    g_saveCacheBytes = std::move(bytes);
    dsn_fs_delete(oldPath, static_cast<int>(std::strlen(oldPath)));
    return true;
  };

  ops.deleteFile = [](const char* path) -> bool {
    if (!path || !path[0]) return false;
    if (!g_pendingTmpPath.empty() && g_pendingTmpPath == path) {
      clearPendingTmp();
      return true;
    }
    // Skip redundant SD delete right before renameFile(path + ".tmp", path);
    // dsn_fs_write() overwrites `path` in a single host call.
    if (!g_pendingTmpPath.empty() && g_pendingTmpPath == std::string(path) + ".tmp") {
      return true;
    }
    clearSaveCache(path);
    return dsn_fs_delete(path, static_cast<int>(std::strlen(path))) >= 0;
  };

  return ops;
}

}  // namespace eenk_dsn
