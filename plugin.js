/**
 * plugin.js — eenk Story Manager for CrossPoint Reader WebUI (mount: "files")
 *
 * Lets users:
 *   1. Drag-and-drop or pick .eenk story packages (ZIP archives) and unpack
 *      them directly into /stories/<folder>/ on the SD card during transfer.
 *      Also accepts raw .bin + sidecar (.media, .epdfont) files.
 *   2. Browse and 1-click install stories from the official eenk catalog
 *      (loose-file stories and external .eenk packages, with device-side
 *      fetchToSd fallback when a host omits CORS headers).
 *   3. Inspect and remove installed stories in /stories/.
 *
 * Pure helpers are exported on `module.exports` under Node.js for unit testing.
 */
(function (root) {
  'use strict';

  const CATALOG_URL = 'https://t0mg.github.io/eenk/catalog.json';
  const CATALOG_BASE_URL = 'https://t0mg.github.io/eenk/stories/';
  const STORIES_DIR = '/stories';
  const TEMP_DL_FILENAME = 'eenk_dl_tmp.bin';

  /* ── String & metadata helpers (matching EenkCore EenkPackage/EenkMeta) ── */

  function sanitizeSlug(raw) {
    if (!raw) return '';
    return String(raw)
      .toLowerCase()
      .replace(/[^a-z0-9]+/g, '_')
      .replace(/^_+|_+$/g, '')
      .slice(0, 32);
  }

  function folderNameFromTitle(title, fallbackStem) {
    const slug = sanitizeSlug(title);
    if (slug) return slug;
    if (fallbackStem) {
      let stem = String(fallbackStem);
      stem = stem.replace(/\.(eenk|zip|bin)$/i, '');
      const fallback = sanitizeSlug(stem);
      if (fallback) return fallback;
    }
    return 'story';
  }

  function hasUnsafeComponent(entryPath) {
    if (!entryPath || typeof entryPath !== 'string') return true;
    if (entryPath[0] === '/' || entryPath[0] === '\\') return true;
    const parts = entryPath.split(/[\\/]/);
    for (let i = 0; i < parts.length; i++) {
      const seg = parts[i];
      if (seg === '..') return true;
      if (seg === '' && i < parts.length - 1) return true; // double slash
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
      bytes[0] !== 0x65 || // 'e'
      bytes[1] !== 0x65 || // 'e'
      bytes[2] !== 0x6e || // 'n'
      bytes[3] !== 0x6b    // 'k'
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

  function stripHtmlToText(html) {
    if (!html) return '';
    return String(html)
      .replace(/<br\s*\/?>/gi, ' ')
      .replace(/<[^>]*>/g, '')
      .replace(/&nbsp;/gi, ' ')
      .replace(/&amp;/gi, '&')
      .replace(/&lt;/gi, '<')
      .replace(/&gt;/gi, '>')
      .replace(/&quot;/gi, '"')
      .replace(/&#39;/gi, "'")
      .replace(/\s+/g, ' ')
      .trim();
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

  /**
   * Unpack a .eenk or .zip archive into [{ fullName, name, data }].
   * Uses native DecompressionStream('deflate-raw') (zero dependencies), with
   * automatic fallback to CrossPoint's preloaded window.JSZip if needed.
   */
  async function unpackZip(buffer, options) {
    const opts = options || {};
    const bytes = buffer instanceof Uint8Array ? buffer : new Uint8Array(buffer);
    if (bytes.length < 22) {
      throw new Error('Invalid archive: file is too small to be a ZIP/.eenk package.');
    }

    // Fallback to JSZip only if DecompressionStream is unavailable in the browser.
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

  /**
   * Build a validated install plan from loose extracted or dropped entries:
   * [{ fullName?, name, data: Uint8Array }]
   */
  function prepareLooseFiles(entries, fallbackStem) {
    if (!Array.isArray(entries) || entries.length === 0) {
      throw new Error('No story files provided.');
    }

    const planned = [];
    const seenDest = new Set();
    let binFile = null;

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
      if (plan.kind === 'bin') {
        binFile = item;
      }
      planned.push(item);
    }

    if (!binFile) {
      throw new Error('No .bin story file found in selection.');
    }

    const meta = parseStoryMetadata(binFile.data);
    if (!meta) {
      throw new Error('Invalid eenk story binary (missing "eenk" v1 header).');
    }

    // Put story.bin first, then story.media, then .epdfont sidecars.
    const order = { bin: 0, media: 1, epdfont: 2 };
    planned.sort((a, b) => (order[a.kind] ?? 9) - (order[b.kind] ?? 9));

    const folderName = folderNameFromTitle(meta.title, fallbackStem || binFile.sourceName);
    const totalBytes = planned.reduce((sum, f) => sum + f.data.length, 0);

    return {
      title: meta.title,
      author: meta.author,
      compileTime: meta.compileTime,
      fontName: meta.fontName,
      hasMedia: meta.hasMedia,
      folderName,
      files: planned,
      totalBytes,
    };
  }

  /**
   * Unpack and validate a .eenk / .zip story archive.
   */
  async function prepareStoryPackage(buffer, originalFileName, options) {
    const entries = await unpackZip(buffer, options);
    return prepareLooseFiles(entries, originalFileName);
  }

  /* ── Catalog URL resolution ─────────────────────────────────────────── */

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
    const description = stripHtmlToText(entry.description || '');
    const website = entry.website || '';
    const thumbnailUrl = entry.thumbnail ? new URL(entry.thumbnail, base).href : '';

    const rawFiles = Array.isArray(entry.files)
      ? entry.files
      : [entry.bin, entry.media, entry.font].filter(Boolean);

    const expectedFolderName = folderNameFromTitle(title, slug);
    const aliasFolders = new Set([expectedFolderName]);
    const slugFolder = sanitizeSlug(slug);
    if (slugFolder) aliasFolders.add(slugFolder);

    if (rawFiles.length > 0) {
      const fileUrls = rawFiles.map((f) => new URL(f, base).href);
      // Also record the upstream folder name (e.g. "love") so manually-copied folders match "Installed".
      const m = rawFiles[0].match(/([^/]+)\/[^/]+$/);
      if (m && m[1]) aliasFolders.add(sanitizeSlug(m[1]));

      return {
        slug,
        title,
        author,
        description,
        website,
        thumbnailUrl,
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
        website,
        thumbnailUrl,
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
      website,
      thumbnailUrl,
      installType: 'external',
      fileUrls: [],
      packageUrl: null,
      actionLabel: (entry.action && entry.action.label) || 'Open',
      actionUrl: entry.action && entry.action.href ? new URL(entry.action.href, base).href : website,
      expectedFolderName,
      aliasFolders: Array.from(aliasFolders),
    };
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

  /**
   * Ensure each directory segment of `fullPath` (e.g. "/stories/psyphon") exists
   * using CrossPoint's POST /mkdir (`name` + `path` form-urlencoded).
   */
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
        // CrossPoint returns HTTP 400 "Folder already exists" when already present.
        if (!(res.status === 400 && /already exists/i.test(text))) {
          throw new Error('Could not create ' + (parent === '/' ? '' : parent) + '/' + name + ': ' + (text || 'HTTP ' + res.status));
        }
      }
      parent = (parent === '/' ? '' : parent) + '/' + name;
    }
  }

  /**
   * Upload a single file to `destDir` using CrossPoint's POST /upload?path=...&overwrite=1.
   */
  async function uploadFile(destDir, fileName, bytes, fetchFn) {
    const fn = getFetch(fetchFn);
    const payload = bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes);
    const form = new FormData();
    form.append('file', new Blob([payload], { type: 'application/octet-stream' }), fileName);

    const url =
      '/upload?path=' + encodeURIComponent(destDir) + '&overwrite=1';
    const res = await fn(url, { method: 'POST', body: form });
    if (!res.ok) {
      const text = (await res.text().catch(() => '')) || '';
      throw new Error('Upload failed for ' + fileName + ': ' + (text || 'HTTP ' + res.status));
    }
  }

  /**
   * Delete a file or non-empty directory on CrossPoint SD.
   * CrossPoint's POST /delete refuses non-empty folders, so directories are
   * emptied depth-first before calling rmdir.
   */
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

  /**
   * Download remote bytes in the browser; if CORS/network blocks the browser,
   * transparently fall back to CrossPoint's device-side api.fetchToSd() staging
   * inside the plugin's own directory, then read it back via api.pluginFile().
   */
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

    // Device-side fallback bypasses CORS when the remote server omits ACAO headers.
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
        // Best-effort cleanup of temp download inside plugin directory.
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

  /**
   * Fetch and parse the official eenk story catalog (with api.relay fallback).
   */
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

  /**
   * Install a prepared story package ({ title, folderName, files, totalBytes })
   * to /stories/<folderName>/ on the CrossPoint SD card.
   */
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
      title: pkg.title,
      author: pkg.author,
      folderName: pkg.folderName,
      destDir,
      fileCount: totalFiles,
      totalBytes: pkg.totalBytes,
    };
  }

  /**
   * Download, unpack/validate, and install one catalog story entry.
   */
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

  /* ── Browser UI ─────────────────────────────────────────────────────── */

  function injectStyles() {
    if (typeof document === 'undefined') return;
    if (document.getElementById('eenk-plugin-styles')) return;
    const style = document.createElement('style');
    style.id = 'eenk-plugin-styles';
    style.textContent = [
      '.eenk-header { display:flex; justify-content:space-between; align-items:flex-start; gap:12px; flex-wrap:wrap; margin-bottom:14px; }',
      '.eenk-header h2 { margin:0 0 4px 0; }',
      '.eenk-subtitle { margin:0; font-size:0.9em; color:var(--label-color, #666); }',
      '.eenk-drop { border:2px dashed var(--border-color, #ccc); border-radius:8px; padding:18px 14px; text-align:center; cursor:pointer; transition:border-color .15s, background-color .15s; margin-bottom:14px; }',
      '.eenk-drop:hover, .eenk-drop.dragover { border-color:var(--accent-color, #2c5282); background:var(--accent-color-10, rgba(44,82,130,0.08)); }',
      '.eenk-drop-title { font-weight:600; color:var(--title-color, inherit); margin:0 0 4px 0; }',
      '.eenk-drop-hint { font-size:0.85em; color:var(--label-color, #666); margin:0; }',
      '.eenk-banner { border-radius:6px; padding:10px 12px; margin-bottom:14px; font-size:0.9em; display:none; }',
      '.eenk-banner.show { display:block; }',
      '.eenk-banner.info { border:1px solid var(--border-color, #ccc); background:var(--bg, rgba(0,0,0,0.03)); color:var(--font-color, inherit); }',
      '.eenk-banner.ok { border:1px solid var(--success-color, #2f855a); background:var(--bg, rgba(47,133,90,0.08)); color:var(--success-color, #2f855a); }',
      '.eenk-banner.err { border:1px solid var(--danger-border, #c53030); background:var(--danger-bg, rgba(197,48,48,0.08)); color:var(--danger-color, #c53030); }',
      '.eenk-bar-track { height:6px; border-radius:3px; background:var(--border-color, #ddd); overflow:hidden; margin-top:8px; }',
      '.eenk-bar-fill { height:100%; width:0%; background:var(--accent-color, #2c5282); transition:width .15s ease; }',
      '.eenk-section { margin-top:18px; padding-top:14px; border-top:1px solid var(--border-color, #e2e8f0); }',
      '.eenk-section-head { display:flex; justify-content:space-between; align-items:center; gap:8px; margin-bottom:10px; }',
      '.eenk-section-head h3 { margin:0; font-size:1em; color:var(--title-color, inherit); }',
      '.eenk-list { display:flex; flex-direction:column; gap:8px; }',
      '.eenk-row { display:flex; justify-content:space-between; align-items:center; gap:12px; padding:10px 12px; border:1px solid var(--border-color, #e2e8f0); border-radius:6px; flex-wrap:wrap; }',
      '.eenk-row-main { flex:1 1 220px; min-width:0; }',
      '.eenk-row-title { font-weight:600; color:var(--title-color, inherit); word-break:break-word; }',
      '.eenk-row-title a { color:var(--accent-color, #2c5282); text-decoration:none; }',
      '.eenk-row-title a:hover { text-decoration:underline; }',
      '.eenk-row-meta { font-size:0.85em; color:var(--label-color, #666); margin-top:2px; }',
      '.eenk-row-desc { font-size:0.85em; color:var(--font-color, inherit); opacity:0.85; margin-top:4px; line-height:1.35; }',
      '.eenk-row-actions { display:flex; align-items:center; gap:6px; flex-shrink:0; }',
      '.eenk-badge { display:inline-block; font-size:0.75em; font-weight:600; padding:1px 7px; border-radius:999px; margin-left:6px; vertical-align:middle; border:1px solid var(--success-color, #2f855a); color:var(--success-color, #2f855a); }',
      '.eenk-btn { padding:5px 11px; border-radius:5px; border:1px solid var(--border-color, #cbd5e0); background:var(--button-bg, transparent); color:var(--button-text, inherit); font-size:0.85em; cursor:pointer; text-decoration:none; display:inline-block; line-height:1.3; }',
      '.eenk-btn:hover:not(:disabled) { border-color:var(--accent-color, #2c5282); }',
      '.eenk-btn:disabled { opacity:0.5; cursor:not-allowed; }',
      '.eenk-btn-primary { background:var(--accent-color, #2c5282); border-color:var(--accent-color, #2c5282); color:#fff; }',
      '.eenk-btn-primary:hover:not(:disabled) { background:var(--accent-hover-color, #1a365d); }',
      '.eenk-btn-danger { color:var(--danger-color, #c53030); border-color:var(--danger-border, #c53030); }',
      '.eenk-empty { font-size:0.9em; color:var(--label-color, #666); padding:6px 0; }',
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

  function mountPlugin(container, api) {
    injectStyles();

    const state = {
      busy: false,
      installed: [],
      installedLoaded: false,
      confirmDeletePath: null,
      catalog: [],
      catalogState: 'idle', // idle | loading | ready | error
      catalogError: '',
      installingSlug: null,
    };

    const fileInput = el('input', {
      type: 'file',
      multiple: 'multiple',
      accept: '.eenk,.zip,.bin,.media,.epdfont',
      style: 'display:none',
    });

    const bannerText = el('div', {});
    const barFill = el('div', { className: 'eenk-bar-fill' });
    const barTrack = el('div', { className: 'eenk-bar-track', style: 'display:none' }, [barFill]);
    const banner = el('div', { className: 'eenk-banner' }, [bannerText, barTrack]);

    const installedCountEl = el('span', { className: 'eenk-subtitle' });
    const installedListEl = el('div', { className: 'eenk-list' });
    const catalogListEl = el('div', { className: 'eenk-list' });
    const catalogBtn = el('button', {
      type: 'button',
      className: 'eenk-btn',
      text: 'Reload catalog',
      onClick: () => loadCatalog(true),
    });
    const refreshBtn = el('button', {
      type: 'button',
      className: 'eenk-btn',
      text: 'Refresh',
      onClick: () => refreshInstalled(),
    });

    function showBanner(kind, message, pct) {
      banner.className = 'eenk-banner show ' + kind;
      bannerText.textContent = message;
      if (typeof pct === 'number') {
        barTrack.style.display = '';
        barFill.style.width = Math.max(0, Math.min(100, pct)) + '%';
      } else {
        barTrack.style.display = 'none';
      }
    }

    function clearBanner() {
      banner.className = 'eenk-banner';
      bannerText.textContent = '';
      barTrack.style.display = 'none';
    }

    function isStoryInstalled(entry) {
      const installedNames = new Set(
        state.installed.map((item) => sanitizeSlug(item.name.replace(/\.bin$/i, '')))
      );
      for (let i = 0; i < entry.aliasFolders.length; i++) {
        if (installedNames.has(entry.aliasFolders[i])) return true;
      }
      return false;
    }

    function renderInstalled() {
      installedListEl.replaceChildren();
      const count = state.installed.length;
      installedCountEl.textContent = state.installedLoaded
        ? count + (count === 1 ? ' item in /stories/' : ' items in /stories/')
        : 'Checking /stories/…';

      if (!state.installedLoaded) return;
      if (count === 0) {
        installedListEl.appendChild(
          el('div', {
            className: 'eenk-empty',
            text: 'No stories installed yet. Drop a .eenk file above or pick one from the catalog below.',
          })
        );
        return;
      }

      for (let i = 0; i < state.installed.length; i++) {
        const item = state.installed[i];
        const fullPath = STORIES_DIR + '/' + item.name;
        const isConfirming = state.confirmDeletePath === fullPath;

        const titleNode = item.isDirectory
          ? el('a', {
              href: '/files?path=' + encodeURIComponent(fullPath),
              text: item.name,
            })
          : el('span', { text: item.name });

        const metaText = item.isDirectory
          ? fullPath + '/'
          : fullPath + (item.size ? ' · ' + formatSize(item.size) : '');

        const actions = [];
        if (isConfirming) {
          const confirmBtn = el('button', {
            type: 'button',
            className: 'eenk-btn eenk-btn-danger',
            text: 'Confirm delete',
            onClick: () => handleDelete(fullPath, !!item.isDirectory, item.name),
          });
          confirmBtn.disabled = state.busy;
          const cancelBtn = el('button', {
            type: 'button',
            className: 'eenk-btn',
            text: 'Cancel',
            onClick: () => {
              state.confirmDeletePath = null;
              renderInstalled();
            },
          });
          cancelBtn.disabled = state.busy;
          actions.push(confirmBtn, cancelBtn);
        } else {
          const rmBtn = el('button', {
            type: 'button',
            className: 'eenk-btn eenk-btn-danger',
            text: 'Remove',
            onClick: () => {
              state.confirmDeletePath = fullPath;
              renderInstalled();
            },
          });
          rmBtn.disabled = state.busy;
          actions.push(rmBtn);
        }

        installedListEl.appendChild(
          el('div', { className: 'eenk-row' }, [
            el('div', { className: 'eenk-row-main' }, [
              el('div', { className: 'eenk-row-title' }, [titleNode]),
              el('div', { className: 'eenk-row-meta', text: metaText }),
            ]),
            el('div', { className: 'eenk-row-actions' }, actions),
          ])
        );
      }
    }

    function renderCatalog() {
      catalogListEl.replaceChildren();
      catalogBtn.disabled = state.busy || state.catalogState === 'loading';

      if (state.catalogState === 'loading') {
        catalogListEl.appendChild(
          el('div', { className: 'eenk-empty', text: 'Loading official eenk catalog…' })
        );
        return;
      }

      if (state.catalogState === 'error') {
        catalogListEl.appendChild(
          el('div', {
            className: 'eenk-empty',
            text:
              'Catalog unavailable (' +
              state.catalogError +
              '). You can still drop local .eenk files above.',
          })
        );
        return;
      }

      if (state.catalog.length === 0) {
        catalogListEl.appendChild(
          el('div', { className: 'eenk-empty', text: 'No catalog stories found.' })
        );
        return;
      }

      for (let i = 0; i < state.catalog.length; i++) {
        const entry = state.catalog[i];
        const installed = isStoryInstalled(entry);

        const titleEl = el('div', { className: 'eenk-row-title' }, [
          entry.website
            ? el('a', {
                href: entry.website,
                target: '_blank',
                rel: 'noopener noreferrer',
                text: entry.title,
              })
            : el('span', { text: entry.title }),
          installed ? el('span', { className: 'eenk-badge', text: 'Installed' }) : null,
        ]);

        const metaParts = [];
        if (entry.author) metaParts.push('by ' + entry.author);
        if (entry.installType === 'eenk') metaParts.push('.eenk package');
        else if (entry.installType === 'files') {
          metaParts.push(entry.fileUrls.length + ' files');
        } else {
          metaParts.push('convert locally, then drop .eenk above');
        }

        const actions = [];
        if (entry.installType === 'files' || entry.installType === 'eenk') {
          const isThisInstalling = state.installingSlug === entry.slug;
          const btn = el('button', {
            type: 'button',
            className: installed ? 'eenk-btn' : 'eenk-btn eenk-btn-primary',
            text: isThisInstalling
              ? 'Installing…'
              : installed
              ? 'Reinstall'
              : 'Install',
            onClick: () => handleCatalogInstall(entry),
          });
          btn.disabled = state.busy;
          actions.push(btn);
        } else if (entry.actionUrl) {
          actions.push(
            el('a', {
              className: 'eenk-btn',
              href: entry.actionUrl,
              target: '_blank',
              rel: 'noopener noreferrer',
              text: entry.actionLabel + ' ↗',
            })
          );
        }

        const shortDesc =
          entry.description.length > 220
            ? entry.description.slice(0, 217).trim() + '…'
            : entry.description;

        catalogListEl.appendChild(
          el('div', { className: 'eenk-row' }, [
            el('div', { className: 'eenk-row-main' }, [
              titleEl,
              el('div', { className: 'eenk-row-meta', text: metaParts.join(' · ') }),
              shortDesc ? el('div', { className: 'eenk-row-desc', text: shortDesc }) : null,
            ]),
            el('div', { className: 'eenk-row-actions' }, actions),
          ])
        );
      }
    }

    function renderAll() {
      refreshBtn.disabled = state.busy;
      renderInstalled();
      renderCatalog();
    }

    async function refreshInstalled() {
      try {
        const items = await listDir(STORIES_DIR);
        state.installed = items
          .filter((item) => item && item.name && !item.name.startsWith('.'))
          .filter((item) => item.isDirectory || /\.bin$/i.test(item.name))
          .sort((a, b) => a.name.localeCompare(b.name));
        state.installedLoaded = true;
      } catch (err) {
        state.installed = [];
        state.installedLoaded = true;
      }
      renderAll();
    }

    async function loadCatalog(allowRelay) {
      state.catalogState = 'loading';
      state.catalogError = '';
      renderCatalog();
      try {
        state.catalog = await fetchCatalog({ api, allowRelay: !!allowRelay });
        state.catalogState = 'ready';
      } catch (err) {
        state.catalog = [];
        state.catalogState = 'error';
        state.catalogError = (err && err.message) || 'network error';
      }
      renderCatalog();
    }

    async function handleDelete(fullPath, isDirectory, displayName) {
      if (state.busy) return;
      state.busy = true;
      state.confirmDeletePath = null;
      renderAll();
      showBanner('info', 'Removing ' + displayName + '…');
      try {
        await deletePathRecursive(fullPath, isDirectory);
        showBanner('ok', 'Removed "' + displayName + '" from ' + STORIES_DIR + '/');
        await refreshInstalled();
      } catch (err) {
        showBanner('err', 'Failed to remove ' + displayName + ': ' + err.message);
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
        showBanner(
          'ok',
          'Installed "' + res.title + '" to ' + res.destDir + '/ (' + res.fileCount + ' files, ' + formatSize(res.totalBytes) + ')'
        );
        await refreshInstalled();
      } catch (err) {
        showBanner('err', 'Install failed for "' + entry.title + '": ' + err.message);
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
      const looseFiles = files.filter((f) => /\.(bin|media|epdfont)$/i.test(f.name));

      if (archiveFiles.length === 0 && looseFiles.length === 0) {
        showBanner('err', 'Drop .eenk story packages or .bin (+ .media / .epdfont) files.');
        return;
      }

      state.busy = true;
      renderAll();

      const succeeded = [];
      const failed = [];
      const totalJobs = archiveFiles.length + (looseFiles.length > 0 ? 1 : 0);
      let jobIdx = 0;

      try {
        for (let i = 0; i < archiveFiles.length; i++) {
          jobIdx++;
          const file = archiveFiles[i];
          const prefix = totalJobs > 1 ? '[' + jobIdx + '/' + totalJobs + '] ' : '';
          try {
            showBanner('info', prefix + 'Unpacking ' + file.name + '…', 5);
            const buf = await file.arrayBuffer();
            const pkg = await prepareStoryPackage(buf, file.name);
            const res = await installPreparedStory(pkg, {
              onProgress: (p) => showBanner('info', prefix + pkg.title + ': ' + p.label, p.pct),
            });
            succeeded.push(res.title + ' (' + res.destDir + '/)');
          } catch (err) {
            failed.push(file.name + ': ' + err.message);
          }
        }

        if (looseFiles.length > 0) {
          jobIdx++;
          const prefix = totalJobs > 1 ? '[' + jobIdx + '/' + totalJobs + '] ' : '';
          try {
            showBanner('info', prefix + 'Reading selected story files…', 5);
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
            succeeded.push(res.title + ' (' + res.destDir + '/)');
          } catch (err) {
            failed.push(err.message);
          }
        }

        await refreshInstalled();

        if (failed.length === 0) {
          showBanner(
            'ok',
            succeeded.length === 1
              ? 'Installed ' + succeeded[0]
              : 'Installed ' + succeeded.length + ' stories: ' + succeeded.join(', ')
          );
        } else if (succeeded.length > 0) {
          showBanner(
            'err',
            'Installed ' + succeeded.length + ', failed ' + failed.length + ' — ' + failed.join(' · ')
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

    const dropZone = el(
      'div',
      {
        className: 'eenk-drop',
        role: 'button',
        tabindex: '0',
        onClick: () => {
          if (!state.busy) fileInput.click();
        },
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
        el('p', {
          className: 'eenk-drop-title',
          text: 'Drop .eenk story packages here — or click to browse',
        }),
        el('p', {
          className: 'eenk-drop-hint',
          text: 'Unpacks .eenk archives (.bin, .media, .epdfont) directly into /stories/<title>/. Multiple packages or raw .bin + sidecars supported.',
        }),
      ]
    );

    fileInput.addEventListener('change', () => {
      if (fileInput.files && fileInput.files.length > 0) {
        clearBanner();
        handleSelectedFiles(fileInput.files);
      }
    });

    container.replaceChildren(
      el('div', { className: 'eenk-header' }, [
        el('div', {}, [
          el('h2', { text: 'eenk Story Manager' }),
          el('p', {
            className: 'eenk-subtitle',
            text: 'Install Ink interactive fiction stories for the eenk reader app.',
          }),
        ]),
        refreshBtn,
      ]),
      fileInput,
      dropZone,
      banner,
      el('div', { className: 'eenk-section' }, [
        el('div', { className: 'eenk-section-head' }, [
          el('h3', { text: 'Installed Stories' }),
          installedCountEl,
        ]),
        installedListEl,
      ]),
      el('div', { className: 'eenk-section' }, [
        el('div', { className: 'eenk-section-head' }, [
          el('h3', { text: 'eenk Story Catalog' }),
          catalogBtn,
        ]),
        catalogListEl,
      ])
    );

    renderAll();
    refreshInstalled();
    loadCatalog();
  }

  /* ── Registration & exports ─────────────────────────────────────────── */

  const exported = {
    CATALOG_URL,
    CATALOG_BASE_URL,
    STORIES_DIR,
    TEMP_DL_FILENAME,
    sanitizeSlug,
    folderNameFromTitle,
    planPackageEntry,
    parseStoryMetadata,
    formatSize,
    stripHtmlToText,
    unpackZip,
    prepareLooseFiles,
    prepareStoryPackage,
    resolveCorsFriendlyUrl,
    extractExternalPackageUrl,
    resolveCatalogEntry,
    listDir,
    ensureDir,
    uploadFile,
    deletePathRecursive,
    downloadRemoteBytes,
    fetchCatalog,
    installPreparedStory,
    installCatalogEntry,
    mountPlugin,
  };

  if (typeof module !== 'undefined' && module.exports) {
    module.exports = exported;
  }

  if (typeof root !== 'undefined' && root.CrossPoint && typeof root.CrossPoint.registerPlugin === 'function') {
    root.CrossPoint.registerPlugin(mountPlugin);
  }
})(typeof globalThis !== 'undefined' ? globalThis : window);
