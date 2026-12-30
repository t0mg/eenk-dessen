#include "CatalogJson.h"

#include <algorithm>
#include <cstdint>
#include <cstring>

#include <eenk/EenkPackage.h>
#include <eenk/EenkZBlorb.h>

namespace eenk_dsn {

namespace {

std::string asciiLower(const std::string& s) {
  std::string out = s;
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
  }
  return out;
}

bool endsWithCI(const std::string& s, const char* suf) {
  const size_t n = std::strlen(suf);
  if (s.size() < n) return false;
  const size_t off = s.size() - n;
  for (size_t i = 0; i < n; ++i) {
    char a = s[off + i];
    char b = suf[i];
    if (a >= 'A' && a <= 'Z') a = static_cast<char>(a + ('a' - 'A'));
    if (b >= 'A' && b <= 'Z') b = static_cast<char>(b + ('a' - 'A'));
    if (a != b) return false;
  }
  return true;
}

bool startsWithCI(const std::string& s, const char* pre) {
  const size_t n = std::strlen(pre);
  if (s.size() < n) return false;
  for (size_t i = 0; i < n; ++i) {
    char a = s[i];
    char b = pre[i];
    if (a >= 'A' && a <= 'Z') a = static_cast<char>(a + ('a' - 'A'));
    if (b >= 'A' && b <= 'Z') b = static_cast<char>(b + ('a' - 'A'));
    if (a != b) return false;
  }
  return true;
}

void appendUtf8(std::string& out, uint32_t cp) {
  if (cp <= 0x7Fu) {
    out.push_back(static_cast<char>(cp));
  } else if (cp <= 0x7FFu) {
    out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
  } else if (cp <= 0xFFFFu) {
    out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
  } else if (cp <= 0x10FFFFu) {
    out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
  }
}

int hexVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
  if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
  return -1;
}

std::string percentDecode(const std::string& in) {
  std::string out;
  out.reserve(in.size());
  for (size_t i = 0; i < in.size(); ++i) {
    if (in[i] == '%' && i + 2 < in.size()) {
      int hi = hexVal(in[i + 1]);
      int lo = hexVal(in[i + 2]);
      if (hi >= 0 && lo >= 0) {
        out.push_back(static_cast<char>((hi << 4) | lo));
        i += 2;
        continue;
      }
    } else if (in[i] == '+') {
      out.push_back(' ');
      continue;
    }
    out.push_back(in[i]);
  }
  return out;
}

std::string trimWs(const std::string& s) {
  size_t a = 0;
  while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\n' || s[a] == '\r')) ++a;
  size_t b = s.size();
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\n' || s[b - 1] == '\r')) --b;
  return s.substr(a, b - a);
}

std::string rewriteGitHubBlobUrl(const std::string& url) {
  // Rewrite https://github.com/<owner>/<repo>/blob/<ref>/<path> to raw.githubusercontent.com
  // (on-device HTTPS has no CORS restriction and raw.githubusercontent.com returns raw bytes).
  const std::string prefix = "https://github.com/";
  if (url.rfind(prefix, 0) != 0) return url;
  const std::string rest = url.substr(prefix.size());
  const size_t s1 = rest.find('/');
  if (s1 == std::string::npos) return url;
  const size_t s2 = rest.find('/', s1 + 1);
  if (s2 == std::string::npos) return url;
  if (rest.compare(s2, 6, "/blob/") != 0) return url;
  const std::string ownerRepo = rest.substr(0, s2);
  const std::string refAndPath = rest.substr(s2 + 6);
  if (refAndPath.empty()) return url;
  return "https://raw.githubusercontent.com/" + ownerRepo + "/" + refAndPath;
}

