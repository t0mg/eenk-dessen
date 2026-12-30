/**
 * plugin.js — eenk Story Manager for CrossPoint Reader WebUI (mount: "files")
 *
 * Features:
 *   - Compact drag-and-drop / file picker for .eenk packages (ZIP) and raw
 *     .bin + sidecar (.media, .epdfont) files, unpacking straight to /stories/<folder>/.
 *   - Unified story list merging installed /stories/ entries with the official
 *     eenk catalog, with Installed / Catalog / All filter tabs.
 *   - Catalog thumbnails + 1-bit ENKM .media thumbnail decoding (immediately on
 *     upload, and lazily on expand for existing local stories).
 *   - Click-to-expand rows showing the complete untruncated description, folder
 *     link, story website, save file download, reinstall, and delete actions.
 *   - Automatic save detection in the plugin directory (save-<folder>.sav) with
 *     1-click download via CrossPoint's /plugin endpoint.
 *
 * Pure helpers are exported on `module.exports` under Node.js for unit testing.
 */
(function (root) {
  'use strict';

  const CATALOG_URL = 'https://t0mg.github.io/eenk/catalog.json';
  const CATALOG_BASE_URL = 'https://t0mg.github.io/eenk/stories/';
  const STORIES_DIR = '/stories';
  const TEMP_DL_FILENAME = 'eenk_dl_tmp.bin';
  const GREEDY_MEDIA_MAX_BYTES = 128 * 1024;
  const MAX_PROBE_MEDIA_BYTES = 2 * 1024 * 1024;
  const LOCAL_META_STORAGE_KEY = 'eenk_local_meta_v1';

  /* ── String, hash & metadata helpers (matching EenkCore) ────────────── */

  function fnv1a32(str) {
    let hash = 2166136261;
    for (let i = 0; i < str.length; i++) {
      hash ^= str.charCodeAt(i);
      hash = Math.imul(hash, 16777619);
    }
    return hash >>> 0;
  }

  function sanitizeSlug(raw) {
    if (!raw) return '';
    return String(raw)
      .toLowerCase()
      .replace(/[^a-z0-9]+/g, '_')
      .replace(/^_+|_+$/g, '')
      .slice(0, 32);
  }

  const Z_STORY_EXT_RE = /\.(z[1-578]|zblorb|zlb)$/i;
  const ANY_STORY_EXT_RE = /\.(bin|z[1-578]|zblorb|zlb)$/i;

  function isZStoryFilename(name) {
    return typeof name === 'string' && Z_STORY_EXT_RE.test(name);
  }

  function humanizeStoryStem(name) {
    const base = String(name || '').replace(/^.*[\\/]/, '').replace(ANY_STORY_EXT_RE, '');
    const spaced = base.replace(/[_-]+/g, ' ').trim();
    if (!spaced) return 'Untitled Story';
    return spaced.charAt(0).toUpperCase() + spaced.slice(1);
  }

  function folderNameFromTitle(title, fallbackStem) {
    const slug = sanitizeSlug(title);
    if (slug) return slug;
    if (fallbackStem) {
      const stem = String(fallbackStem).replace(/\.(eenk|zip|bin|z[1-578]|zblorb|zlb)$/i, '');
      const fallback = sanitizeSlug(stem);
      if (fallback) return fallback;
    }
    return 'story';
  }

  /**
   * Derive the save filename used by eenk-dessen (DessenFs.cpp::makeAppSavePath).
   */
  function saveFileNameForStem(folderOrBinName) {
    const stem = String(folderOrBinName || '').replace(ANY_STORY_EXT_RE, '');
    const clean = stem.replace(/[^a-zA-Z0-9_-]/g, '_').slice(0, 64) || 'story';
    return 'save-' + clean + '.sav';
  }

  function hasUnsafeComponent(entryPath) {
    if (!entryPath || typeof entryPath !== 'string') return true;
    if (entryPath[0] === '/' || entryPath[0] === '\\') return true;
    const parts = entryPath.split(/[\\/]/);
    for (let i = 0; i < parts.length; i++) {
      const seg = parts[i];
      if (seg === '..') return true;
      if (seg === '' && i < parts.length - 1) return true;
    }
    return false;
  }

  /**
   * Classify a .eenk ZIP entry path for eenk (TargetHost::Eenk).
   * Matches lib/EenkCore/src/eenk/EenkPackage.cpp::planPackageEntry().
   */
  function planPackageEntry(entryPath) {
    const skip = { kind: 'skip', shouldExtract: false, destFileName: '' };
    if (hasUnsafeComponent(entryPath)) return skip;
    if (entryPath.endsWith('/') || entryPath.endsWith('\\')) return skip;
    if (/^__MACOSX[\\/]/i.test(entryPath)) return skip;

    const base = entryPath.replace(/^.*[\\/]/, '');
    if (!base || base.startsWith('.')) return skip;

    const lower = base.toLowerCase();
    if (lower.endsWith('.bin')) {
      return { kind: 'bin', shouldExtract: true, destFileName: 'story.bin' };
    }
    if (lower.endsWith('.media')) {
      return { kind: 'media', shouldExtract: true, destFileName: 'story.media' };
    }
    if (lower.endsWith('.epdfont')) {
      return { kind: 'epdfont', shouldExtract: true, destFileName: base };
    }
    return skip;
  }

  /**
   * Parse the 128-byte eenk StoryMetadata v1 header at offset 0 of a .bin file.
   */
  function parseStoryMetadata(input) {
    if (!input) return null;
    const bytes = input instanceof Uint8Array ? input : new Uint8Array(input);
    if (bytes.length < 128) return null;

    if (
      bytes[0] !== 0x65 ||
      bytes[1] !== 0x65 ||
      bytes[2] !== 0x6e ||
      bytes[3] !== 0x6b
    ) {
      return null;
    }

    const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    const version = view.getUint16(4, true);
    if (version !== 1) return null;

    const decoder = new TextDecoder('utf-8');
    const readNullStr = (start, len) => {
      const slice = bytes.subarray(start, start + len);
      const nul = slice.indexOf(0);
      return decoder.decode(nul >= 0 ? slice.subarray(0, nul) : slice).trim();
    };

    const title = readNullStr(8, 64);
    const author = readNullStr(72, 32);
    const compileTime = view.getUint32(104, true);
    const flags = view.getUint32(108, true);
    const fontLen = view.getUint8(112);
    let fontName = '';
    if (fontLen > 0 && fontLen <= 15) {
      fontName = readNullStr(113, fontLen);
    }

    return {
      title: title || 'Untitled Story',
      author: author || '',
      compileTime,
      flags,
      fontName,
      hasMedia: (flags & 1) !== 0,
    };
  }

  /**
   * Compute Treaty of Babel Z-code IFID from a 64-byte Z-machine header.
   */
  function computeZCodeIfid(zHdr) {
    if (!zHdr || zHdr.length < 64) return '';
    const view = new DataView(zHdr.buffer, zHdr.byteOffset, zHdr.byteLength);
    const rel = view.getUint16(0x02, false);
    const chk = view.getUint16(0x1c, false);
    let serial = '';
    for (let i = 0; i < 6; i++) {
      const ch = zHdr[0x12 + i];
      serial += ch >= 0x20 && ch < 0x7f ? String.fromCharCode(ch) : '-';
    }
    if (chk !== 0) {
      return 'ZCODE-' + rel + '-' + serial + '-' + chk.toString(16).toUpperCase().padStart(4, '0');
    }
    return 'ZCODE-' + rel + '-' + serial;
  }

  function decodeXmlTagText(xml, tagName) {
    const re = new RegExp('<' + tagName + '(?:\\s[^>]*)?>([\\s\\S]*?)<\\/' + tagName + '>', 'i');
    const m = xml.match(re);
    if (!m) return '';
    return decodeEntities(
      m[1]
        .replace(/<br\s*\/?>/gi, '\n')
        .replace(/<[^>]*>/g, '')
    )
      .replace(/\r/g, '')
      .trim();
  }

  function readFourCC(bytes, offset) {
    return String.fromCharCode(
      bytes[offset],
      bytes[offset + 1],
      bytes[offset + 2],
      bytes[offset + 3]
    );
  }

  function validRawZHeader(bytes, offset, availLen) {
    if (availLen < 64 || offset + 64 > bytes.length) return false;
    const ver = bytes[offset];
    if (ver < 1 || ver > 8 || ver === 6) return false;
    const view = new DataView(bytes.buffer, bytes.byteOffset + offset, 64);
    const highMem = view.getUint16(0x04, false);
    const staticMem = view.getUint16(0x0e, false);
    if (staticMem < 64) return false;
    if (availLen > 64 && staticMem > availLen) return false;
    if (highMem > 0 && highMem < staticMem) return false;
    return true;
  }

  function bytesToBase64DataUrl(mime, bytes) {
    if (!mime || !bytes || bytes.length === 0) return '';
    if (typeof Buffer !== 'undefined' && typeof Buffer.from === 'function') {
      return 'data:' + mime + ';base64,' + Buffer.from(bytes.buffer, bytes.byteOffset, bytes.byteLength).toString('base64');
    }
    if (typeof btoa === 'function') {
      let bin = '';
      const chunk = 0x8000;
      for (let i = 0; i < bytes.length; i += chunk) {
        bin += String.fromCharCode.apply(null, bytes.subarray(i, Math.min(bytes.length, i + chunk)));
      }
      return 'data:' + mime + ';base64,' + btoa(bin);
    }
    return '';
  }

  /**
   * Parse metadata (title, author, headline, description, IFID, Z-machine version)
   * and optional frontispiece cover art (PNG/JPEG) from a raw Z-code (.z1-.z5, .z7, .z8)
   * or Z-Blorb (.zblorb/.zlb) file. Matches lib/EenkZCore/src/eenk/EenkZBlorb.cpp.
   */
  function parseZStoryMetadata(input, fallbackName) {
    if (!input) return null;
    const bytes = input instanceof Uint8Array ? input : new Uint8Array(input);
    if (bytes.length < 64) return null;

    const out = {
      isZCode: true,
      isBlorb: false,
      zVersion: 0,
      release: 0,
      ifid: '',
      title: '',
      author: '',
      headline: '',
      paragraphs: [],
      coverImage: null,
    };

    const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);

    if (bytes.length >= 12 && readFourCC(bytes, 0) === 'FORM' && readFourCC(bytes, 8) === 'IFRS') {
      out.isBlorb = true;
      const formSize = view.getUint32(4, false);
      const formEnd = Math.min(bytes.length, 8 + formSize);
      const pictMap = new Map();
      let foundZcod = false;
      let fspcNum = null;

      let pos = 12;
      let guard = 0;
      while (pos + 8 <= formEnd && guard++ < 256) {
        const id = readFourCC(bytes, pos);
        const chunkLen = view.getUint32(pos + 4, false);
        const payload = pos + 8;
        if (payload + chunkLen > formEnd) break;

        if (id === 'ZCOD') {
          if (validRawZHeader(bytes, payload, chunkLen)) {
            foundZcod = true;
            out.zVersion = bytes[payload];
            out.release = view.getUint16(payload + 0x02, false);
            if (!out.ifid) {
              out.ifid = computeZCodeIfid(bytes.subarray(payload, payload + 64));
            }
          }
        } else if (id === 'RIdx' && chunkLen >= 4) {
          const count = Math.min(128, view.getUint32(payload, false));
          for (let i = 0; i < count && 4 + (i + 1) * 12 <= chunkLen; i++) {
            const off = payload + 4 + i * 12;
            if (readFourCC(bytes, off) === 'Pict') {
              const num = view.getUint32(off + 4, false);
              const start = view.getUint32(off + 8, false);
              pictMap.set(num, start);
            }
          }
        } else if ((id === 'Fspc' || id === 'FSPC') && chunkLen >= 4) {
          fspcNum = view.getUint32(payload, false);
        } else if (id === 'IFmd') {
          const xmlLen = Math.min(chunkLen, 65536);
          const xml = new TextDecoder('utf-8').decode(bytes.subarray(payload, payload + xmlLen));
          const title = decodeXmlTagText(xml, 'title');
          const author = decodeXmlTagText(xml, 'author');
          const headline = decodeXmlTagText(xml, 'headline');
          const desc = decodeXmlTagText(xml, 'description');
          const ifid = decodeXmlTagText(xml, 'ifid');
          if (title) out.title = title;
          if (author) out.author = author;
          if (headline) out.headline = headline;
          if (desc) {
            out.paragraphs = desc
              .split(/\n+/)
              .map((s) => s.replace(/\s+/g, ' ').trim())
              .filter(Boolean);
          }
          if (ifid) out.ifid = ifid;
        }

        pos = payload + chunkLen + (chunkLen & 1);
      }

      if (!foundZcod) return null;

      if (fspcNum !== null && pictMap.has(fspcNum)) {
        const pStart = pictMap.get(fspcNum);
        if (pStart + 8 <= formEnd) {
          const pId = readFourCC(bytes, pStart);
          const pLen = view.getUint32(pStart + 4, false);
          if ((pId === 'PNG ' || pId === 'JPEG') && pStart + 8 + pLen <= formEnd) {
            out.coverImage = {
              mime: pId === 'PNG ' ? 'image/png' : 'image/jpeg',
              bytes: bytes.slice(pStart + 8, pStart + 8 + pLen),
            };
          }
        }
      }
    } else if (validRawZHeader(bytes, 0, bytes.length)) {
      out.isBlorb = false;
      out.zVersion = bytes[0];
      out.release = view.getUint16(0x02, false);
      out.ifid = computeZCodeIfid(bytes.subarray(0, 64));
    } else {
      return null;
    }

    if (!out.title) {
      out.title = humanizeStoryStem(fallbackName);
    }
    if (!out.author) {
      out.author = out.isBlorb
        ? out.zVersion
          ? 'Z-Blorb (v' + out.zVersion + ')'
          : 'Z-Blorb'
        : 'Z-Machine v' + out.zVersion;
    }
    return out;
  }

  /**
   * Decode the 1-bit @thumbnail (or fallback @cover) bitmap from an ENKM .media sidecar.
   * Bit polarity: MSB-first, 1 = white (255), 0 = black ink (0).
   */
  function extractMediaCover(input) {
    if (!input) return null;
    const bytes = input instanceof Uint8Array ? input : new Uint8Array(input);
    if (bytes.length < 28) return null;
    if (
      bytes[0] !== 0x45 || // 'E'
      bytes[1] !== 0x4e || // 'N'
      bytes[2] !== 0x4b || // 'K'
      bytes[3] !== 0x4d    // 'M'
    ) {
      return null;
    }

    const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    const numEntries = Math.min(view.getUint32(4, true), 512);
    const thumbHash = fnv1a32('@thumbnail');
    const coverHash = fnv1a32('@cover');

    let thumbEntry = null;
    let coverEntry = null;
    let offset = 8;

    for (let i = 0; i < numEntries; i++) {
      if (offset + 20 > bytes.length) break;
      const hash = view.getUint32(offset, true);
      const blobOffset = view.getUint32(offset + 4, true);
      const size = view.getUint32(offset + 8, true);
      const width = view.getUint32(offset + 12, true);
      const height = view.getUint32(offset + 16, true);
      if (hash === thumbHash) {
        thumbEntry = { offset: blobOffset, size, width, height };
      } else if (hash === coverHash) {
        coverEntry = { offset: blobOffset, size, width, height };
      }
      offset += 20;
    }

    const target = thumbEntry || coverEntry;
    if (!target || target.width === 0 || target.height === 0) return null;
    if (target.width > 1024 || target.height > 1024) return null;
    const rowBytes = Math.ceil(target.width / 8);
    const minBytes = rowBytes * target.height;
    if (target.size < minBytes || target.offset + target.size > bytes.length) return null;

    return {
      width: target.width,
      height: target.height,
      data: bytes.slice(target.offset, target.offset + minBytes),
    };
  }

  function render1BitCoverToCanvas(canvas, cover) {
    if (!canvas || !cover) return;
    const { width, height, data } = cover;
    canvas.width = width;
    canvas.height = height;
    const ctx = canvas.getContext('2d');
    if (!ctx) return;
    const imgData = ctx.createImageData(width, height);
    const pixels = imgData.data;
    const rowBytes = Math.ceil(width / 8);

    for (let y = 0; y < height; y++) {
      const rowOff = y * rowBytes;
      for (let x = 0; x < width; x++) {
        const byteVal = data[rowOff + (x >> 3)];
        const isWhite = (byteVal & (1 << (7 - (x & 7)))) !== 0;
        const v = isWhite ? 255 : 0;
        const idx = (y * width + x) * 4;
        pixels[idx] = v;
        pixels[idx + 1] = v;
        pixels[idx + 2] = v;
        pixels[idx + 3] = 255;
      }
    }
    ctx.putImageData(imgData, 0, 0);
  }

  function formatSize(bytes) {
    if (!Number.isFinite(bytes) || bytes < 0) return '';
    if (bytes === 0) return '0 B';
    const units = ['B', 'KB', 'MB', 'GB'];
    let idx = 0;
    let val = bytes;
    while (val >= 1024 && idx < units.length - 1) {
      val /= 1024;
      idx++;
    }
    return (idx === 0 ? String(Math.round(val)) : val.toFixed(1)) + ' ' + units[idx];
  }

  function decodeEntities(str) {
    return String(str || '')
      .replace(/&nbsp;/gi, ' ')
      .replace(/&amp;/gi, '&')
      .replace(/&lt;/gi, '<')
      .replace(/&gt;/gi, '>')
      .replace(/&quot;/gi, '"')
      .replace(/&#39;/gi, "'");
  }

  function htmlToParagraphs(html) {
    if (!html) return [];
    const chunks = String(html).split(/<br\s*\/?>\s*<br\s*\/?>/i);
    const out = [];
    for (let i = 0; i < chunks.length; i++) {
      const text = decodeEntities(
        chunks[i].replace(/<br\s*\/?>/gi, ' ').replace(/<[^>]*>/g, '')
      )
        .replace(/\s+/g, ' ')
        .trim();
      if (text) out.push(text);
    }
    return out;
  }

  function stripHtmlToText(html) {
    return htmlToParagraphs(html).join(' ');
  }

  /* ── In-memory ZIP (.eenk) unpacker ─────────────────────────────────── */

  async function decompressDeflateRaw(compressedBytes) {
    if (typeof DecompressionStream === 'undefined') {
      throw new Error('This browser does not support DecompressionStream.');
    }
    const ds = new DecompressionStream('deflate-raw');
    const writer = ds.writable.getWriter();
    const writePromise = writer.write(compressedBytes).then(() => writer.close());

    const reader = ds.readable.getReader();
    const chunks = [];
    let totalLength = 0;
    try {
      for (;;) {
        const res = await reader.read();
        if (res.done) break;
        chunks.push(res.value);
        totalLength += res.value.length;
      }
      await writePromise;
    } finally {
      reader.releaseLock();
    }

    const out = new Uint8Array(totalLength);
    let offset = 0;
    for (let i = 0; i < chunks.length; i++) {
      out.set(chunks[i], offset);
      offset += chunks[i].length;
    }
    return out;
  }

  async function unpackZip(buffer, options) {
    const opts = options || {};
    const bytes = buffer instanceof Uint8Array ? buffer : new Uint8Array(buffer);
    if (bytes.length < 22) {
      throw new Error('Invalid archive: file is too small to be a ZIP/.eenk package.');
    }

    const jszip = opts.JSZip || (typeof root !== 'undefined' ? root.JSZip : null);
    if (typeof DecompressionStream === 'undefined' && jszip && typeof jszip.loadAsync === 'function') {
      const zip = await jszip.loadAsync(bytes);
      const out = [];
      const names = Object.keys(zip.files);
      for (let i = 0; i < names.length; i++) {
        const entry = zip.files[names[i]];
        if (entry.dir) continue;
        const data = await entry.async('uint8array');
        out.push({
          fullName: entry.name,
          name: entry.name.replace(/^.*[\\/]/, ''),
          data,
        });
      }
      return out;
    }

    const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    const minOff = Math.max(0, bytes.length - 65557);
    let eocdOffset = -1;
    for (let i = bytes.length - 22; i >= minOff; i--) {
      if (view.getUint32(i, true) === 0x06054b50) {
        const commentLen = view.getUint16(i + 20, true);
        if (i + 22 + commentLen === bytes.length) {
          eocdOffset = i;
          break;
        }
      }
    }
    if (eocdOffset === -1) {
      throw new Error('Invalid archive: End of Central Directory not found.');
    }

    const totalEntries = view.getUint16(eocdOffset + 10, true);
    const centralDirOffset = view.getUint32(eocdOffset + 16, true);
    const decoder = new TextDecoder('utf-8');
    const files = [];
    let cdPtr = centralDirOffset;

    for (let i = 0; i < totalEntries; i++) {
      if (cdPtr + 46 > bytes.length || view.getUint32(cdPtr, true) !== 0x02014b50) {
        throw new Error('Corrupted ZIP central directory entry at offset ' + cdPtr);
      }

      const method = view.getUint16(cdPtr + 10, true);
      const compSize = view.getUint32(cdPtr + 20, true);
      const nameLen = view.getUint16(cdPtr + 28, true);
      const extraLen = view.getUint16(cdPtr + 30, true);
      const commentLen = view.getUint16(cdPtr + 32, true);
      const localHeaderOffset = view.getUint32(cdPtr + 42, true);

      if (cdPtr + 46 + nameLen > bytes.length) {
        throw new Error('Truncated ZIP entry header.');
      }
      const fullName = decoder.decode(bytes.subarray(cdPtr + 46, cdPtr + 46 + nameLen));

      if (!fullName.endsWith('/') && !fullName.endsWith('\\')) {
        if (
          localHeaderOffset + 30 > bytes.length ||
          view.getUint32(localHeaderOffset, true) !== 0x04034b50
        ) {
          throw new Error('Invalid ZIP local header for ' + fullName);
        }
        const localNameLen = view.getUint16(localHeaderOffset + 26, true);
        const localExtraLen = view.getUint16(localHeaderOffset + 28, true);
        const dataOffset = localHeaderOffset + 30 + localNameLen + localExtraLen;
        if (dataOffset + compSize > bytes.length) {
          throw new Error('Truncated ZIP payload for ' + fullName);
        }

        const compressed = bytes.subarray(dataOffset, dataOffset + compSize);
        let fileData;
        if (method === 0) {
          fileData = compressed.slice();
        } else if (method === 8) {
          fileData = await decompressDeflateRaw(compressed);
        } else {
          throw new Error('Unsupported ZIP compression method ' + method + ' in ' + fullName);
        }

        files.push({
          fullName,
          name: fullName.replace(/^.*[\\/]/, ''),
          data: fileData,
        });
      }

      cdPtr += 46 + nameLen + extraLen + commentLen;
    }

    return files;
  }

  function prepareZCodeFiles(entries, fallbackStem) {
    if (!Array.isArray(entries) || entries.length === 0) {
      throw new Error('No story files provided.');
    }

    const planned = [];
    const seenDest = new Set();
    let storyFile = null;

    for (let i = 0; i < entries.length; i++) {
      const entry = entries[i];
      const rawPath = entry.fullName || entry.name || '';
      if (hasUnsafeComponent(rawPath) || rawPath.endsWith('/') || rawPath.endsWith('\\')) continue;
      if (/^__MACOSX[\\/]/i.test(rawPath)) continue;
      const base = rawPath.replace(/^.*[\\/]/, '');
      if (!base || base.startsWith('.')) continue;

      const data = entry.data instanceof Uint8Array ? entry.data : new Uint8Array(entry.data);
      if (isZStoryFilename(base) && !storyFile) {
        const destKey = base.toLowerCase();
        if (!seenDest.has(destKey)) {
          seenDest.add(destKey);
          storyFile = { kind: 'zcode', sourceName: base, destFileName: base, data };
          planned.push(storyFile);
        }
      } else if (/\.epdfont$/i.test(base)) {
        const destKey = base.toLowerCase();
        if (!seenDest.has(destKey)) {
          seenDest.add(destKey);
          planned.push({ kind: 'epdfont', sourceName: base, destFileName: base, data });
        }
      }
    }

    if (!storyFile) {
      throw new Error('No supported Z-code (.z1-.z5, .z7, .z8, .zblorb) file found.');
    }

    const meta = parseZStoryMetadata(storyFile.data, storyFile.sourceName);
    if (!meta) {
      throw new Error('Invalid Z-code or Z-Blorb story file (note: v6 graphics games are unsupported).');
    }

    planned.sort((a, b) => (a.kind === 'zcode' ? 0 : 1) - (b.kind === 'zcode' ? 0 : 1));
    const folderName = folderNameFromTitle(meta.title, fallbackStem || storyFile.sourceName);
    const totalBytes = planned.reduce((sum, f) => sum + f.data.length, 0);
    const thumbDataUrl = meta.coverImage
      ? bytesToBase64DataUrl(meta.coverImage.mime, meta.coverImage.bytes)
      : '';

    return {
      isZCode: true,
      title: meta.title,
      author: meta.author,
      paragraphs: meta.paragraphs || [],
      ifid: meta.ifid || '',
      compileTime: 0,
      fontName: '',
      hasMedia: false,
      folderName,
      files: planned,
      totalBytes,
      coverBitmap: null,
      thumbDataUrl,
    };
  }

  function prepareLooseFiles(entries, fallbackStem) {
    if (!Array.isArray(entries) || entries.length === 0) {
      throw new Error('No story files provided.');
    }

    // Check if selection is a Z-code story (no .bin present)
    let hasBin = false;
    let hasZ = false;
    for (let i = 0; i < entries.length; i++) {
      const base = (entries[i].fullName || entries[i].name || '').replace(/^.*[\\/]/, '');
      if (/\.bin$/i.test(base)) hasBin = true;
      else if (isZStoryFilename(base)) hasZ = true;
    }
    if (!hasBin && hasZ) {
      return prepareZCodeFiles(entries, fallbackStem);
    }

    const planned = [];
    const seenDest = new Set();
    let binFile = null;
    let mediaFile = null;

    for (let i = 0; i < entries.length; i++) {
      const entry = entries[i];
      const pathForPlan = entry.fullName || entry.name || '';
      const plan = planPackageEntry(pathForPlan);
      if (!plan.shouldExtract) continue;

      const destKey = plan.destFileName.toLowerCase();
      if (seenDest.has(destKey)) continue;
      seenDest.add(destKey);

      const data = entry.data instanceof Uint8Array ? entry.data : new Uint8Array(entry.data);
      const item = {
        kind: plan.kind,
        sourceName: entry.name || plan.destFileName,
        destFileName: plan.destFileName,
        data,
      };
      if (plan.kind === 'bin') binFile = item;
      if (plan.kind === 'media') mediaFile = item;
      planned.push(item);
    }

    if (!binFile) {
      throw new Error('No .bin or Z-code story file found in selection.');
    }

    const meta = parseStoryMetadata(binFile.data);
    if (!meta) {
      throw new Error('Invalid eenk story binary (missing "eenk" v1 header).');
    }

    const order = { bin: 0, media: 1, epdfont: 2 };
    planned.sort((a, b) => (order[a.kind] ?? 9) - (order[b.kind] ?? 9));

    const folderName = folderNameFromTitle(meta.title, fallbackStem || binFile.sourceName);
    const totalBytes = planned.reduce((sum, f) => sum + f.data.length, 0);
    const coverBitmap = mediaFile ? extractMediaCover(mediaFile.data) : null;

    return {
      isZCode: false,
      title: meta.title,
      author: meta.author,
      paragraphs: [],
      compileTime: meta.compileTime,
      fontName: meta.fontName,
      hasMedia: meta.hasMedia,
      folderName,
      files: planned,
      totalBytes,
      coverBitmap,
      thumbDataUrl: '',
    };
  }

  async function prepareStoryPackage(buffer, originalFileName, options) {
    const entries = await unpackZip(buffer, options);
    return prepareLooseFiles(entries, originalFileName);
  }

  /* ── Catalog resolution & unified story list merging ────────────────── */

  function resolveCorsFriendlyUrl(urlStr) {
    try {
      const parsed = new URL(urlStr);
      if (parsed.hostname === 'github.com') {
        const m = parsed.pathname.match(/^\/([^/]+)\/([^/]+)\/blob\/([^/]+)\/(.+)$/);
        if (m) {
          return 'https://cdn.jsdelivr.net/gh/' + m[1] + '/' + m[2] + '@' + m[3] + '/' + m[4];
        }
      }
      if (parsed.hostname === 'raw.githubusercontent.com') {
        const m = parsed.pathname.match(/^\/([^/]+)\/([^/]+)\/([^/]+)\/(.+)$/);
        if (m) {
          return 'https://cdn.jsdelivr.net/gh/' + m[1] + '/' + m[2] + '@' + m[3] + '/' + m[4];
        }
      }
      return urlStr;
    } catch (_) {
      return urlStr;
    }
  }

  function extractExternalPackageUrl(actionHref) {
    if (!actionHref) return null;
    try {
      const parsed = new URL(actionHref, CATALOG_BASE_URL);
      const u = parsed.searchParams.get('url');
      if (u && /^https?:\/\//i.test(u)) return u;
      if (/\.eenk(\?.*)?$/i.test(parsed.pathname)) return parsed.href;
    } catch (_) {
      return null;
    }
    return null;
  }

  function resolveCatalogEntry(slug, raw, baseUrl) {
    const base = baseUrl || CATALOG_BASE_URL;
    const entry = raw || {};
    const title = (entry.title || slug || 'Untitled').trim();
    const author = (entry.author || '').trim();
    const paragraphs = htmlToParagraphs(entry.description || '');
    const description = paragraphs.join(' ');
    const website = entry.website || '';
    const thumbnailUrl = entry.thumbnail ? new URL(entry.thumbnail, base).href : '';

    const rawZCodeFiles = Array.isArray(entry.zcode_files) ? entry.zcode_files.filter(Boolean) : [];
    const rawFiles =
      rawZCodeFiles.length > 0
        ? rawZCodeFiles
        : Array.isArray(entry.files)
        ? entry.files
        : [entry.bin, entry.media, entry.font].filter(Boolean);

    const fmt = String(entry.format || '').trim().toLowerCase();
    let isZCode =
      rawZCodeFiles.length > 0 || fmt === 'zcode' || fmt === 'z-code' || fmt === 'zblorb';

    const expectedFolderName = folderNameFromTitle(title, slug);
    const aliasFolders = new Set([expectedFolderName]);
    const slugFolder = sanitizeSlug(slug);
    if (slugFolder) aliasFolders.add(slugFolder);

    if (rawFiles.length > 0) {
      const fileUrls = rawFiles.map((f) => new URL(f, base).href);
      for (let i = 0; i < fileUrls.length; i++) {
        const cleanUrl = fileUrls[i].split('?')[0];
        const baseName = decodeURIComponent(cleanUrl.split('/').pop() || '');
        if (isZStoryFilename(baseName)) {
          isZCode = true;
          const stemSlug = sanitizeSlug(baseName.replace(Z_STORY_EXT_RE, ''));
          if (stemSlug) aliasFolders.add(stemSlug);
        }
      }
      const m = rawFiles[0].match(/([^/]+)\/[^/]+$/);
      if (m && m[1]) aliasFolders.add(sanitizeSlug(m[1]));

      return {
        slug,
        title,
        author,
        description,
        paragraphs,
        website,
        thumbnailUrl,
        isZCode,
        installType: 'files',
        fileUrls,
        packageUrl: null,
        actionLabel: 'Install',
        actionUrl: '',
        expectedFolderName,
        aliasFolders: Array.from(aliasFolders),
      };
    }

    const packageUrl = extractExternalPackageUrl(entry.action && entry.action.href);
    if (packageUrl) {
      return {
        slug,
        title,
        author,
        description,
        paragraphs,
        website,
        thumbnailUrl,
        isZCode,
        installType: 'eenk',
        fileUrls: [],
        packageUrl,
        actionLabel: (entry.action && entry.action.label) || 'Install',
        actionUrl: '',
        expectedFolderName,
        aliasFolders: Array.from(aliasFolders),
      };
    }

    return {
      slug,
      title,
      author,
      description,
      paragraphs,
      website,
      thumbnailUrl,
      isZCode,
      installType: 'external',
      fileUrls: [],
      packageUrl: null,
      actionLabel: (entry.action && entry.action.label) || 'Open',
      actionUrl: entry.action && entry.action.href ? new URL(entry.action.href, base).href : website,
      expectedFolderName,
      aliasFolders: Array.from(aliasFolders),
    };
  }

  /**
   * Merge installed /stories/ items, online catalog entries, save files, and
   * locally decoded metadata into a single unified list.
   */
  function mergeStoryEntries({ installed, catalog, saves, localMeta }) {
    const instList = Array.isArray(installed) ? installed : [];
    const catList = Array.isArray(catalog) ? catalog : [];
    const saveList = Array.isArray(saves) ? saves : [];
    const metaMap = localMeta || {};

    const saveByLower = new Map();
    for (let i = 0; i < saveList.length; i++) {
      const s = saveList[i];
      if (!s || !s.name || s.isDirectory) continue;
      if (/^save-.+\.sav$/i.test(s.name)) {
        saveByLower.set(s.name.toLowerCase(), { name: s.name, size: s.size || 0 });
      }
    }

    const findSaveForNames = (candidates) => {
      for (let i = 0; i < candidates.length; i++) {
        const c = candidates[i];
        if (!c) continue;
        const fname = saveFileNameForStem(c).toLowerCase();
        if (saveByLower.has(fname)) return saveByLower.get(fname);
      }
      return null;
    };

    const instBySlug = new Map();
    for (let i = 0; i < instList.length; i++) {
      const item = instList[i];
      const slug = sanitizeSlug(item.name.replace(ANY_STORY_EXT_RE, ''));
      if (slug && !instBySlug.has(slug)) {
        instBySlug.set(slug, item);
      }
    }

    const matchedInstNames = new Set();
    const unified = [];

    for (let i = 0; i < catList.length; i++) {
      const c = catList[i];
      let matchedInst = null;
      for (let j = 0; j < c.aliasFolders.length; j++) {
        const hit = instBySlug.get(c.aliasFolders[j]);
        if (hit && !matchedInstNames.has(hit.name)) {
          matchedInst = hit;
          matchedInstNames.add(hit.name);
          break;
        }
      }

      const local = matchedInst ? metaMap[matchedInst.name] : null;
      const saveCandidates = matchedInst ? [matchedInst.name].concat(c.aliasFolders) : c.aliasFolders;
      const saveFile = findSaveForNames(saveCandidates);

      unified.push({
        id: 'cat:' + c.slug,
        catalogOrder: i,
        title: c.title,
        author: c.author,
        paragraphs: c.paragraphs || [],
        website: c.website || '',
        thumbnailUrl: c.thumbnailUrl || '',
        thumbDataUrl: (local && local.thumbDataUrl) || '',
        coverBitmap: (local && local.coverBitmap) || null,
        isZCode: !!(c.isZCode || (local && local.isZCode) || (matchedInst && isZStoryFilename(matchedInst.name))),
        inCatalog: true,
        catalogEntry: c,
        isInstalled: !!matchedInst,
        installedItem: matchedInst
          ? {
              name: matchedInst.name,
              path: STORIES_DIR + '/' + matchedInst.name,
              isDirectory: !!matchedInst.isDirectory,
              size: matchedInst.size || 0,
            }
          : null,
        saveFile,
      });
    }

    for (let i = 0; i < instList.length; i++) {
      const item = instList[i];
      if (matchedInstNames.has(item.name)) continue;
      const local = metaMap[item.name] || null;
      const saveFile = findSaveForNames([item.name]);

      unified.push({
        id: 'local:' + item.name,
        catalogOrder: 10000 + i,
        title: (local && local.title) || (isZStoryFilename(item.name) ? humanizeStoryStem(item.name) : item.name),
        author: (local && local.author) || '',
        paragraphs: (local && Array.isArray(local.paragraphs)) ? local.paragraphs : [],
        website: '',
        thumbnailUrl: '',
        thumbDataUrl: (local && local.thumbDataUrl) || '',
        coverBitmap: (local && local.coverBitmap) || null,
        isZCode: !!((local && local.isZCode) || isZStoryFilename(item.name)),
        inCatalog: false,
        catalogEntry: null,
        isInstalled: true,
        installedItem: {
          name: item.name,
          path: STORIES_DIR + '/' + item.name,
          isDirectory: !!item.isDirectory,
          size: item.size || 0,
        },
        saveFile,
      });
    }

    return unified;
  }

  function filterStories(unified, filter) {
    if (filter === 'catalog') {
      return unified
        .filter((s) => s.inCatalog)
        .sort((a, b) => a.catalogOrder - b.catalogOrder);
    }
    const subset = filter === 'installed' ? unified.filter((s) => s.isInstalled) : unified.slice();
    return subset.sort((a, b) => a.title.localeCompare(b.title, undefined, { sensitivity: 'base' }));
  }

  /* ── CrossPoint WebUI SD card transport helpers ─────────────────────── */

  function getFetch(fetchFn) {
    const fn = fetchFn || (typeof fetch === 'function' ? fetch.bind(root) : null);
    if (!fn) throw new Error('fetch API is not available');
    return fn;
  }

  async function listDir(dirPath, fetchFn) {
    const fn = getFetch(fetchFn);
    const res = await fn('/api/files?path=' + encodeURIComponent(dirPath));
    if (res.status === 404) return [];
    if (!res.ok) {
      throw new Error('Failed to list ' + dirPath + ' (HTTP ' + res.status + ')');
    }
    const data = await res.json();
    return Array.isArray(data) ? data : [];
  }

  async function ensureDir(fullPath, fetchFn) {
    const fn = getFetch(fetchFn);
    const segments = String(fullPath || '')
      .split('/')
      .filter(Boolean);
    let parent = '/';
    for (let i = 0; i < segments.length; i++) {
      const name = segments[i];
      const body = new URLSearchParams({ name, path: parent });
      const res = await fn('/mkdir', {
        method: 'POST',
        headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
        body: body.toString(),
      });
      if (!res.ok) {
        const text = (await res.text().catch(() => '')) || '';
        if (!(res.status === 400 && /already exists/i.test(text))) {
          throw new Error(
            'Could not create ' +
              (parent === '/' ? '' : parent) +
              '/' +
              name +
              ': ' +
              (text || 'HTTP ' + res.status)
          );
        }
      }
      parent = (parent === '/' ? '' : parent) + '/' + name;
    }
  }

  async function uploadFile(destDir, fileName, bytes, fetchFn) {
    const fn = getFetch(fetchFn);
    const payload = bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes);
    const form = new FormData();
    form.append('file', new Blob([payload], { type: 'application/octet-stream' }), fileName);

    const url = '/upload?path=' + encodeURIComponent(destDir) + '&overwrite=1';
    const res = await fn(url, { method: 'POST', body: form });
    if (!res.ok) {
      const text = (await res.text().catch(() => '')) || '';
      throw new Error('Upload failed for ' + fileName + ': ' + (text || 'HTTP ' + res.status));
    }
  }

  async function deletePathRecursive(fullPath, isDirectory, fetchFn) {
    const fn = getFetch(fetchFn);
    if (isDirectory) {
      const children = await listDir(fullPath, fn);
      const childFiles = [];
      for (let i = 0; i < children.length; i++) {
        const c = children[i];
        if (!c || !c.name) continue;
        const childPath = fullPath.replace(/\/+$/, '') + '/' + c.name;
        if (c.isDirectory) {
          await deletePathRecursive(childPath, true, fn);
        } else {
          childFiles.push(childPath);
        }
      }
      if (childFiles.length > 0) {
        const body = new URLSearchParams({ paths: JSON.stringify(childFiles) });
        const r = await fn('/delete', {
          method: 'POST',
          headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
          body: body.toString(),
        });
        if (!r.ok) {
          const text = (await r.text().catch(() => '')) || '';
          throw new Error('Failed to remove story files: ' + (text || 'HTTP ' + r.status));
        }
      }
    }

    const body = new URLSearchParams({ path: fullPath });
    const res = await fn('/delete', {
      method: 'POST',
      headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
      body: body.toString(),
    });
    if (!res.ok) {
      const text = (await res.text().catch(() => '')) || '';
      throw new Error('Delete failed for ' + fullPath + ': ' + (text || 'HTTP ' + res.status));
    }
  }

  async function downloadRemoteBytes(url, options) {
    const opts = options || {};
    const fn = getFetch(opts.fetchFn);
    const api = opts.api || null;
    const onStatus = opts.onStatus || function () {};
    const resolvedUrl = resolveCorsFriendlyUrl(url);

    let browserErr = null;
    try {
      const res = await fn(resolvedUrl);
      if (!res.ok) {
        throw new Error('HTTP ' + res.status);
      }
      return new Uint8Array(await res.arrayBuffer());
    } catch (err) {
      browserErr = err;
    }

    if (api && typeof api.fetchToSd === 'function' && api.dir && typeof api.pluginFile === 'function') {
      const tmpPath = api.dir.replace(/\/+$/, '') + '/' + TEMP_DL_FILENAME;
      onStatus('Fetching via reader (bypassing CORS)…');
      await api.fetchToSd(resolvedUrl, tmpPath);
      try {
        const localRes = await fn(api.pluginFile(TEMP_DL_FILENAME), { cache: 'no-store' });
        if (!localRes.ok) {
          throw new Error('Failed to read staged download (HTTP ' + localRes.status + ')');
        }
        return new Uint8Array(await localRes.arrayBuffer());
      } finally {
        try {
          const delBody = new URLSearchParams({ path: tmpPath });
          const delRes = await fn('/delete', {
            method: 'POST',
            headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
            body: delBody.toString(),
          });
          if (!delRes.ok && typeof api.writeFile === 'function') {
            await api.writeFile(tmpPath, '');
          }
        } catch (_) {
          if (typeof api.writeFile === 'function') {
            try { await api.writeFile(tmpPath, ''); } catch (__) {}
          }
        }
      }
    }

    throw new Error('Could not download ' + url + ': ' + (browserErr ? browserErr.message : 'network error'));
  }

  async function fetchCatalog(options) {
    const opts = options || {};
    const fn = getFetch(opts.fetchFn);
    const api = opts.api || null;
    const allowRelay = opts.allowRelay !== false;
    const catalogUrl = opts.catalogUrl || CATALOG_URL;
    const baseUrl = opts.baseUrl || CATALOG_BASE_URL;

    let rawJson = null;
    let browserErr = null;
    try {
      const res = await fn(catalogUrl);
      if (!res.ok) throw new Error('HTTP ' + res.status);
      rawJson = await res.json();
    } catch (err) {
      browserErr = err;
    }

    if (!rawJson && allowRelay && api && typeof api.relay === 'function') {
      const relayed = await api.relay('GET', catalogUrl, { Accept: 'application/json' }, '');
      if (relayed && relayed.status >= 200 && relayed.status < 300 && relayed.body) {
        rawJson = JSON.parse(relayed.body);
      } else {
        throw new Error('Catalog relay failed (HTTP ' + (relayed ? relayed.status : '?') + ')');
      }
    }

    if (!rawJson || typeof rawJson !== 'object') {
      throw new Error(
        'Could not load story catalog: ' + (browserErr ? browserErr.message : 'invalid response')
      );
    }

    return Object.keys(rawJson).map((slug) => resolveCatalogEntry(slug, rawJson[slug], baseUrl));
  }

  function concatChunks(chunks, totalLength, limit) {
    const outLen = typeof limit === 'number' ? Math.min(totalLength, limit) : totalLength;
    const out = new Uint8Array(outLen);
    let offset = 0;
    for (let i = 0; i < chunks.length && offset < outLen; i++) {
      const c = chunks[i];
      const take = Math.min(c.length, outLen - offset);
      out.set(take === c.length ? c : c.subarray(0, take), offset);
      offset += take;
    }
    return out;
  }

  /**
   * Stream only the first `maxBytes` of a response and abort the connection
   * immediately once enough bytes arrive (e.g. 128 bytes for StoryMetadata).
   */
  async function readResponsePrefix(url, maxBytes, fetchFn) {
    const fn = getFetch(fetchFn);
    const controller = typeof AbortController !== 'undefined' ? new AbortController() : null;
    const res = await fn(url, controller ? { signal: controller.signal } : undefined);
    if (!res.ok) return null;

    if (!res.body || typeof res.body.getReader !== 'function') {
      const full = new Uint8Array(await res.arrayBuffer());
      return full.length > maxBytes ? full.subarray(0, maxBytes) : full;
    }

    const reader = res.body.getReader();
    const chunks = [];
    let total = 0;
    try {
      while (total < maxBytes) {
        const { value, done } = await reader.read();
        if (done) break;
        if (value && value.length) {
          chunks.push(value);
          total += value.length;
        }
      }
    } catch (err) {
      if (!err || err.name !== 'AbortError') throw err;
    } finally {
      try {
        if (controller) controller.abort();
      } catch (_) {}
      try {
        await reader.cancel();
      } catch (_) {}
      try {
        reader.releaseLock();
      } catch (_) {}
    }

    return concatChunks(chunks, total, maxBytes);
  }

  /**
   * Stream an ENKM .media file and abort as soon as the @thumbnail (or @cover)
   * payload finishes arriving — or immediately after reading the <1 KB header
   * if neither image lies within `maxBytes` (default 160 KB).
   */
  async function fetchMediaThumbnailStreaming(url, options) {
    const opts = options || {};
    const fn = getFetch(opts.fetchFn);
    const maxBytes = opts.maxBytes || MAX_PROBE_MEDIA_BYTES;
    const controller = typeof AbortController !== 'undefined' ? new AbortController() : null;
    const res = await fn(url, controller ? { signal: controller.signal } : undefined);
    if (!res.ok) return null;

    if (!res.body || typeof res.body.getReader !== 'function') {
      return extractMediaCover(new Uint8Array(await res.arrayBuffer()));
    }

    const reader = res.body.getReader();
    const chunks = [];
    let total = 0;
    let dirParsed = false;
    let dirEnd = 0;
    let chosen = null;
    let stopAt = 0;
    const thumbHash = fnv1a32('@thumbnail');
    const coverHash = fnv1a32('@cover');

    const abortNow = async () => {
      try {
        if (controller) controller.abort();
      } catch (_) {}
      try {
        await reader.cancel();
      } catch (_) {}
      try {
        reader.releaseLock();
      } catch (_) {}
    };

    try {
      for (;;) {
        const { value, done } = await reader.read();
        if (done) break;
        if (value && value.length) {
          chunks.push(value);
          total += value.length;
        }

        // Parse 8-byte ENKM header as soon as available
        if (dirEnd === 0 && total >= 8) {
          const hdr = concatChunks(chunks, total, 8);
          if (hdr[0] !== 0x45 || hdr[1] !== 0x4e || hdr[2] !== 0x4b || hdr[3] !== 0x4d) {
            await abortNow();
            return null;
          }
          const numEntries = Math.min(new DataView(hdr.buffer).getUint32(4, true), 512);
          dirEnd = 8 + numEntries * 20;
          if (numEntries === 0 || dirEnd > maxBytes) {
            await abortNow();
            return null;
          }
        }

        // Parse ENKM dictionary once its bytes have arrived (typically <1 KB)
        if (!dirParsed && dirEnd > 0 && total >= dirEnd) {
          dirParsed = true;
          const dirBuf = concatChunks(chunks, total, dirEnd);
          const view = new DataView(dirBuf.buffer, dirBuf.byteOffset, dirBuf.byteLength);
          const numEntries = (dirEnd - 8) / 20;
          let thumbEntry = null;
          let coverEntry = null;

          for (let i = 0; i < numEntries; i++) {
            const off = 8 + i * 20;
            const hash = view.getUint32(off, true);
            const blobOffset = view.getUint32(off + 4, true);
            const size = view.getUint32(off + 8, true);
            const width = view.getUint32(off + 12, true);
            const height = view.getUint32(off + 16, true);
            if (width === 0 || height === 0 || width > 1024 || height > 1024) continue;
            const minBytes = Math.ceil(width / 8) * height;
            if (size < minBytes) continue;
            if (hash === thumbHash) {
              thumbEntry = { offset: blobOffset, size: minBytes, end: blobOffset + minBytes, width, height };
            } else if (hash === coverHash) {
              coverEntry = { offset: blobOffset, size: minBytes, end: blobOffset + minBytes, width, height };
            }
          }

          if (thumbEntry && thumbEntry.end <= maxBytes) {
            chosen = thumbEntry;
          } else if (coverEntry && coverEntry.end <= maxBytes) {
            chosen = coverEntry;
          } else {
            // Neither @thumbnail nor @cover fits within the prefix budget -> abort early
            await abortNow();
            return null;
          }
          stopAt = chosen.end;
        }

        if (stopAt > 0 && total >= stopAt) {
          await abortNow();
          const full = concatChunks(chunks, total, stopAt);
          return {
            width: chosen.width,
            height: chosen.height,
            data: full.slice(chosen.offset, chosen.offset + chosen.size),
          };
        }

        if (total >= maxBytes) {
          await abortNow();
          break;
        }
      }
    } catch (err) {
      if (!err || err.name !== 'AbortError') {
        await abortNow();
        throw err;
      }
    }

    // Reached clean EOF before maxBytes (small .media file)
    await abortNow();
    if (chosen && total >= chosen.end) {
      const full = concatChunks(chunks, total, chosen.end);
      return {
        width: chosen.width,
        height: chosen.height,
        data: full.slice(chosen.offset, chosen.offset + chosen.size),
      };
    }
    return extractMediaCover(concatChunks(chunks, total));
  }

  /**
   * Lazily probe an installed story on SD for its real StoryMetadata (title/author)
   * and 1-bit ENKM @thumbnail from its .media sidecar, streaming only the needed
   * prefix bytes and aborting early to avoid full-file downloads over ESP32 Wi-Fi.
   */
  async function probeInstalledStoryOnSd(installedItem, options) {
    const opts = options || {};
    const fn = getFetch(opts.fetchFn);
    const needMeta = opts.needMeta !== false;
    const needMedia = opts.needMedia !== false;
    const maxMediaBytes = opts.maxMediaBytes || MAX_PROBE_MEDIA_BYTES;
    const out = {
      metaProbed: false,
      mediaProbed: false,
      isZCode: false,
      title: '',
      author: '',
      paragraphs: [],
      fontName: '',
      coverBitmap: null,
      thumbDataUrl: '',
    };

    let binPath = null;
    let mediaPath = null;
    let mediaSize = 0;
    let zPath = null;
    let zName = '';
    let zSize = 0;

    if (installedItem.isDirectory) {
      const children = await listDir(installedItem.path, fn);
      for (let i = 0; i < children.length; i++) {
        const c = children[i];
        if (!c || c.isDirectory || !c.name) continue;
        const low = c.name.toLowerCase();
        if (low.endsWith('.bin') && !binPath) {
          binPath = installedItem.path + '/' + c.name;
        } else if (low.endsWith('.media') && !mediaPath) {
          mediaPath = installedItem.path + '/' + c.name;
          mediaSize = c.size || 0;
        } else if (isZStoryFilename(c.name) && !zPath) {
          zPath = installedItem.path + '/' + c.name;
          zName = c.name;
          zSize = c.size || 0;
        }
      }
    } else if (/\.bin$/i.test(installedItem.name)) {
      binPath = installedItem.path;
      mediaPath = installedItem.path.replace(/\.bin$/i, '.media');
    } else if (isZStoryFilename(installedItem.name)) {
      zPath = installedItem.path;
      zName = installedItem.name;
      zSize = installedItem.size || 0;
    }

    // Z-code / Z-Blorb story probe
    if (!binPath && zPath) {
      out.isZCode = true;
      const isBlorbExt = /\.(zblorb|zlb)$/i.test(zName);
      if (isBlorbExt) {
        // Blorb IFmd + cover art live past the ZCOD chunk; read whole file if within budget.
        if (zSize === 0 || zSize <= maxMediaBytes) {
          try {
            const bytes = await readResponsePrefix('/download?path=' + encodeURIComponent(zPath), maxMediaBytes, fn);
            if (bytes && bytes.length >= 64) {
              const zm = parseZStoryMetadata(bytes, zName);
              if (zm) {
                out.title = zm.title;
                out.author = zm.author;
                out.paragraphs = zm.paragraphs || [];
                if (zm.coverImage) {
                  out.thumbDataUrl = bytesToBase64DataUrl(zm.coverImage.mime, zm.coverImage.bytes);
                }
                out.metaProbed = true;
                out.mediaProbed = true;
              }
            }
          } catch (_) {
            if (maxMediaBytes >= MAX_PROBE_MEDIA_BYTES) {
              out.metaProbed = true;
              out.mediaProbed = true;
            }
          }
        }
      } else {
        // Raw .z1-.z8 only needs the first 64 bytes!
        out.metaProbed = true;
        out.mediaProbed = true;
        try {
          const hdr = await readResponsePrefix('/download?path=' + encodeURIComponent(zPath), 64, fn);
          if (hdr && hdr.length >= 64) {
            const zm = parseZStoryMetadata(hdr, zName);
            if (zm) {
              out.title = zm.title;
              out.author = zm.author;
            }
          }
        } catch (_) {}
      }
      return out;
    }

    if (needMeta) {
      out.metaProbed = true;
      if (binPath) {
        try {
          const hdr = await readResponsePrefix('/download?path=' + encodeURIComponent(binPath), 128, fn);
          if (hdr) {
            const meta = parseStoryMetadata(hdr);
            if (meta) {
              out.title = meta.title;
              out.author = meta.author;
              out.fontName = meta.fontName;
            }
          }
        } catch (_) {}
      }
    }

    if (needMedia) {
      if (!mediaPath) {
        out.mediaProbed = true;
      } else if (mediaSize === 0 || mediaSize <= maxMediaBytes) {
        // Only mark mediaProbed when we actually attempted within the full cap
        // or found a thumbnail; large files skipped during greedy pass stay eligible on expand.
        try {
          out.coverBitmap = await fetchMediaThumbnailStreaming(
            '/download?path=' + encodeURIComponent(mediaPath),
            { fetchFn: fn, maxBytes: maxMediaBytes }
          );
          if (out.coverBitmap || maxMediaBytes >= MAX_PROBE_MEDIA_BYTES) {
            out.mediaProbed = true;
          }
        } catch (_) {
          if (maxMediaBytes >= MAX_PROBE_MEDIA_BYTES) out.mediaProbed = true;
        }
      }
    }

    return out;
  }

  async function installPreparedStory(pkg, options) {
    const opts = options || {};
    const fn = getFetch(opts.fetchFn);
    const onProgress = opts.onProgress || function () {};
    const destDir = STORIES_DIR + '/' + pkg.folderName;

    onProgress({ phase: 'mkdir', label: 'Preparing ' + destDir + '…', pct: 5 });
    await ensureDir(destDir, fn);

    const totalFiles = pkg.files.length;
    const totalBytes = Math.max(1, pkg.totalBytes || 1);
    let doneBytes = 0;

    for (let i = 0; i < totalFiles; i++) {
      const file = pkg.files[i];
      const pct = Math.min(95, 10 + Math.round((doneBytes / totalBytes) * 85));
      onProgress({
        phase: 'upload',
        label:
          'Uploading ' +
          file.destFileName +
          ' (' +
          (i + 1) +
          '/' +
          totalFiles +
          ', ' +
          formatSize(file.data.length) +
          ')…',
        pct,
      });
      await uploadFile(destDir, file.destFileName, file.data, fn);
      doneBytes += file.data.length;
    }

    onProgress({ phase: 'done', label: 'Installed "' + pkg.title + '"', pct: 100 });
    return {
      isZCode: !!pkg.isZCode,
      title: pkg.title,
      author: pkg.author,
      paragraphs: pkg.paragraphs || [],
      folderName: pkg.folderName,
      destDir,
      fileCount: totalFiles,
      totalBytes: pkg.totalBytes,
      coverBitmap: pkg.coverBitmap || null,
      thumbDataUrl: pkg.thumbDataUrl || '',
    };
  }

  async function installCatalogEntry(entry, options) {
    const opts = options || {};
    const fn = getFetch(opts.fetchFn);
    const api = opts.api || null;
    const onProgress = opts.onProgress || function () {};

    if (entry.installType === 'eenk' && entry.packageUrl) {
      onProgress({ phase: 'download', label: 'Downloading ' + entry.title + '…', pct: 10 });
      const bytes = await downloadRemoteBytes(entry.packageUrl, {
        fetchFn: fn,
        api,
        onStatus: (msg) => onProgress({ phase: 'download', label: msg, pct: 20 }),
      });
      onProgress({ phase: 'unpack', label: 'Unpacking .eenk package…', pct: 35 });
      const pkg = await prepareStoryPackage(bytes, entry.slug + '.eenk');
      return installPreparedStory(pkg, {
        fetchFn: fn,
        onProgress: (p) =>
          onProgress({
            phase: p.phase,
            label: p.label,
            pct: 40 + Math.round((p.pct || 0) * 0.6),
          }),
      });
    }

    if (entry.installType === 'files' && entry.fileUrls.length > 0) {
      const downloaded = [];
      for (let i = 0; i < entry.fileUrls.length; i++) {
        const url = entry.fileUrls[i];
        const fileName = decodeURIComponent(url.split('/').pop() || 'file');
        const pct = Math.round(((i + 0.2) / entry.fileUrls.length) * 40);
        onProgress({
          phase: 'download',
          label: 'Downloading ' + fileName + ' (' + (i + 1) + '/' + entry.fileUrls.length + ')…',
          pct,
        });
        const data = await downloadRemoteBytes(url, {
          fetchFn: fn,
          api,
          onStatus: (msg) => onProgress({ phase: 'download', label: msg, pct }),
        });
        downloaded.push({ name: fileName, fullName: fileName, data });
      }
      const pkg = prepareLooseFiles(downloaded, entry.slug);
      return installPreparedStory(pkg, {
        fetchFn: fn,
        onProgress: (p) =>
          onProgress({
            phase: p.phase,
            label: p.label,
            pct: 45 + Math.round((p.pct || 0) * 0.55),
          }),
      });
    }

    throw new Error('"' + entry.title + '" must be converted locally with eenky first.');
  }

  /* ── Browser UI (CrossPoint dark & light theme native) ──────────────── */

  function isCaptivePortalBrowser(userAgent) {
    const ua =
      typeof userAgent === 'string'
        ? userAgent
        : typeof navigator !== 'undefined' && navigator && navigator.userAgent
        ? String(navigator.userAgent)
        : '';
    if (!ua) return false;
    // Android CaptivePortalLogin WebView blocks <input type="file"> (omits onShowFileChooser).
    if (/\bAndroid\b/i.test(ua) && /(;\s*wv\)|Version\/[\d.]+\s+Chrome\/)/i.test(ua)) {
      return true;
    }
    // iOS / iPadOS Captive Network Assistant (WebKit without Safari/ or third-party browser token).
    if (
      /(iPhone|iPad|iPod)/i.test(ua) &&
      /AppleWebKit/i.test(ua) &&
      !/Safari\//i.test(ua) &&
      !/CriOS|FxiOS|EdgiOS|OPiOS/i.test(ua)
    ) {
      return true;
    }
    // macOS Captive Network Assistant.
    if (/CaptiveNetworkSupport/i.test(ua)) {
      return true;
    }
    return false;
  }

  function injectStyles() {
    if (typeof document === 'undefined') return;
    if (document.getElementById('eenk-plugin-styles')) return;
    const style = document.createElement('style');
    style.id = 'eenk-plugin-styles';
    style.textContent = [
      /* Prevent CSS Grid auto-track blowout on mobile viewports when long story titles load */
      '#plugin-container { grid-template-columns:minmax(0, 1fr); }',
      '.eenk-card { min-width:0; width:100%; max-width:100%; box-sizing:border-box; overflow-x:hidden; }',
      '.eenk-card *, .eenk-card *::before, .eenk-card *::after { box-sizing:border-box; }',
      '@media (max-width: 640px) { .eenk-card { padding:20px 16px; } }',

      '.eenk-head { display:flex; justify-content:space-between; align-items:center; gap:10px; flex-wrap:wrap; min-width:0; }',
      '.eenk-head-left { min-width:0; flex:1 1 auto; }',
      '.eenk-head-left h2 { margin:0; font-size:1.15em; overflow-wrap:break-word; }',
      '.eenk-sub { margin:2px 0 0 0; font-size:0.82em; color:var(--muted-color, var(--label-color, #666)); }',
      '.eenk-head-actions { display:flex; align-items:center; gap:6px; flex-shrink:0; }',
      '.eenk-body { margin-top:12px; min-width:0; max-width:100%; }',
      '.eenk-body.collapsed { display:none; }',

      /* Buttons matching CrossPoint web.css light & dark tokens */
      '.eenk-btn { padding:5px 10px; border-radius:6px; border:1px solid var(--control-border, var(--border-color, #bbb)); background:transparent; color:var(--font-color, inherit); font-size:0.82em; font-weight:500; cursor:pointer; text-decoration:none; display:inline-flex; align-items:center; gap:4px; line-height:1.3; white-space:nowrap; }',
      '.eenk-btn:hover:not(:disabled) { background:var(--bg, rgba(128,128,128,0.08)); border-color:var(--accent-color, #3d6652); }',
      '.eenk-btn:disabled { opacity:0.45; cursor:not-allowed; }',
      '.eenk-btn-primary { background:var(--button-bg, #4a7a62); border-color:var(--button-bg, #4a7a62); color:var(--button-text, #fff); font-weight:600; }',
      '.eenk-btn-primary:hover:not(:disabled) { background:var(--button-hover, var(--accent-hover-color, #3d6652)); border-color:var(--button-hover, var(--accent-hover-color, #3d6652)); }',
      '.eenk-btn-soft { background:var(--accent-color-10, rgba(61,102,82,0.12)); border-color:var(--accent-color, #3d6652); color:var(--accent-color, #3d6652); }',
      '.eenk-btn-soft:hover:not(:disabled) { filter:brightness(1.08); }',
      '.eenk-btn-danger { background:var(--danger-bg, rgba(180,35,24,0.1)); border-color:var(--danger-border, #b42318); color:var(--danger-color, #b42318); }',
      '.eenk-btn-danger:hover:not(:disabled) { filter:brightness(1.1); }',

      /* Compact upload drop bar (native <label> around visually-hidden <input type="file">) */
      '.eenk-drop { position:relative; display:flex; align-items:center; justify-content:center; gap:8px; max-width:100%; border:1.5px dashed var(--control-border, var(--border-color, #bbb)); border-radius:8px; padding:10px 12px; text-align:center; cursor:pointer; transition:border-color .15s, background-color .15s; margin-bottom:10px; font-size:0.86em; color:var(--label-color, inherit); }',
      '.eenk-drop:hover:not(.disabled), .eenk-drop.dragover { border-color:var(--accent-color, #3d6652); background:var(--accent-color-10, rgba(61,102,82,0.1)); color:var(--title-color, inherit); }',
      '.eenk-drop.disabled { opacity:0.55; cursor:not-allowed; }',
      '.eenk-drop-text { min-width:0; overflow-wrap:break-word; }',
      '.eenk-drop strong { color:var(--title-color, inherit); }',
      '.eenk-file-input { position:absolute; width:1px; height:1px; padding:0; margin:-1px; overflow:hidden; clip:rect(0, 0, 0, 0); clip-path:inset(50%); white-space:nowrap; border:0; opacity:0; pointer-events:none; }',

      /* Captive portal upload notice */
      '.eenk-notice { border:1px solid var(--warning-border, #e7d4a8); background:var(--warning-bg, rgba(181,142,62,0.1)); color:var(--warning-text, var(--font-color, inherit)); border-radius:8px; padding:10px 12px; margin-bottom:10px; font-size:0.84em; line-height:1.45; overflow-wrap:break-word; }',
      '.eenk-notice strong { display:block; margin-bottom:2px; }',
      '.eenk-notice code { font-family:ui-monospace, SFMono-Regular, Menlo, monospace; font-size:0.95em; overflow-wrap:anywhere; }',

      /* Status banner */
      '.eenk-banner { border-radius:6px; padding:8px 10px; margin-bottom:10px; font-size:0.84em; display:none; max-width:100%; overflow-wrap:break-word; }',
      '.eenk-banner.show { display:block; }',
      '.eenk-banner-top { display:flex; justify-content:space-between; align-items:flex-start; gap:8px; }',
      '.eenk-banner-close { background:none; border:none; color:inherit; opacity:0.7; cursor:pointer; padding:0 4px; font-size:1.1em; line-height:1; }',
      '.eenk-banner-close:hover { opacity:1; }',
      '.eenk-banner.info { border:1px solid var(--border-color, #504b45); background:var(--bg, rgba(0,0,0,0.04)); color:var(--font-color, inherit); }',
      '.eenk-banner.ok { border:1px solid var(--accent-color, #3d6652); background:var(--accent-color-10, rgba(61,102,82,0.1)); color:var(--accent-color, #3d6652); }',
      '.eenk-banner.err { border:1px solid var(--danger-border, #b42318); background:var(--danger-bg, rgba(180,35,24,0.1)); color:var(--danger-color, #b42318); }',
      '.eenk-bar-track { height:5px; border-radius:3px; background:var(--border-color, #555); overflow:hidden; margin-top:7px; }',
      '.eenk-bar-fill { height:100%; width:0%; background:var(--accent-color, #3d6652); transition:width .15s ease; }',

      /* Filter tabs toolbar */
      '.eenk-toolbar { display:flex; justify-content:space-between; align-items:center; gap:8px; flex-wrap:wrap; margin-bottom:10px; min-width:0; max-width:100%; }',
      '.eenk-tabs { display:inline-flex; flex-wrap:wrap; max-width:100%; background:var(--bg, rgba(0,0,0,0.06)); border:1px solid var(--border-color, #504b45); border-radius:7px; padding:2px; gap:2px; }',
      '.eenk-tab { border:none; background:transparent; color:var(--muted-color, var(--label-color, #777)); padding:4px 10px; border-radius:5px; font-size:0.8em; font-weight:500; cursor:pointer; }',
      '.eenk-tab:hover { color:var(--title-color, inherit); }',
      '.eenk-tab.active { background:var(--accent-color-10, rgba(61,102,82,0.16)); color:var(--accent-color, #3d6652); font-weight:600; }',

      /* Bounded scrollable story list */
      '.eenk-list-wrap { max-height:460px; overflow-y:auto; overflow-x:hidden; max-width:100%; min-width:0; border:1px solid var(--border-color, #504b45); border-radius:8px; background:var(--bg, transparent); }',
      '.eenk-item { min-width:0; max-width:100%; border-bottom:1px solid var(--border-color, #504b45); }',
      '.eenk-item:last-child { border-bottom:none; }',
      '.eenk-item-head { display:flex; align-items:center; gap:10px; padding:8px 10px; min-width:0; max-width:100%; cursor:pointer; transition:background-color .12s; }',
      '.eenk-item-head:hover { background:var(--card-bg, rgba(128,128,128,0.06)); }',
      '.eenk-thumb { width:52px; height:52px; border-radius:6px; flex-shrink:0; overflow:hidden; border:1px solid var(--border-color, #504b45); background:var(--card-bg, #fff); display:flex; align-items:center; justify-content:center; color:var(--muted-color, #888); font-weight:700; font-size:1.05em; }',
      '.eenk-thumb-lg { width:96px; height:96px; border-radius:8px; font-size:1.6em; }',
      '.eenk-thumb img, .eenk-thumb canvas { width:100%; height:100%; object-fit:cover; display:block; background:#fff; }',
      '.eenk-main { flex:1 1 0; min-width:0; overflow:hidden; }',
      '.eenk-title { font-weight:600; font-size:0.9em; color:var(--title-color, inherit); overflow:hidden; text-overflow:ellipsis; white-space:nowrap; }',
      '.eenk-item.expanded .eenk-title { white-space:normal; word-break:break-word; }',
      '.eenk-meta { display:flex; align-items:center; gap:6px; flex-wrap:wrap; margin-top:2px; min-width:0; max-width:100%; font-size:0.78em; color:var(--muted-color, var(--label-color, #888)); }',
      '.eenk-meta-text { overflow:hidden; text-overflow:ellipsis; white-space:nowrap; max-width:100%; min-width:0; display:inline-block; }',
      '.eenk-pill { display:inline-block; font-size:0.72em; font-weight:600; padding:1px 6px; border-radius:999px; line-height:1.35; }',
      '.eenk-pill-inst { background:var(--accent-color-10, rgba(61,102,82,0.14)); color:var(--accent-color, #3d6652); }',
      '.eenk-pill-save { background:transparent; border:1px solid var(--info-color, #487690); color:var(--info-color, #487690); }',
      '.eenk-pill-zcode { background:transparent; border:1px solid var(--border-color, #666); color:var(--muted-color, var(--label-color, #666)); }',
      '.eenk-right { display:flex; align-items:center; gap:6px; flex-shrink:0; }',
      '.eenk-chev { font-size:0.8em; color:var(--muted-color, #888); transition:transform .15s; user-select:none; padding:2px 4px; }',
      '.eenk-item.expanded .eenk-chev { transform:rotate(180deg); }',

      /* Expanded drawer */
      '.eenk-drawer { display:flex; align-items:flex-start; gap:12px; padding:2px 10px 12px 10px; min-width:0; max-width:100%; font-size:0.84em; color:var(--label-color, inherit); }',
      '.eenk-drawer-body { flex:1 1 0; min-width:0; overflow-wrap:break-word; }',
      '@media (max-width: 420px) { .eenk-thumb-lg { width:72px; height:72px; } }',
      '.eenk-desc p { margin:0 0 7px 0; line-height:1.45; color:var(--font-color, inherit); overflow-wrap:break-word; }',
      '.eenk-desc p:last-child { margin-bottom:0; }',
      '.eenk-details-meta { display:flex; flex-wrap:wrap; gap:6px 14px; margin-top:8px; min-width:0; overflow-wrap:anywhere; font-size:0.85em; color:var(--muted-color, #888); }',
      '.eenk-details-meta a { color:var(--accent-color, #3d6652); text-decoration:none; }',
      '.eenk-details-meta a:hover { text-decoration:underline; }',
      '.eenk-actions { display:flex; flex-wrap:wrap; gap:6px; margin-top:10px; }',
      '.eenk-empty { padding:16px 12px; text-align:center; font-size:0.86em; color:var(--muted-color, var(--label-color, #777)); }',
      '.eenk-note { font-size:0.8em; color:var(--muted-color, #888); margin-top:6px; overflow-wrap:break-word; }',
    ].join('\n');
    document.head.appendChild(style);
  }

  function el(tag, props, children) {
    const node = document.createElement(tag);
    if (props) {
      const keys = Object.keys(props);
      for (let i = 0; i < keys.length; i++) {
        const k = keys[i];
        if (k === 'className') node.className = props[k];
        else if (k === 'text') node.textContent = props[k];
        else if (k.startsWith('on') && typeof props[k] === 'function') {
          node.addEventListener(k.slice(2).toLowerCase(), props[k]);
        } else if (props[k] !== undefined && props[k] !== null) {
          node.setAttribute(k, String(props[k]));
        }
      }
    }
    if (Array.isArray(children)) {
      for (let i = 0; i < children.length; i++) {
        if (children[i]) node.appendChild(children[i]);
      }
    }
    return node;
  }

  function coverToDataUrl(cover) {
    if (!cover || typeof document === 'undefined') return '';
    try {
      const canvas = document.createElement('canvas');
      render1BitCoverToCanvas(canvas, cover);
      return canvas.toDataURL('image/png');
    } catch (_) {
      return '';
    }
  }

  function loadPersistedLocalMeta() {
    try {
      if (typeof localStorage === 'undefined') return {};
      const raw = localStorage.getItem(LOCAL_META_STORAGE_KEY);
      if (!raw) return {};
      const parsed = JSON.parse(raw);
      if (!parsed || typeof parsed !== 'object') return {};
      const out = {};
      const keys = Object.keys(parsed);
      for (let i = 0; i < keys.length; i++) {
        const k = keys[i];
        const v = parsed[k];
        if (!v || typeof v !== 'object') continue;
        out[k] = {
          metaProbed: !!v.title,
          mediaProbed: !!v.thumbDataUrl,
          isZCode: !!v.isZCode,
          title: typeof v.title === 'string' ? v.title : '',
          author: typeof v.author === 'string' ? v.author : '',
          paragraphs: Array.isArray(v.paragraphs) ? v.paragraphs : [],
          fontName: typeof v.fontName === 'string' ? v.fontName : '',
          thumbDataUrl: typeof v.thumbDataUrl === 'string' ? v.thumbDataUrl : '',
          coverBitmap: null,
        };
      }
      return out;
    } catch (_) {
      return {};
    }
  }

  function savePersistedLocalMeta(localMeta) {
    try {
      if (typeof localStorage === 'undefined') return;
      const compact = {};
      const keys = Object.keys(localMeta).slice(-40);
      for (let i = 0; i < keys.length; i++) {
        const k = keys[i];
        const v = localMeta[k];
        if (!v || (!v.title && !v.thumbDataUrl)) continue;
        // Avoid blowing localStorage quota with multi-hundred-KB raw Blorb JPEGs.
        const safeThumb =
          typeof v.thumbDataUrl === 'string' && v.thumbDataUrl.length <= 65536
            ? v.thumbDataUrl
            : '';
        compact[k] = {
          isZCode: !!v.isZCode,
          title: v.title || '',
          author: v.author || '',
          paragraphs: Array.isArray(v.paragraphs) ? v.paragraphs.slice(0, 6) : [],
          fontName: v.fontName || '',
          thumbDataUrl: safeThumb,
        };
      }
      localStorage.setItem(LOCAL_META_STORAGE_KEY, JSON.stringify(compact));
    } catch (_) {}
  }

  /* ── WebUI localization (EN / FR, follows document/browser locale) ──── */

  const I18N_STRINGS = {
    en: {
      heading: 'eenk Story Manager',
      checkingStories: 'Checking /stories/…',
      dismiss: 'Dismiss',
      hide: 'Hide',
      show: 'Show',
      refresh: 'Refresh',
      summaryInstalled: '{n} installed',
      summarySaveOne: '{n} save',
      summarySaveMany: '{n} saves',
      summaryCatalog: '{n} in catalog',
      tabInstalled: 'Installed ({n})',
      tabCatalogLoading: 'Catalog (…)',
      tabCatalog: 'Catalog ({n})',
      tabAll: 'All ({n})',
      catalogOfflineNote:
        'Catalog offline ({err}). Drop local .eenk or Z-code files above or tap Refresh when online.',
      captiveUploadTitle: 'File uploads are blocked in this captive portal window',
      captiveUploadHint:
        'Keep the CrossPoint Wi-Fi connection ("Use this network as is") and open {url} in Chrome, Safari, or Firefox to upload stories.',
      loadingStories: 'Loading stories…',
      loadingCatalog: 'Loading official eenk catalog…',
      emptyInstalled:
        'No stories installed yet. Switch to Catalog or drop a .eenk or Z-code file above.',
      emptyCatalog: 'Catalog unavailable right now. Drop local .eenk or Z-code files above.',
      emptyAll: 'No stories found.',
      pillInstalled: 'Installed',
      pillSave: 'Save',
      pillZCode: 'Z-Code',
      installing: 'Installing…',
      install: 'Install',
      reinstall: 'Reinstall',
      loadingMeta: 'Loading story metadata and cover…',
      storyWebsite: 'Story website ↗',
      saveLabel: 'Save: {name}',
      downloadSave: 'Download save',
      confirmDelete: 'Confirm delete',
      cancel: 'Cancel',
      remove: 'Remove',
      removingBanner: 'Removing {name}…',
      removedBanner: 'Removed "{name}" from {dir}/',
      removeFailed: 'Failed to remove {name}: {err}',
      installedBanner: 'Installed "{title}" to {dir}/ ({n} files, {size})',
      installFailed: 'Install failed for "{title}": {err}',
      dropError: 'Drop .eenk packages, Z-code (.z1–.z8, .zblorb), or .bin (+ .media / .epdfont) files.',
      unpacking: 'Unpacking {name}…',
      readingFiles: 'Reading selected story files…',
      installedOne: 'Installed "{title}"',
      installedMany: 'Installed {n} stories: {list}',
      installedPartial: 'Installed {ok}, failed {fail} — {list}',
      uploadStrong: 'Upload stories',
      uploadHint: ' — drop .eenk, Z-code (.z1–.z8, .zblorb), or .bin + sidecars, or click to browse',
      networkError: 'network error',
    },
    fr: {
      heading: 'Gestionnaire d\'histoires eenk',
      checkingStories: 'Analyse de /stories/…',
      dismiss: 'Fermer',
      hide: 'Masquer',
      show: 'Afficher',
      refresh: 'Actualiser',
      summaryInstalled: '{n} installée(s)',
      summarySaveOne: '{n} sauvegarde',
      summarySaveMany: '{n} sauvegardes',
      summaryCatalog: '{n} au catalogue',
      tabInstalled: 'Installées ({n})',
      tabCatalogLoading: 'Catalogue (…)',
      tabCatalog: 'Catalogue ({n})',
      tabAll: 'Toutes ({n})',
      catalogOfflineNote:
        'Catalogue hors ligne ({err}). Déposez des fichiers .eenk ou Z-code ci-dessus ou cliquez sur Actualiser en ligne.',
      captiveUploadTitle: 'L\'envoi de fichiers est bloqué dans cette fenêtre de portail captif',
      captiveUploadHint:
        'Conservez la connexion Wi-Fi CrossPoint (« Utiliser ce réseau tel quel ») et ouvrez {url} dans Chrome, Safari ou Firefox pour envoyer des histoires.',
      loadingStories: 'Chargement des histoires…',
      loadingCatalog: 'Chargement du catalogue officiel eenk…',
      emptyInstalled:
        'Aucune histoire installée. Ouvrez Catalogue ou déposez un fichier .eenk ou Z-code ci-dessus.',
      emptyCatalog: 'Catalogue indisponible pour le moment. Déposez des fichiers .eenk ou Z-code ci-dessus.',
      emptyAll: 'Aucune histoire trouvée.',
      pillInstalled: 'Installée',
      pillSave: 'Sauvegarde',
      pillZCode: 'Z-Code',
      installing: 'Installation…',
      install: 'Installer',
      reinstall: 'Réinstaller',
      loadingMeta: 'Chargement des métadonnées et de la couverture…',
      storyWebsite: 'Site de l\'histoire ↗',
      saveLabel: 'Sauvegarde : {name}',
      downloadSave: 'Télécharger la sauvegarde',
      confirmDelete: 'Confirmer la suppression',
      cancel: 'Annuler',
      remove: 'Supprimer',
      removingBanner: 'Suppression de {name}…',
      removedBanner: '« {name} » supprimée de {dir}/',
      removeFailed: 'Échec de la suppression de {name} : {err}',
      installedBanner: '« {title} » installée dans {dir}/ ({n} fichiers, {size})',
      installFailed: 'Échec de l\'installation de « {title} » : {err}',
      dropError: 'Déposez des paquets .eenk, fichiers Z-code (.z1–.z8, .zblorb) ou .bin (+ .media / .epdfont).',
      unpacking: 'Extraction de {name}…',
      readingFiles: 'Lecture des fichiers sélectionnés…',
      installedOne: '« {title} » installée',
      installedMany: '{n} histoires installées : {list}',
      installedPartial: '{ok} installée(s), {fail} échec(s) — {list}',
      uploadStrong: 'Envoyer des histoires',
      uploadHint: ' — déposez des .eenk, Z-code (.z1–.z8, .zblorb) ou .bin + associés, ou cliquez pour parcourir',
      networkError: 'erreur réseau',
    },
  };

  function detectWebLocale(explicitLocale) {
    const candidates = [];
    if (typeof explicitLocale === 'string' && explicitLocale.trim()) {
      candidates.push(explicitLocale);
    } else {
      try {
        if (typeof document !== 'undefined' && document.documentElement && document.documentElement.lang) {
          candidates.push(document.documentElement.lang);
        }
      } catch (_) {}
      try {
        if (typeof navigator !== 'undefined') {
          if (navigator.language) candidates.push(navigator.language);
          if (Array.isArray(navigator.languages)) {
            for (let i = 0; i < navigator.languages.length; i++) candidates.push(navigator.languages[i]);
          }
        }
      } catch (_) {}
    }
    for (let i = 0; i < candidates.length; i++) {
      const code = String(candidates[i] || '').trim().toLowerCase();
      if (code === 'fr' || code.startsWith('fr-') || code.startsWith('fr_')) return 'fr';
      if (code === 'en' || code.startsWith('en-') || code.startsWith('en_')) return 'en';
    }
    return 'en';
  }

  function translate(locale, key, vars) {
    const dict = I18N_STRINGS[locale] || I18N_STRINGS.en;
    let out = Object.prototype.hasOwnProperty.call(dict, key) ? dict[key] : I18N_STRINGS.en[key];
    if (typeof out !== 'string') return key;
    if (vars) {
      out = out.replace(/\{([a-zA-Z0-9_]+)\}/g, (m, k) =>
        Object.prototype.hasOwnProperty.call(vars, k) ? String(vars[k]) : m
      );
    }
    return out;
  }

  function mountPlugin(container, api) {
    injectStyles();
    if (container && container.classList) {
      container.classList.add('eenk-card');
    }
    const locale = detectWebLocale(api && api.locale);
    const t = (key, vars) => translate(locale, key, vars);
    const captivePortal = isCaptivePortalBrowser(api && api.userAgent);

    const state = {
      collapsed: false,
      busy: false,
      greedyRunning: false,
      apMode: false,
      deviceIp: '',
      filter: 'installed', // installed | catalog | all
      userPickedFilter: false,
      installed: [],
      saves: [],
      installedLoaded: false,
      catalog: [],
      catalogState: 'idle', // idle | loading | ready | error
      catalogError: '',
      localMeta: loadPersistedLocalMeta(),
      probingNames: new Set(),
      brokenImgUrls: new Set(),
      expandedIds: new Set(),
      confirmDeletePath: null,
      installingSlug: null,
    };

    function updateLocalMeta(folderName, patch) {
      const prev = state.localMeta[folderName] || {};
      const next = Object.assign({}, prev, patch);
      if (patch.coverBitmap && !patch.thumbDataUrl) {
        const url = coverToDataUrl(patch.coverBitmap);
        if (url) next.thumbDataUrl = url;
      }
      state.localMeta[folderName] = next;
      savePersistedLocalMeta(state.localMeta);
    }

    function clearLocalMeta(folderName) {
      if (state.localMeta[folderName]) {
        delete state.localMeta[folderName];
        savePersistedLocalMeta(state.localMeta);
      }
    }

    // Omit `accept` (matching CrossPoint's own file picker): custom extensions
    // (.eenk, .z1-.z8, .zblorb) are not in Android's MIME registry and get grayed out.
    const fileInput = el('input', {
      type: 'file',
      multiple: 'multiple',
      className: 'eenk-file-input',
    });

    const summaryEl = el('p', { className: 'eenk-sub', text: t('checkingStories') });
    const bannerMsgEl = el('span', {});
    const bannerCloseBtn = el('button', {
      type: 'button',
      className: 'eenk-btn-close eenk-banner-close',
      'aria-label': t('dismiss'),
      text: '×',
      onClick: () => clearBanner(),
    });
    const barFill = el('div', { className: 'eenk-bar-fill' });
    const barTrack = el('div', { className: 'eenk-bar-track', style: 'display:none' }, [barFill]);
    const banner = el('div', { className: 'eenk-banner' }, [
      el('div', { className: 'eenk-banner-top' }, [bannerMsgEl, bannerCloseBtn]),
      barTrack,
    ]);

    const tabsEl = el('div', { className: 'eenk-tabs', role: 'tablist' });
    const listWrapEl = el('div', { className: 'eenk-list-wrap' });
    const catalogNoteEl = el('div', { className: 'eenk-note', style: 'display:none' });

    const collapseBtn = el('button', {
      type: 'button',
      className: 'eenk-btn',
      text: t('hide'),
      onClick: () => {
        state.collapsed = !state.collapsed;
        bodyEl.classList.toggle('collapsed', state.collapsed);
        collapseBtn.textContent = state.collapsed ? t('show') : t('hide');
      },
    });

    const refreshBtn = el('button', {
      type: 'button',
      className: 'eenk-btn',
      text: t('refresh'),
      onClick: () => {
        refreshInstalled();
        loadCatalog(true);
      },
    });

    function showBanner(kind, message, pct) {
      banner.className = 'eenk-banner show ' + kind;
      bannerMsgEl.textContent = message;
      bannerCloseBtn.style.display = kind === 'info' ? 'none' : '';
      if (typeof pct === 'number') {
        barTrack.style.display = '';
        barFill.style.width = Math.max(0, Math.min(100, pct)) + '%';
      } else {
        barTrack.style.display = 'none';
      }
    }

    function clearBanner() {
      banner.className = 'eenk-banner';
      bannerMsgEl.textContent = '';
      barTrack.style.display = 'none';
    }

    function buildThumbNode(story, extraClass) {
      const box = el('div', { className: extraClass ? 'eenk-thumb ' + extraClass : 'eenk-thumb' });

      if (story.coverBitmap) {
        const canvas = document.createElement('canvas');
        render1BitCoverToCanvas(canvas, story.coverBitmap);
        box.appendChild(canvas);
        return box;
      }

      if (story.thumbDataUrl) {
        box.appendChild(el('img', { src: story.thumbDataUrl, alt: '' }));
        return box;
      }

      if (story.thumbnailUrl && !state.brokenImgUrls.has(story.thumbnailUrl)) {
        const img = el('img', {
          src: story.thumbnailUrl,
          alt: '',
          loading: 'lazy',
        });
        img.addEventListener('error', () => {
          state.brokenImgUrls.add(story.thumbnailUrl);
          img.remove();
          box.textContent = (story.title || '?').charAt(0).toUpperCase();
        });
        box.appendChild(img);
        return box;
      }

      box.textContent = (story.title || '?').charAt(0).toUpperCase();
      return box;
    }

    async function maybeProbeStory(story, options) {
      const opts = options || {};
      if (!story.isInstalled || !story.installedItem || state.busy) return;
      const folderName = story.installedItem.name;
      const existing = state.localMeta[folderName];
      if (state.probingNames.has(folderName)) return;

      const needMeta = !story.inCatalog && !(existing && (existing.metaProbed || existing.title));
      const hasWorkingCatalogImg =
        !!story.thumbnailUrl && !state.brokenImgUrls.has(story.thumbnailUrl);
      const hasLocalThumb = !!(existing && (existing.coverBitmap || existing.thumbDataUrl));
      const maxMediaBytes = opts.maxMediaBytes || MAX_PROBE_MEDIA_BYTES;
      const needMedia =
        !hasWorkingCatalogImg && !hasLocalThumb && !(existing && existing.mediaProbed);
      if (!needMeta && !needMedia) return;

      state.probingNames.add(folderName);
      if (!opts.silent) renderList();
      try {
        const probed = await probeInstalledStoryOnSd(story.installedItem, {
          needMeta,
          needMedia,
          maxMediaBytes,
        });
        updateLocalMeta(folderName, {
          metaProbed: (existing && existing.metaProbed) || probed.metaProbed,
          mediaProbed: (existing && existing.mediaProbed) || probed.mediaProbed,
          isZCode: (existing && existing.isZCode) || probed.isZCode,
          title: probed.title || (existing && existing.title) || '',
          author: probed.author || (existing && existing.author) || '',
          paragraphs:
            (probed.paragraphs && probed.paragraphs.length > 0)
              ? probed.paragraphs
              : (existing && existing.paragraphs) || [],
          fontName: probed.fontName || (existing && existing.fontName) || '',
          coverBitmap: probed.coverBitmap || (existing && existing.coverBitmap) || null,
          thumbDataUrl: probed.thumbDataUrl || (existing && existing.thumbDataUrl) || '',
        });
      } catch (_) {
        updateLocalMeta(folderName, {
          metaProbed: (existing && existing.metaProbed) || needMeta,
          mediaProbed:
            (existing && existing.mediaProbed) ||
            (needMedia && maxMediaBytes >= MAX_PROBE_MEDIA_BYTES),
        });
      } finally {
        state.probingNames.delete(folderName);
        renderAll();
      }
    }

    /**
     * Sequentially prefetch tiny 128-byte .bin headers (and small <=128 KB .media
     * covers) for non-catalog installed stories so real titles/authors appear
     * immediately without waiting to expand each row.
     */
    async function runGreedyMetaScan() {
      if (state.greedyRunning || state.busy) return;
      state.greedyRunning = true;
      try {
        const snapshot = mergeStoryEntries({
          installed: state.installed,
          catalog: state.catalog,
          saves: state.saves,
          localMeta: state.localMeta,
        });
        for (let i = 0; i < snapshot.length; i++) {
          if (state.busy) break;
          const story = snapshot[i];
          if (!story.isInstalled || !story.installedItem) continue;
          const folderName = story.installedItem.name;
          const existing = state.localMeta[folderName];
          const needMeta = !story.inCatalog && !(existing && (existing.metaProbed || existing.title));
          const hasCatalogImg =
            !!story.thumbnailUrl && !state.brokenImgUrls.has(story.thumbnailUrl);
          const hasLocalThumb = !!(existing && (existing.coverBitmap || existing.thumbDataUrl));
          const needSmallMedia =
            !story.inCatalog && !hasCatalogImg && !hasLocalThumb && !(existing && existing.mediaProbed);
          if (!needMeta && !needSmallMedia) continue;

          await maybeProbeStory(story, {
            maxMediaBytes: GREEDY_MEDIA_MAX_BYTES,
            silent: true,
          });
        }
      } finally {
        state.greedyRunning = false;
      }
    }

    function renderList() {
      const merged = mergeStoryEntries({
        installed: state.installed,
        catalog: state.catalog,
        saves: state.saves,
        localMeta: state.localMeta,
      });

      const installedCount = merged.filter((s) => s.isInstalled).length;
      const catalogCount = merged.filter((s) => s.inCatalog).length;
      const saveCount = merged.filter((s) => s.saveFile).length;

      if (state.installedLoaded) {
        const parts = [t('summaryInstalled', { n: installedCount })];
        if (saveCount > 0) {
          parts.push(t(saveCount === 1 ? 'summarySaveOne' : 'summarySaveMany', { n: saveCount }));
        }
        if (state.catalogState === 'ready') {
          parts.push(t('summaryCatalog', { n: catalogCount }));
        }
        summaryEl.textContent = parts.join(' · ');
      } else {
        summaryEl.textContent = t('checkingStories');
      }

      // Filter tabs
      tabsEl.replaceChildren();
      const tabDefs = [
        { key: 'installed', label: t('tabInstalled', { n: installedCount }) },
        {
          key: 'catalog',
          label:
            state.catalogState === 'loading'
              ? t('tabCatalogLoading')
              : t('tabCatalog', { n: catalogCount }),
        },
        { key: 'all', label: t('tabAll', { n: merged.length }) },
      ];
      for (let i = 0; i < tabDefs.length; i++) {
        const tab = tabDefs[i];
        const btn = el('button', {
          type: 'button',
          role: 'tab',
          'aria-selected': state.filter === tab.key ? 'true' : 'false',
          className: 'eenk-tab' + (state.filter === tab.key ? ' active' : ''),
          text: tab.label,
          onClick: () => {
            state.filter = tab.key;
            state.userPickedFilter = true;
            renderAll();
          },
        });
        tabsEl.appendChild(btn);
      }

      // Catalog status note (only when relevant)
      if (state.catalogState === 'error' && (state.filter === 'catalog' || state.filter === 'all')) {
        catalogNoteEl.style.display = '';
        catalogNoteEl.textContent = t('catalogOfflineNote', { err: state.catalogError });
      } else {
        catalogNoteEl.style.display = 'none';
      }

      const visible = filterStories(merged, state.filter);
      listWrapEl.replaceChildren();

      if (!state.installedLoaded && state.filter === 'installed') {
        listWrapEl.appendChild(el('div', { className: 'eenk-empty', text: t('loadingStories') }));
        return;
      }

      if (state.filter === 'catalog' && state.catalogState === 'loading') {
        listWrapEl.appendChild(el('div', { className: 'eenk-empty', text: t('loadingCatalog') }));
        return;
      }

      if (visible.length === 0) {
        const emptyText =
          state.filter === 'installed'
            ? t('emptyInstalled')
            : state.filter === 'catalog'
            ? t('emptyCatalog')
            : t('emptyAll');
        listWrapEl.appendChild(el('div', { className: 'eenk-empty', text: emptyText }));
        return;
      }

      for (let i = 0; i < visible.length; i++) {
        const story = visible[i];
        const isExpanded = state.expandedIds.has(story.id);
        const cat = story.catalogEntry;
        const inst = story.installedItem;
        const isProbing = inst && state.probingNames.has(inst.name);

        const metaBits = [];
        if (story.author) {
          metaBits.push(el('span', { className: 'eenk-meta-text', text: story.author }));
        } else if (inst) {
          metaBits.push(el('span', { className: 'eenk-meta-text', text: inst.path + (inst.isDirectory ? '/' : '') }));
        }
        if (story.isZCode) {
          metaBits.push(el('span', { className: 'eenk-pill eenk-pill-zcode', text: t('pillZCode') }));
        }
        if (story.isInstalled && state.filter !== 'installed') {
          metaBits.push(el('span', { className: 'eenk-pill eenk-pill-inst', text: t('pillInstalled') }));
        }
        if (story.saveFile) {
          metaBits.push(el('span', { className: 'eenk-pill eenk-pill-save', text: t('pillSave') }));
        }

        const rightControls = [];
        if (!story.isInstalled && cat) {
          if (cat.installType === 'files' || cat.installType === 'eenk') {
            const isInstalling = state.installingSlug === cat.slug;
            const installBtn = el('button', {
              type: 'button',
              className: 'eenk-btn eenk-btn-primary',
              text: isInstalling ? t('installing') : t('install'),
              onClick: (e) => {
                e.stopPropagation();
                handleCatalogInstall(cat);
              },
            });
            installBtn.disabled = state.busy;
            rightControls.push(installBtn);
          } else if (cat.actionUrl) {
            rightControls.push(
              el('a', {
                className: 'eenk-btn',
                href: cat.actionUrl,
                target: '_blank',
                rel: 'noopener noreferrer',
                text: 'eenky ↗',
                onClick: (e) => e.stopPropagation(),
              })
            );
          }
        }
        rightControls.push(el('span', { className: 'eenk-chev', 'aria-hidden': 'true', text: '▾' }));

        const head = el(
          'div',
          {
            className: 'eenk-item-head',
            role: 'button',
            tabindex: '0',
            'aria-expanded': isExpanded ? 'true' : 'false',
            onClick: () => toggleExpand(story),
            onKeydown: (e) => {
              if (e.key === 'Enter' || e.key === ' ') {
                e.preventDefault();
                toggleExpand(story);
              }
            },
          },
          [
            isExpanded ? null : buildThumbNode(story),
            el('div', { className: 'eenk-main' }, [
              el('div', { className: 'eenk-title', text: story.title }),
              el('div', { className: 'eenk-meta' }, metaBits),
            ]),
            el('div', { className: 'eenk-right' }, rightControls),
          ]
        );

        const itemChildren = [head];

        if (isExpanded) {
          const drawerParts = [];

          if (story.paragraphs.length > 0) {
            drawerParts.push(
              el(
                'div',
                { className: 'eenk-desc' },
                story.paragraphs.map((p) => el('p', { text: p }))
              )
            );
          } else if (isProbing) {
            drawerParts.push(el('div', { className: 'eenk-note', text: t('loadingMeta') }));
          }

          const infoLinks = [];
          if (inst) {
            infoLinks.push(
              inst.isDirectory
                ? el('a', {
                    href: '/files?path=' + encodeURIComponent(inst.path),
                    text: inst.path + '/',
                  })
                : el('span', { text: inst.path + (inst.size ? ' (' + formatSize(inst.size) + ')' : '') })
            );
          }
          if (story.website) {
            infoLinks.push(
              el('a', {
                href: story.website,
                target: '_blank',
                rel: 'noopener noreferrer',
                text: t('storyWebsite'),
              })
            );
          }
          if (story.saveFile) {
            infoLinks.push(
              el('span', {
                text:
                  t('saveLabel', { name: story.saveFile.name }) +
                  (story.saveFile.size ? ' (' + formatSize(story.saveFile.size) + ')' : ''),
              })
            );
          }
          if (infoLinks.length > 0) {
            drawerParts.push(el('div', { className: 'eenk-details-meta' }, infoLinks));
          }

          const actions = [];
          if (story.saveFile && api && typeof api.pluginFile === 'function') {
            actions.push(
              el('a', {
                className: 'eenk-btn eenk-btn-soft',
                href: api.pluginFile(story.saveFile.name),
                download: story.saveFile.name,
                text:
                  t('downloadSave') +
                  (story.saveFile.size ? ' (' + formatSize(story.saveFile.size) + ')' : ''),
              })
            );
          }

          if (cat) {
            if (cat.installType === 'files' || cat.installType === 'eenk') {
              const isInstalling = state.installingSlug === cat.slug;
              const btn = el('button', {
                type: 'button',
                className: story.isInstalled ? 'eenk-btn' : 'eenk-btn eenk-btn-primary',
                text: isInstalling
                  ? t('installing')
                  : story.isInstalled
                  ? t('reinstall')
                  : t('install'),
                onClick: () => handleCatalogInstall(cat),
              });
              btn.disabled = state.busy;
              actions.push(btn);
            } else if (cat.actionUrl) {
              actions.push(
                el('a', {
                  className: 'eenk-btn',
                  href: cat.actionUrl,
                  target: '_blank',
                  rel: 'noopener noreferrer',
                  text: cat.actionLabel + ' ↗',
                })
              );
            }
          }

          if (inst) {
            const isConfirming = state.confirmDeletePath === inst.path;
            if (isConfirming) {
              const confirmBtn = el('button', {
                type: 'button',
                className: 'eenk-btn eenk-btn-danger',
                text: t('confirmDelete'),
                onClick: () => handleDelete(inst.path, inst.isDirectory, story.title),
              });
              confirmBtn.disabled = state.busy;
              const cancelBtn = el('button', {
                type: 'button',
                className: 'eenk-btn',
                text: t('cancel'),
                onClick: () => {
                  state.confirmDeletePath = null;
                  renderList();
                },
              });
              cancelBtn.disabled = state.busy;
              actions.push(confirmBtn, cancelBtn);
            } else {
              const rmBtn = el('button', {
                type: 'button',
                className: 'eenk-btn eenk-btn-danger',
                text: t('remove'),
                onClick: () => {
                  state.confirmDeletePath = inst.path;
                  renderList();
                },
              });
              rmBtn.disabled = state.busy;
              actions.push(rmBtn);
            }
          }

          if (actions.length > 0) {
            drawerParts.push(el('div', { className: 'eenk-actions' }, actions));
          }

          itemChildren.push(
            el('div', { className: 'eenk-drawer' }, [
              buildThumbNode(story, 'eenk-thumb-lg'),
              el('div', { className: 'eenk-drawer-body' }, drawerParts),
            ])
          );
        }

        listWrapEl.appendChild(
          el('div', { className: 'eenk-item' + (isExpanded ? ' expanded' : '') }, itemChildren)
        );
      }
    }

    function toggleExpand(story) {
      if (state.expandedIds.has(story.id)) {
        state.expandedIds.delete(story.id);
        state.confirmDeletePath = null;
        renderList();
      } else {
        state.expandedIds.add(story.id);
        renderList();
        maybeProbeStory(story);
      }
    }

    function renderAll() {
      refreshBtn.disabled = state.busy;
      fileInput.disabled = state.busy;
      dropZone.classList.toggle('disabled', state.busy);
      renderList();
    }

    async function refreshInstalled(triggerGreedy) {
      try {
        const items = await listDir(STORIES_DIR);
        state.installed = items
          .filter((item) => item && item.name && !item.name.startsWith('.'))
          .filter((item) => item.isDirectory || /\.bin$/i.test(item.name) || isZStoryFilename(item.name))
          .sort((a, b) => a.name.localeCompare(b.name));
      } catch (_) {
        state.installed = [];
      }

      if (api && api.dir) {
        try {
          const pluginFiles = await listDir(api.dir);
          state.saves = pluginFiles.filter(
            (f) => f && !f.isDirectory && f.name && /^save-.+\.sav$/i.test(f.name)
          );
        } catch (_) {
          state.saves = [];
        }
      }

      state.installedLoaded = true;
      if (!state.userPickedFilter && state.installed.length === 0) {
        state.filter = 'catalog';
      }
      renderAll();
      if (triggerGreedy !== false) runGreedyMetaScan();
    }

    async function loadCatalog(allowRelay) {
      state.catalogState = 'loading';
      state.catalogError = '';
      renderList();
      try {
        state.catalog = await fetchCatalog({ api, allowRelay: !!allowRelay });
        state.catalogState = 'ready';
      } catch (err) {
        state.catalog = [];
        state.catalogState = 'error';
        state.catalogError = (err && err.message) || t('networkError');
      }
      renderList();
    }

    async function handleDelete(fullPath, isDirectory, displayName) {
      if (state.busy) return;
      state.busy = true;
      state.confirmDeletePath = null;
      renderAll();
      showBanner('info', t('removingBanner', { name: displayName }));
      try {
        await deletePathRecursive(fullPath, isDirectory);
        clearLocalMeta(fullPath.split('/').pop() || '');
        showBanner('ok', t('removedBanner', { name: displayName, dir: STORIES_DIR }));
        await refreshInstalled();
      } catch (err) {
        showBanner('err', t('removeFailed', { name: displayName, err: err.message }));
      } finally {
        state.busy = false;
        renderAll();
      }
    }

    async function handleCatalogInstall(entry) {
      if (state.busy) return;
      state.busy = true;
      state.installingSlug = entry.slug;
      renderAll();
      try {
        const res = await installCatalogEntry(entry, {
          api,
          onProgress: (p) => showBanner('info', p.label, p.pct),
        });
        if (res.coverBitmap || res.thumbDataUrl || res.isZCode) {
          updateLocalMeta(res.folderName, {
            metaProbed: true,
            mediaProbed: !!(res.coverBitmap || res.thumbDataUrl),
            isZCode: !!res.isZCode,
            title: res.title,
            author: res.author,
            paragraphs: res.paragraphs || [],
            coverBitmap: res.coverBitmap || null,
            thumbDataUrl: res.thumbDataUrl || '',
          });
        }
        showBanner(
          'ok',
          t('installedBanner', {
            title: res.title,
            dir: res.destDir,
            n: res.fileCount,
            size: formatSize(res.totalBytes),
          })
        );
        await refreshInstalled();
      } catch (err) {
        showBanner('err', t('installFailed', { title: entry.title, err: err.message }));
      } finally {
        state.busy = false;
        state.installingSlug = null;
        renderAll();
      }
    }

    async function handleSelectedFiles(fileList) {
      const files = Array.from(fileList || []);
      if (files.length === 0 || state.busy) return;

      const archiveFiles = files.filter((f) => /\.(eenk|zip)$/i.test(f.name));
      const zCodeFiles = files.filter((f) => isZStoryFilename(f.name));
      const inkLooseFiles = files.filter((f) => /\.(bin|media|epdfont)$/i.test(f.name));
      const hasInkBin = inkLooseFiles.some((f) => /\.bin$/i.test(f.name));
      const looseFiles = hasInkBin ? inkLooseFiles : [];
      const extraFontsForZ = !hasInkBin && zCodeFiles.length === 1
        ? inkLooseFiles.filter((f) => /\.epdfont$/i.test(f.name))
        : [];

      if (archiveFiles.length === 0 && zCodeFiles.length === 0 && looseFiles.length === 0) {
        showBanner('err', t('dropError'));
        return;
      }

      state.busy = true;
      renderAll();

      const succeeded = [];
      const failed = [];
      const totalJobs = archiveFiles.length + zCodeFiles.length + (looseFiles.length > 0 ? 1 : 0);
      let jobIdx = 0;

      try {
        for (let i = 0; i < archiveFiles.length; i++) {
          jobIdx++;
          const file = archiveFiles[i];
          const prefix = totalJobs > 1 ? '[' + jobIdx + '/' + totalJobs + '] ' : '';
          try {
            showBanner('info', prefix + t('unpacking', { name: file.name }), 5);
            const buf = await file.arrayBuffer();
            const pkg = await prepareStoryPackage(buf, file.name);
            const res = await installPreparedStory(pkg, {
              onProgress: (p) => showBanner('info', prefix + pkg.title + ': ' + p.label, p.pct),
            });
            updateLocalMeta(res.folderName, {
              metaProbed: true,
              mediaProbed: true,
              isZCode: !!pkg.isZCode,
              title: pkg.title,
              author: pkg.author,
              paragraphs: pkg.paragraphs || [],
              fontName: pkg.fontName,
              coverBitmap: pkg.coverBitmap || null,
              thumbDataUrl: pkg.thumbDataUrl || '',
            });
            succeeded.push(res.title);
          } catch (err) {
            failed.push(file.name + ': ' + err.message);
          }
        }

        for (let i = 0; i < zCodeFiles.length; i++) {
          jobIdx++;
          const file = zCodeFiles[i];
          const prefix = totalJobs > 1 ? '[' + jobIdx + '/' + totalJobs + '] ' : '';
          try {
            showBanner('info', prefix + t('readingFiles'), 5);
            const loaded = [
              { name: file.name, fullName: file.name, data: new Uint8Array(await file.arrayBuffer()) },
            ];
            for (let j = 0; j < extraFontsForZ.length; j++) {
              const ff = extraFontsForZ[j];
              loaded.push({ name: ff.name, fullName: ff.name, data: new Uint8Array(await ff.arrayBuffer()) });
            }
            const pkg = prepareZCodeFiles(loaded, file.name);
            const res = await installPreparedStory(pkg, {
              onProgress: (p) => showBanner('info', prefix + pkg.title + ': ' + p.label, p.pct),
            });
            updateLocalMeta(res.folderName, {
              metaProbed: true,
              mediaProbed: true,
              isZCode: true,
              title: pkg.title,
              author: pkg.author,
              paragraphs: pkg.paragraphs || [],
              fontName: '',
              coverBitmap: null,
              thumbDataUrl: pkg.thumbDataUrl || '',
            });
            succeeded.push(res.title);
          } catch (err) {
            failed.push(file.name + ': ' + err.message);
          }
        }

        if (looseFiles.length > 0) {
          jobIdx++;
          const prefix = totalJobs > 1 ? '[' + jobIdx + '/' + totalJobs + '] ' : '';
          try {
            showBanner('info', prefix + t('readingFiles'), 5);
            const loaded = [];
            for (let i = 0; i < looseFiles.length; i++) {
              const f = looseFiles[i];
              loaded.push({
                name: f.name,
                fullName: f.name,
                data: new Uint8Array(await f.arrayBuffer()),
              });
            }
            const pkg = prepareLooseFiles(loaded);
            const res = await installPreparedStory(pkg, {
              onProgress: (p) => showBanner('info', prefix + pkg.title + ': ' + p.label, p.pct),
            });
            updateLocalMeta(res.folderName, {
              metaProbed: true,
              mediaProbed: true,
              isZCode: !!pkg.isZCode,
              title: pkg.title,
              author: pkg.author,
              paragraphs: pkg.paragraphs || [],
              fontName: pkg.fontName,
              coverBitmap: pkg.coverBitmap || null,
              thumbDataUrl: pkg.thumbDataUrl || '',
            });
            succeeded.push(res.title);
          } catch (err) {
            failed.push(err.message);
          }
        }

        await refreshInstalled();

        if (failed.length === 0) {
          showBanner(
            'ok',
            succeeded.length === 1
              ? t('installedOne', { title: succeeded[0] })
              : t('installedMany', { n: succeeded.length, list: succeeded.join(', ') })
          );
        } else if (succeeded.length > 0) {
          showBanner(
            'err',
            t('installedPartial', {
              ok: succeeded.length,
              fail: failed.length,
              list: failed.join(' · '),
            })
          );
        } else {
          showBanner('err', failed.join(' · '));
        }
      } finally {
        state.busy = false;
        fileInput.value = '';
        renderAll();
      }
    }

    function currentFilesUrl() {
      if (state.deviceIp) {
        return 'http://' + state.deviceIp + '/files';
      }
      try {
        if (
          typeof window !== 'undefined' &&
          window.location &&
          /^https?:$/i.test(window.location.protocol) &&
          window.location.host
        ) {
          return window.location.origin + '/files';
        }
      } catch (_) {}
      return 'http://192.168.4.1/files';
    }

    const captiveNoticeUrlEl = el('code', { text: currentFilesUrl() });
    const captiveNoticeBodyEl = el('span', {});
    function updateCaptiveNotice() {
      captiveNoticeUrlEl.textContent = currentFilesUrl();
      const parts = t('captiveUploadHint').split('{url}');
      captiveNoticeBodyEl.replaceChildren();
      if (parts.length === 2) {
        captiveNoticeBodyEl.appendChild(document.createTextNode(parts[0]));
        captiveNoticeBodyEl.appendChild(captiveNoticeUrlEl);
        captiveNoticeBodyEl.appendChild(document.createTextNode(parts[1]));
      } else {
        captiveNoticeBodyEl.textContent = t('captiveUploadHint', { url: currentFilesUrl() });
      }
    }
    updateCaptiveNotice();

    const captiveNoticeEl = el(
      'div',
      {
        className: 'eenk-notice',
        role: 'note',
        style: captivePortal ? '' : 'display:none',
      },
      [
        el('strong', { text: t('captiveUploadTitle') }),
        captiveNoticeBodyEl,
      ]
    );

    const dropZone = el(
      'label',
      {
        className: 'eenk-drop',
        tabindex: '0',
        style: captivePortal ? 'display:none' : '',
        onKeydown: (e) => {
          if ((e.key === 'Enter' || e.key === ' ') && !state.busy) {
            e.preventDefault();
            fileInput.click();
          }
        },
        onDragover: (e) => {
          e.preventDefault();
          if (!state.busy) dropZone.classList.add('dragover');
        },
        onDragleave: () => dropZone.classList.remove('dragover'),
        onDrop: (e) => {
          e.preventDefault();
          dropZone.classList.remove('dragover');
          if (e.dataTransfer && e.dataTransfer.files) {
            handleSelectedFiles(e.dataTransfer.files);
          }
        },
      },
      [
        fileInput,
        el('span', { text: '⬇' }),
        el('span', { className: 'eenk-drop-text' }, [
          el('strong', { text: t('uploadStrong') }),
          document.createTextNode(t('uploadHint')),
        ]),
      ]
    );

    fileInput.addEventListener('change', () => {
      if (fileInput.files && fileInput.files.length > 0) {
        clearBanner();
        handleSelectedFiles(fileInput.files);
      }
    });

    async function probeDeviceStatus() {
      try {
        const fn = getFetch();
        const res = await fn('/api/status');
        if (!res || !res.ok) return;
        const data = await res.json();
        if (data && typeof data === 'object') {
          state.apMode = data.mode === 'AP';
          if (typeof data.ip === 'string' && data.ip.trim()) {
            state.deviceIp = data.ip.trim();
            if (captivePortal) updateCaptiveNotice();
          }
        }
      } catch (_) {}
    }

    const bodyEl = el('div', { className: 'eenk-body' }, [
      dropZone,
      captiveNoticeEl,
      banner,
      el('div', { className: 'eenk-toolbar' }, [tabsEl]),
      listWrapEl,
      catalogNoteEl,
    ]);

    container.replaceChildren(
      el('div', { className: 'eenk-head' }, [
        el('div', { className: 'eenk-head-left' }, [
          el('h2', { text: t('heading') }),
          summaryEl,
        ]),
        el('div', { className: 'eenk-head-actions' }, [refreshBtn, collapseBtn]),
      ]),
      bodyEl
    );

    renderAll();
    probeDeviceStatus();
    Promise.all([
      refreshInstalled(false).catch(() => {}),
      loadCatalog(false).catch(() => {}),
    ]).then(() => runGreedyMetaScan());
  }

  /* ── Registration & exports ─────────────────────────────────────────── */

  const exported = {
    CATALOG_URL,
    CATALOG_BASE_URL,
    STORIES_DIR,
    TEMP_DL_FILENAME,
    fnv1a32,
    sanitizeSlug,
    isZStoryFilename,
    folderNameFromTitle,
    saveFileNameForStem,
    planPackageEntry,
    parseStoryMetadata,
    computeZCodeIfid,
    parseZStoryMetadata,
    extractMediaCover,
    render1BitCoverToCanvas,
    formatSize,
    htmlToParagraphs,
    stripHtmlToText,
    unpackZip,
    prepareZCodeFiles,
    prepareLooseFiles,
    prepareStoryPackage,
    resolveCorsFriendlyUrl,
    extractExternalPackageUrl,
    resolveCatalogEntry,
    mergeStoryEntries,
    filterStories,
    listDir,
    ensureDir,
    uploadFile,
    deletePathRecursive,
    downloadRemoteBytes,
    fetchCatalog,
    readResponsePrefix,
    fetchMediaThumbnailStreaming,
    probeInstalledStoryOnSd,
    installPreparedStory,
    installCatalogEntry,
    I18N_STRINGS,
    detectWebLocale,
    translate,
    isCaptivePortalBrowser,
    mountPlugin,
  };

  if (typeof module !== 'undefined' && module.exports) {
    module.exports = exported;
  }

  if (
    typeof root !== 'undefined' &&
    root.CrossPoint &&
    typeof root.CrossPoint.registerPlugin === 'function'
  ) {
    root.CrossPoint.registerPlugin(mountPlugin);
  }
})(typeof globalThis !== 'undefined' ? globalThis : window);
