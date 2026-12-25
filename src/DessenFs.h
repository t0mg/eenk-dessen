#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <eenk/EenkIo.h>

namespace eenk_dsn {

// Return the plugin's own writable folder from dsn_fs_app_dir() (e.g. "/plugins/eenk").
std::string appDir();

// Check whether a file exists and is readable via dsn_fs_read_at().
bool fileExists(const char* path);

// Determine exact file size via exponential + binary probing over dsn_fs_read_at().
// Returns 0 if the file is empty or unreadable.
size_t fileSize(const char* path);

// Read a full file of unknown size into `out` via dsn_fs_read_at() chunks.
// Returns false on I/O error, empty file, or if the file exceeds `maxBytes`.
bool readWholeFile(const char* path, std::vector<uint8_t>& out, size_t maxBytes = 2u * 1024 * 1024);

// List entries in `dirPath` via dsn_fs_list(). Directories keep a trailing '/'.
bool listDir(const char* dirPath, std::vector<std::string>& outEntries);

// Build a deterministic flat save path inside appDir() (no mkdir required):
//   "<appDir>/save-<slug>.sav"
std::string makeAppSavePath(const char* storyBinPath);

// Fast native 32-bit story hash backed by dsn_hash(DSN_HASH_SHA256).
uint32_t fastHash32(const uint8_t* data, size_t len);

// Persist/clear the active story path in <appDir>/active_story for auto-resume after sleep.
std::string loadActiveStory();
void saveActiveStory(const std::string& storyBinPath);
void clearActiveStory();

// Buffered seekable IReader backed by dsn_fs_read_at().
class DessenFileReader final : public eenk::IReader {
 public:
  explicit DessenFileReader(std::string path);

  size_t read(void* buf, size_t size) override;
  bool seek(size_t offset) override;
  size_t tell() const override { return _pos; }
  size_t size() const override;

 private:
  static constexpr size_t kBufSize = 2048;

  std::string _path;
  size_t _pos = 0;
  mutable size_t _cachedSize = 0;
  mutable bool _hasSize = false;
  uint8_t _buf[kBufSize] = {};
  size_t _bufStart = 0;
  size_t _bufLen = 0;
  bool _eof = false;
};

// Build eenk::FileSystemOps backed by dessen storage calls.
// Emulates renameFile(tmp, dst) via dsn_fs_write + dsn_fs_delete so EenkCore's
// SaveStore ENK3 save/recovery flow runs unmodified without a host fs_rename.
eenk::FileSystemOps makeEenkFileSystemOps();

}  // namespace eenk_dsn