std::string extractPackageUrlFromAction(const std::string& href) {
  if (href.empty()) return {};
  const std::string resolved = resolveCatalogUrl(kCatalogBaseUrl, href);
  const size_t qpos = resolved.find('?');
  if (qpos != std::string::npos) {
    size_t pos = qpos + 1;
    while (pos < resolved.size()) {
      size_t amp = resolved.find('&', pos);
      if (amp == std::string::npos) amp = resolved.size();
      const std::string pair = resolved.substr(pos, amp - pos);
      const size_t eq = pair.find('=');
      if (eq != std::string::npos && pair.substr(0, eq) == "url") {
        const std::string val = percentDecode(pair.substr(eq + 1));
        if (startsWithCI(val, "https://") || startsWithCI(val, "http://")) {
          return rewriteGitHubBlobUrl(val);
        }
      }
      pos = amp + 1;
    }
  }
  const std::string pathPart = (qpos == std::string::npos) ? resolved : resolved.substr(0, qpos);
  if (endsWithCI(pathPart, ".eenk")) {
    return rewriteGitHubBlobUrl(resolved);
  }
  return {};
}

void pushUnique(std::vector<std::string>& vec, const std::string& val) {
  if (val.empty()) return;
  for (const auto& existing : vec) {
    if (existing == val) return;
  }
  vec.push_back(val);
}

// Minimal recursive-descent JSON reader (RFC 8259) tailored to catalog.json.
class JsonCursor {
 public:
  JsonCursor(const char* data, size_t len) : _p(data), _end(data + len) {}

  void skipWs() {
    while (_p < _end && (*_p == ' ' || *_p == '\t' || *_p == '\n' || *_p == '\r')) ++_p;
  }

  bool eof() const { return _p >= _end; }

  bool peek(char c) {
    skipWs();
    return _p < _end && *_p == c;
  }

  bool consume(char c) {
    skipWs();
    if (_p >= _end || *_p != c) return false;
    ++_p;
    return true;
  }

  bool parseString(std::string& out) {
    out.clear();
    if (!consume('"')) return false;
    while (_p < _end) {
      char c = *_p++;
      if (c == '"') return true;
      if (c == '\\') {
        if (_p >= _end) return false;
        char e = *_p++;
        switch (e) {
          case '"': out.push_back('"'); break;
          case '\\': out.push_back('\\'); break;
          case '/': out.push_back('/'); break;
          case 'b': out.push_back('\b'); break;
          case 'f': out.push_back('\f'); break;
          case 'n': out.push_back('\n'); break;
          case 'r': out.push_back('\r'); break;
          case 't': out.push_back('\t'); break;
          case 'u': {
            uint32_t cp = 0;
            if (!readHex4(cp)) return false;
            if (cp >= 0xD800u && cp <= 0xDBFFu && _end - _p >= 6 &&
                _p[0] == '\\' && _p[1] == 'u') {
              _p += 2;
              uint32_t lo = 0;
              if (!readHex4(lo)) return false;
              if (lo >= 0xDC00u && lo <= 0xDFFFu) {
                cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
              }
            }
            appendUtf8(out, cp);
            break;
          }
          default:
            return false;
        }
      } else {
        out.push_back(c);
      }
    }
    return false;
  }

  bool skipValue(int depth = 0) {
    if (depth > 16) return false;
    skipWs();
    if (_p >= _end) return false;
    char c = *_p;
    if (c == '"') {
      std::string dummy;
      return parseString(dummy);
    }
    if (c == '{') {
      ++_p;
      if (consume('}')) return true;
      for (;;) {
        std::string key;
        if (!parseString(key) || !consume(':') || !skipValue(depth + 1)) return false;
        if (consume(',')) continue;
        return consume('}');
      }
    }
    if (c == '[') {
      ++_p;
      if (consume(']')) return true;
      for (;;) {
        if (!skipValue(depth + 1)) return false;
        if (consume(',')) continue;
        return consume(']');
      }
    }
    if (c == 't' && _end - _p >= 4 && std::memcmp(_p, "true", 4) == 0) {
      _p += 4;
      return true;
    }
    if (c == 'f' && _end - _p >= 5 && std::memcmp(_p, "false", 5) == 0) {
      _p += 5;
      return true;
    }
    if (c == 'n' && _end - _p >= 4 && std::memcmp(_p, "null", 4) == 0) {
      _p += 4;
      return true;
    }
    // Number
    if (c == '-' || (c >= '0' && c <= '9')) {
      while (_p < _end && ((*_p >= '0' && *_p <= '9') || *_p == '-' || *_p == '+' ||
                           *_p == '.' || *_p == 'e' || *_p == 'E')) {
        ++_p;
      }
      return true;
    }
    return false;
  }

 private:
  bool readHex4(uint32_t& out) {
    if (_end - _p < 4) return false;
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
      int d = hexVal(*_p++);
      if (d < 0) return false;
      v = (v << 4) | static_cast<uint32_t>(d);
    }
    out = v;
    return true;
  }

  const char* _p;
  const char* _end;
};

}  // namespace

std::string resolveCatalogUrl(const std::string& baseUrl, const std::string& rel) {
  if (rel.empty()) return {};
  if (startsWithCI(rel, "https://") || startsWithCI(rel, "http://")) return rel;

  // Split base into scheme+authority and path
  const size_t schemeEnd = baseUrl.find("://");
  if (schemeEnd == std::string::npos) return rel;
  const size_t pathStart = baseUrl.find('/', schemeEnd + 3);
  const std::string origin =
      (pathStart == std::string::npos) ? baseUrl : baseUrl.substr(0, pathStart);
  std::string basePath = (pathStart == std::string::npos) ? "/" : baseUrl.substr(pathStart);

  if (rel[0] == '/') {
    return origin + rel;
  }

  // Keep directory part of basePath
  const size_t lastSlash = basePath.find_last_of('/');
  if (lastSlash != std::string::npos) {
    basePath.resize(lastSlash + 1);
  } else {
    basePath = "/";
  }

  std::string combined = basePath + rel;
  std::string query;
  const size_t q = combined.find('?');
  if (q != std::string::npos) {
    query = combined.substr(q);
    combined.resize(q);
  }

  // Normalize "." and ".." path segments
  std::vector<std::string> segs;
  size_t i = 0;
  const bool trailingSlash = (!combined.empty() && combined.back() == '/');
  while (i < combined.size()) {
    while (i < combined.size() && combined[i] == '/') ++i;
    size_t j = i;
    while (j < combined.size() && combined[j] != '/') ++j;
    if (j > i) {
      std::string seg = combined.substr(i, j - i);
      if (seg == "..") {
        if (!segs.empty()) segs.pop_back();
      } else if (seg != ".") {
        segs.push_back(std::move(seg));
      }
    }
    i = j;
  }

  std::string norm;
  for (const auto& s : segs) {
    norm.push_back('/');
    norm += s;
  }
  if (norm.empty() || trailingSlash) norm.push_back('/');
  return origin + norm + query;
}

std::vector<std::string> htmlToParagraphs(const std::string& html) {
  std::vector<std::string> out;
  if (html.empty()) return out;

  // Convert tags: double <br> -> '\n', single <br> -> ' ', strip all other tags.
  std::string buf;
  buf.reserve(html.size());
  size_t i = 0;
  int pendingBrs = 0;

  auto flushBrs = [&]() {
    if (pendingBrs >= 2) {
      buf.push_back('\n');
    } else if (pendingBrs == 1) {
      buf.push_back(' ');
    }
    pendingBrs = 0;
  };

  while (i < html.size()) {
    if (html[i] == '<') {
      size_t close = html.find('>', i + 1);
      if (close == std::string::npos) break;
      std::string tag = asciiLower(trimWs(html.substr(i + 1, close - i - 1)));
      if (tag == "br" || tag == "br/" || tag == "br /") {
        ++pendingBrs;
      }
      i = close + 1;
      continue;
    }
    if (pendingBrs > 0) {
      if (html[i] == ' ' || html[i] == '\t' || html[i] == '\r' || html[i] == '\n') {
        ++i;
        continue;
      }
      flushBrs();
    }
    if (html[i] == '&') {
      size_t semi = html.find(';', i + 1);
      if (semi != std::string::npos && semi - i <= 8) {
        std::string ent = asciiLower(html.substr(i + 1, semi - i - 1));
        if (ent == "amp") { buf.push_back('&'); i = semi + 1; continue; }
        if (ent == "lt") { buf.push_back('<'); i = semi + 1; continue; }
        if (ent == "gt") { buf.push_back('>'); i = semi + 1; continue; }
        if (ent == "quot") { buf.push_back('"'); i = semi + 1; continue; }
        if (ent == "#39" || ent == "apos") { buf.push_back('\''); i = semi + 1; continue; }
        if (ent == "nbsp") { buf.push_back(' '); i = semi + 1; continue; }
      }
    }
    buf.push_back(html[i]);
    ++i;
  }

  // Split by '\n' into clean collapsed-whitespace paragraphs.
  size_t start = 0;
  while (start <= buf.size()) {
    size_t nl = buf.find('\n', start);
    if (nl == std::string::npos) nl = buf.size();
    std::string raw = buf.substr(start, nl - start);
    std::string clean;
    bool prevSpace = true;
    for (char c : raw) {
      if (c == ' ' || c == '\t' || c == '\r') {
        if (!prevSpace) {
          clean.push_back(' ');
          prevSpace = true;
        }
      } else {
        clean.push_back(c);
        prevSpace = false;
      }
    }
    while (!clean.empty() && clean.back() == ' ') clean.pop_back();
    if (!clean.empty()) out.push_back(std::move(clean));
    if (nl == buf.size()) break;
    start = nl + 1;
  }
  return out;
}

bool parseCatalogJson(const char* json, size_t len, std::vector<CatalogEntry>& out) {
  out.clear();
  if (!json || len == 0) return false;

  JsonCursor cur(json, len);
  if (!cur.consume('{')) return false;
  if (cur.consume('}')) return true;

  for (;;) {
    std::string slug;
    if (!cur.parseString(slug) || !cur.consume(':')) return false;
    if (!cur.consume('{')) return false;

    CatalogEntry entry;
    entry.slug = slug;
    std::string rawDesc;
    std::string rawThumb;
    std::string rawFormat;
    std::string actionHref;
    std::vector<std::string> rawFiles;
    std::vector<std::string> rawZCodeFiles;

    if (!cur.consume('}')) {
      for (;;) {
        std::string key;
        if (!cur.parseString(key) || !cur.consume(':')) return false;

        if (key == "title") {
          if (!cur.parseString(entry.title)) return false;
        } else if (key == "author") {
          if (!cur.parseString(entry.author)) return false;
        } else if (key == "description") {
          if (!cur.parseString(rawDesc)) return false;
        } else if (key == "website") {
          if (!cur.parseString(entry.website)) return false;
        } else if (key == "thumbnail") {
          if (!cur.parseString(rawThumb)) return false;
        } else if (key == "format") {
          if (!cur.parseString(rawFormat)) return false;
        } else if (key == "files" || key == "zcode_files") {
          auto& destList = (key == "zcode_files") ? rawZCodeFiles : rawFiles;
          if (!cur.consume('[')) return false;
          if (!cur.consume(']')) {
            for (;;) {
              std::string f;
              if (!cur.parseString(f)) return false;
              destList.push_back(std::move(f));
              if (cur.consume(',')) continue;
              if (!cur.consume(']')) return false;
              break;
            }
          }
        } else if (key == "action") {
          if (!cur.consume('{')) return false;
          if (!cur.consume('}')) {
            for (;;) {
              std::string akey;
              if (!cur.parseString(akey) || !cur.consume(':')) return false;
              if (akey == "label") {
                if (!cur.parseString(entry.actionLabel)) return false;
              } else if (akey == "href") {
                if (!cur.parseString(actionHref)) return false;
              } else {
                if (!cur.skipValue()) return false;
              }
              if (cur.consume(',')) continue;
              if (!cur.consume('}')) return false;
              break;
            }
          }
        } else {
          if (!cur.skipValue()) return false;
        }

        if (cur.consume(',')) continue;
        if (!cur.consume('}')) return false;
        break;
      }
    }

    entry.title = trimWs(entry.title);
    if (entry.title.empty()) entry.title = entry.slug;
    entry.author = trimWs(entry.author);
    entry.paragraphs = htmlToParagraphs(rawDesc);
    if (!rawThumb.empty()) {
      entry.thumbnailUrl = resolveCatalogUrl(kCatalogBaseUrl, rawThumb);
    }

    const std::string fmtLower = asciiLower(trimWs(rawFormat));
    if (fmtLower == "zcode" || fmtLower == "z-code" || fmtLower == "zblorb") {
      entry.isZCode = true;
    }

    entry.expectedFolder = eenk::folderNameFromTitle(entry.title.c_str(), entry.slug.c_str());
    pushUnique(entry.aliasFolders, entry.expectedFolder);
    pushUnique(entry.aliasFolders, eenk::folderNameFromTitle(entry.slug.c_str(), nullptr));

    const auto& chosenFiles = !rawZCodeFiles.empty() ? rawZCodeFiles : rawFiles;
    if (!rawZCodeFiles.empty()) {
      entry.isZCode = true;
    }

    if (!chosenFiles.empty()) {
      entry.installType = CatalogInstallType::Files;
      for (const auto& rf : chosenFiles) {
        const std::string resolved = resolveCatalogUrl(kCatalogBaseUrl, rf);
        const size_t q = resolved.find('?');
        const std::string clean = (q == std::string::npos) ? resolved : resolved.substr(0, q);
        const size_t sl = clean.find_last_of('/');
        const std::string base = (sl == std::string::npos) ? clean : clean.substr(sl + 1);
        if (eenk::isZStoryFilename(base.c_str())) {
          entry.isZCode = true;
          const size_t dot = base.find_last_of('.');
          if (dot != std::string::npos && dot > 0) {
            pushUnique(entry.aliasFolders,
                       eenk::folderNameFromTitle(base.substr(0, dot).c_str(), nullptr));
          }
        }
        entry.fileUrls.push_back(resolved);
      }
      // Capture upstream folder name (e.g. "love") for matching manually-copied stories.
      const size_t lastSlash = chosenFiles[0].find_last_of('/');
      if (lastSlash != std::string::npos && lastSlash > 0) {
        const size_t prevSlash = chosenFiles[0].find_last_of('/', lastSlash - 1);
        const std::string parent = (prevSlash == std::string::npos)
                                       ? chosenFiles[0].substr(0, lastSlash)
                                       : chosenFiles[0].substr(prevSlash + 1, lastSlash - prevSlash - 1);
        if (!parent.empty() && parent != ".." && parent != ".") {
          pushUnique(entry.aliasFolders, eenk::folderNameFromTitle(parent.c_str(), nullptr));
        }
      }
    } else {
      const std::string pkgUrl = extractPackageUrlFromAction(actionHref);
      if (!pkgUrl.empty()) {
        entry.installType = CatalogInstallType::EenkPackage;
        entry.packageUrl = pkgUrl;
      } else {
        entry.installType = CatalogInstallType::ExternalOnly;
      }
    }

    out.push_back(std::move(entry));

    if (cur.consume(',')) continue;
    if (!cur.consume('}')) return false;
    break;
  }

  return true;
}

}  // namespace eenk_dsn
