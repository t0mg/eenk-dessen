#!/usr/bin/env node
'use strict';

const assert = require('assert');
const fs = require('fs');
const path = require('path');
const zlib = require('zlib');

const plugin = require('../eenk.crosspoint-plugin/plugin.js');

/* ── Helpers to construct valid eenk binaries, ENKM media & ZIP archives ─ */

function makeStoryBin({ title = 'Test Story', author = 'Tester', fontName = '', flags = 1 } = {}) {
  const buf = new Uint8Array(256);
  const enc = new TextEncoder();
  buf.set(enc.encode('eenk'), 0);
  const view = new DataView(buf.buffer);
  view.setUint16(4, 1, true); // version = 1
  const t = enc.encode(title).subarray(0, 63);
  buf.set(t, 8);
  const a = enc.encode(author).subarray(0, 31);
  buf.set(a, 72);
  view.setUint32(104, 1735000000, true);
  view.setUint32(108, flags, true);
  const f = enc.encode(fontName).subarray(0, 15);
  buf[112] = f.length;
  buf.set(f, 113);
  buf.set(enc.encode('INK_PAYLOAD_BYTES'), 128);
  return buf;
}

function makeEnkmMedia(images) {
  const headerSize = 8 + images.length * 20;
  let dataSize = 0;
  for (const img of images) dataSize += img.data.length;
  const buf = new Uint8Array(headerSize + dataSize);
  const view = new DataView(buf.buffer);
  buf.set(new TextEncoder().encode('ENKM'), 0);
  view.setUint32(4, images.length, true);

  let dataOff = headerSize;
  for (let i = 0; i < images.length; i++) {
    const img = images[i];
    const dirOff = 8 + i * 20;
    view.setUint32(dirOff + 0, plugin.fnv1a32(img.name), true);
    view.setUint32(dirOff + 4, dataOff, true);
    view.setUint32(dirOff + 8, img.data.length, true);
    view.setUint32(dirOff + 12, img.width, true);
    view.setUint32(dirOff + 16, img.height, true);
    buf.set(img.data, dataOff);
    dataOff += img.data.length;
  }
  return buf;
}

function crc32(bytes) {
  let c = 0xffffffff;
  for (let i = 0; i < bytes.length; i++) {
    c ^= bytes[i];
    for (let k = 0; k < 8; k++) {
      c = (c >>> 1) ^ (0xedb88320 & -(c & 1));
    }
  }
  return (c ^ 0xffffffff) >>> 0;
}

function buildZip(entries, comment = '') {
  const enc = new TextEncoder();
  const localParts = [];
  const cdParts = [];
  let offset = 0;

  for (const e of entries) {
    const nameBytes = enc.encode(e.name);
    const raw = e.data instanceof Uint8Array ? e.data : new Uint8Array(e.data);
    const method = e.deflate ? 8 : 0;
    const payload = e.deflate ? new Uint8Array(zlib.deflateRawSync(raw)) : raw;
    const crc = crc32(raw);

    const lh = new Uint8Array(30 + nameBytes.length);
    const lv = new DataView(lh.buffer);
    lv.setUint32(0, 0x04034b50, true);
    lv.setUint16(4, 20, true);
    lv.setUint16(8, method, true);
    lv.setUint32(14, crc, true);
    lv.setUint32(18, payload.length, true);
    lv.setUint32(22, raw.length, true);
    lv.setUint16(26, nameBytes.length, true);
    lh.set(nameBytes, 30);

    localParts.push(lh, payload);

    const cd = new Uint8Array(46 + nameBytes.length);
    const cv = new DataView(cd.buffer);
    cv.setUint32(0, 0x02014b50, true);
    cv.setUint16(4, 20, true);
    cv.setUint16(6, 20, true);
    cv.setUint16(10, method, true);
    cv.setUint32(16, crc, true);
    cv.setUint32(20, payload.length, true);
    cv.setUint32(24, raw.length, true);
    cv.setUint16(28, nameBytes.length, true);
    cv.setUint32(42, offset, true);
    cd.set(nameBytes, 46);
    cdParts.push(cd);

    offset += lh.length + payload.length;
  }

  const cdOffset = offset;
  let cdSize = 0;
  for (const p of cdParts) cdSize += p.length;

  const commentBytes = enc.encode(comment);
  const eocd = new Uint8Array(22 + commentBytes.length);
  const ev = new DataView(eocd.buffer);
  ev.setUint32(0, 0x06054b50, true);
  ev.setUint16(8, entries.length, true);
  ev.setUint16(10, entries.length, true);
  ev.setUint32(12, cdSize, true);
  ev.setUint32(16, cdOffset, true);
  ev.setUint16(20, commentBytes.length, true);
  eocd.set(commentBytes, 22);

  const total = cdOffset + cdSize + eocd.length;
  const out = new Uint8Array(total);
  let pos = 0;
  for (const p of [...localParts, ...cdParts, eocd]) {
    out.set(p, pos);
    pos += p.length;
  }
  return out;
}

/* ── Tests ──────────────────────────────────────────────────────────── */

async function run() {
  // 1. Folder sanitization & save filename derivation (matching EenkPackage & DessenFs)
  assert.strictEqual(plugin.folderNameFromTitle('PSYPHON'), 'psyphon');
  assert.strictEqual(
    plugin.folderNameFromTitle('Love is like sinking into a pinpoint black hole '),
    'love_is_like_sinking_into_a_pinp'
  );
  assert.strictEqual(plugin.folderNameFromTitle('Panique à Mandonez'), 'panique_mandonez');
  assert.strictEqual(plugin.folderNameFromTitle('', 'My-Cool-Story.eenk'), 'my_cool_story');
  assert.strictEqual(plugin.folderNameFromTitle('!!!', ''), 'story');

  assert.strictEqual(plugin.saveFileNameForStem('psyphon'), 'save-psyphon.sav');
  assert.strictEqual(
    plugin.saveFileNameForStem('love_is_like_sinking_into_a_pinp'),
    'save-love_is_like_sinking_into_a_pinp.sav'
  );
  assert.strictEqual(plugin.saveFileNameForStem('my_story.bin'), 'save-my_story.sav');

  // 2. Package entry planning (matching TargetHost::Eenk)
  assert.deepStrictEqual(plugin.planPackageEntry('core.bin'), {
    kind: 'bin',
    shouldExtract: true,
    destFileName: 'story.bin',
  });
  assert.deepStrictEqual(plugin.planPackageEntry('sub/Core.MEDIA'), {
    kind: 'media',
    shouldExtract: true,
    destFileName: 'story.media',
  });
  assert.deepStrictEqual(plugin.planPackageEntry('fonts/Quantico-italic.epdfont'), {
    kind: 'epdfont',
    shouldExtract: true,
    destFileName: 'Quantico-italic.epdfont',
  });
  for (const bad of [
    '../evil.bin',
    '/abs/story.bin',
    'a//b.bin',
    '__MACOSX/._story.bin',
    '.hidden.bin',
    'folder/',
    'Font.ttf',
    'Font.cpfont',
    'README.txt',
  ]) {
    assert.strictEqual(plugin.planPackageEntry(bad).shouldExtract, false, 'should reject ' + bad);
  }

  // 3. StoryMetadata & ENKM 1-bit thumbnail parsing (synthetic + real fixtures)
  const synBin = makeStoryBin({
    title: 'Panique à Mandonez',
    author: 'Ju / smwhr',
    fontName: 'Literata',
    flags: 1,
  });
  const meta = plugin.parseStoryMetadata(synBin);
  assert.strictEqual(meta.title, 'Panique à Mandonez');
  assert.strictEqual(meta.author, 'Ju / smwhr');
  assert.strictEqual(meta.fontName, 'Literata');
  assert.strictEqual(meta.hasMedia, true);
  assert.strictEqual(plugin.parseStoryMetadata(new Uint8Array(128)), null);
  assert.strictEqual(plugin.parseStoryMetadata(new Uint8Array(10)), null);

  const thumbPixels = new Uint8Array([0xaa, 0x55, 0xff, 0x00, 0xaa, 0x55, 0xff, 0x00]); // 16x4
  const coverPixels = new Uint8Array(32).fill(0xf0); // 16x16
  const mediaWithBoth = makeEnkmMedia([
    { name: '@cover', width: 16, height: 16, data: coverPixels },
    { name: '@thumbnail', width: 16, height: 4, data: thumbPixels },
  ]);
  const decodedThumb = plugin.extractMediaCover(mediaWithBoth);
  assert.strictEqual(decodedThumb.width, 16);
  assert.strictEqual(decodedThumb.height, 4);
  assert.deepStrictEqual(decodedThumb.data, thumbPixels);

  const mediaCoverOnly = makeEnkmMedia([
    { name: '@cover', width: 16, height: 16, data: coverPixels },
  ]);
  const decodedCover = plugin.extractMediaCover(mediaCoverOnly);
  assert.strictEqual(decodedCover.width, 16);
  assert.strictEqual(decodedCover.height, 16);

  const realMediaPath = path.join(
    __dirname,
    '..',
    '..',
    'eenk',
    'docs',
    'assets-webonly',
    'stories',
    'psyphon',
    'core.media'
  );
  if (fs.existsSync(realMediaPath)) {
    const realMedia = new Uint8Array(fs.readFileSync(realMediaPath));
    const realThumb = plugin.extractMediaCover(realMedia);
    assert.ok(realThumb && realThumb.width > 0 && realThumb.height > 0, 'real psyphon core.media thumbnail should decode');
  }

  // 4. ZIP (.eenk) unpacking with STORE + DEFLATE + comment + decoded thumbnail
  const fontBytes = new TextEncoder().encode('EPDFONT_TEST_DATA_'.repeat(30));
  const zipBytes = buildZip(
    [
      { name: 'panique/core.bin', data: synBin, deflate: false },
      { name: 'panique/core.media', data: mediaWithBoth, deflate: true },
      { name: 'panique/fonts/MyFont.epdfont', data: fontBytes, deflate: true },
      { name: '__MACOSX/._core.bin', data: synBin, deflate: false },
      { name: '../escape.bin', data: synBin, deflate: false },
      { name: 'panique/MyFont.ttf', data: new Uint8Array([1, 2, 3]), deflate: false },
    ],
    'Created by eenky'
  );

  const pkg = await plugin.prepareStoryPackage(zipBytes, 'PaniqueAMandonez.eenk');
  assert.strictEqual(pkg.title, 'Panique à Mandonez');
  assert.strictEqual(pkg.folderName, 'panique_mandonez');
  assert.ok(pkg.coverBitmap && pkg.coverBitmap.width === 16 && pkg.coverBitmap.height === 4);
  assert.deepStrictEqual(
    pkg.files.map((f) => f.destFileName),
    ['story.bin', 'story.media', 'MyFont.epdfont']
  );

  const badZip = buildZip([{ name: 'story.bin', data: new Uint8Array(200), deflate: false }]);
  await assert.rejects(() => plugin.prepareStoryPackage(badZip, 'bad.eenk'), /Invalid eenk story/);

  // 5. Catalog resolution + multi-paragraph full description parsing
  const paras = plugin.htmlToParagraphs('First <i>para</i>.<br><br>Second &amp; final.<br>Line two.');
  assert.deepStrictEqual(paras, ['First para.', 'Second & final. Line two.']);

  const catalogPath = path.join(__dirname, '..', '..', 'eenk', 'docs', 'catalog.json');
  let catalogEntries = [];
  if (fs.existsSync(catalogPath)) {
    const rawCatalog = JSON.parse(fs.readFileSync(catalogPath, 'utf8'));
    catalogEntries = Object.keys(rawCatalog).map((s) => plugin.resolveCatalogEntry(s, rawCatalog[s]));
    const bySlug = Object.fromEntries(catalogEntries.map((e) => [e.slug, e]));

    assert.strictEqual(bySlug['psyphon'].installType, 'files');
    assert.strictEqual(
      bySlug['psyphon'].thumbnailUrl,
      'https://t0mg.github.io/eenk/assets/stories/psyphon/thumbnail.jpg'
    );
    assert.strictEqual(bySlug['love'].expectedFolderName, 'love_is_like_sinking_into_a_pinp');
    assert.strictEqual(bySlug['love'].paragraphs.length, 4);
    assert.strictEqual(bySlug['panique-a-mandonez'].installType, 'eenk');
    assert.strictEqual(bySlug['lone-wolf'].installType, 'external');
    assert.strictEqual(bySlug['lone-wolf'].paragraphs.length, 2);
  }

  // 6. Unified mergeStoryEntries + filterStories + save matching
  if (catalogEntries.length > 0) {
    const merged = plugin.mergeStoryEntries({
      installed: [
        { name: 'psyphon', isDirectory: true, size: 0 },
        { name: 'love_is_like_sinking_into_a_pinp', isDirectory: true, size: 0 },
        { name: 'highway_holocaust', isDirectory: true, size: 0 },
      ],
      catalog: catalogEntries,
      saves: [
        { name: 'save-psyphon.sav', isDirectory: false, size: 90064 },
        { name: 'save-highway_holocaust.sav', isDirectory: false, size: 23837 },
        { name: 'save-panique_mandonez.sav', isDirectory: false, size: 3871 },
        { name: 'app.bin', isDirectory: false, size: 294920 },
      ],
      localMeta: {
        highway_holocaust: {
          probed: true,
          title: 'Highway Holocaust',
          author: 'Joe Dever',
          coverBitmap: decodedThumb,
        },
      },
    });

    // 7 catalog + 1 non-catalog local (highway_holocaust) = 8 unified items
    assert.strictEqual(merged.length, catalogEntries.length + 1);
    const psy = merged.find((x) => x.id === 'cat:psyphon');
    assert.strictEqual(psy.isInstalled, true);
    assert.strictEqual(psy.inCatalog, true);
    assert.strictEqual(psy.saveFile.name, 'save-psyphon.sav');
    assert.strictEqual(psy.saveFile.size, 90064);

    const love = merged.find((x) => x.id === 'cat:love');
    assert.strictEqual(love.isInstalled, true);
    assert.strictEqual(love.installedItem.name, 'love_is_like_sinking_into_a_pinp');

    const hh = merged.find((x) => x.id === 'local:highway_holocaust');
    assert.strictEqual(hh.title, 'Highway Holocaust');
    assert.strictEqual(hh.author, 'Joe Dever');
    assert.strictEqual(hh.coverBitmap, decodedThumb);
    assert.strictEqual(hh.saveFile.name, 'save-highway_holocaust.sav');

    // Uninstalled catalog item still surfaces orphan save if present
    const panique = merged.find((x) => x.id === 'cat:panique-a-mandonez');
    assert.strictEqual(panique.isInstalled, false);
    assert.strictEqual(panique.saveFile.name, 'save-panique_mandonez.sav');

    assert.strictEqual(plugin.filterStories(merged, 'installed').length, 3);
    assert.strictEqual(plugin.filterStories(merged, 'catalog').length, catalogEntries.length);
    assert.strictEqual(plugin.filterStories(merged, 'all').length, merged.length);
    // Catalog tab preserves curated catalog.json order
    assert.strictEqual(plugin.filterStories(merged, 'catalog')[0].id, 'cat:psyphon');
  }

  // 7. Lazy local probe (probeInstalledStoryOnSd)
  const probed = await plugin.probeInstalledStoryOnSd(
    { name: 'panique_mandonez', path: '/stories/panique_mandonez', isDirectory: true, size: 0 },
    {
      fetchFn: async (url) => {
        if (url === '/api/files?path=%2Fstories%2Fpanique_mandonez') {
          return {
            ok: true,
            status: 200,
            json: async () => [
              { name: 'story.bin', isDirectory: false, size: synBin.length },
              { name: 'story.media', isDirectory: false, size: mediaWithBoth.length },
            ],
          };
        }
        if (url === '/download?path=%2Fstories%2Fpanique_mandonez%2Fstory.bin') {
          return { ok: true, status: 200, arrayBuffer: async () => synBin.buffer.slice(0) };
        }
        if (url === '/download?path=%2Fstories%2Fpanique_mandonez%2Fstory.media') {
          return { ok: true, status: 200, arrayBuffer: async () => mediaWithBoth.buffer.slice(0) };
        }
        throw new Error('Unexpected probe fetch: ' + url);
      },
    }
  );
  assert.strictEqual(probed.title, 'Panique à Mandonez');
  assert.strictEqual(probed.author, 'Ju / smwhr');
  assert.strictEqual(probed.coverBitmap.width, 16);
  assert.strictEqual(probed.coverBitmap.height, 4);

  // 7b. Streaming early-abort tests (must NOT download full 512KB .bin or 512KB .media)
  function makeChunkedStreamFetch(fullBytes, chunkSize = 4096) {
    let bytesServed = 0;
    let aborted = false;
    const fetchFn = async (_url, init = {}) => {
      if (init.signal) {
        init.signal.addEventListener('abort', () => {
          aborted = true;
        });
      }
      let off = 0;
      const body = new ReadableStream({
        pull(controller) {
          if (aborted || off >= fullBytes.length) {
            controller.close();
            return;
          }
          const end = Math.min(fullBytes.length, off + chunkSize);
          const chunk = fullBytes.slice(off, end);
          off = end;
          bytesServed += chunk.length;
          controller.enqueue(chunk);
        },
        cancel() {
          aborted = true;
        },
      });
      return { ok: true, status: 200, body };
    };
    return { fetchFn, stats: () => ({ bytesServed, aborted }) };
  }

  // 7b-1: 512 KB .bin -> aborts after reading first 4 KB chunk for 128-byte header
  const hugeBin = new Uint8Array(512 * 1024);
  hugeBin.set(synBin, 0);
  const binStream = makeChunkedStreamFetch(hugeBin, 4096);
  const binPrefix = await plugin.readResponsePrefix('/download?path=/stories/big/story.bin', 128, binStream.fetchFn);
  assert.strictEqual(plugin.parseStoryMetadata(binPrefix).title, 'Panique à Mandonez');
  assert.strictEqual(binStream.stats().aborted, true, '.bin stream must abort early');
  assert.ok(binStream.stats().bytesServed <= 8192, 'expected <= 8KB transferred, got ' + binStream.stats().bytesServed);

  // 7b-2: 600 KB .media with @thumbnail at start and big 500 KB illustration after -> aborts right after @thumbnail!
  const bigIllus = new Uint8Array(500 * 1024).fill(0x55);
  const bigMediaThumbFirst = makeEnkmMedia([
    { name: '@thumbnail', width: 16, height: 4, data: thumbPixels },
    { name: 'chapter1.png', width: 400, height: 1000, data: bigIllus },
  ]);
  const mediaStream1 = makeChunkedStreamFetch(bigMediaThumbFirst, 4096);
  const gotThumb1 = await plugin.fetchMediaThumbnailStreaming('/download?path=/stories/big/story.media', {
    fetchFn: mediaStream1.fetchFn,
  });
  assert.deepStrictEqual(gotThumb1.data, thumbPixels);
  assert.strictEqual(mediaStream1.stats().aborted, true, '.media stream must abort right after @thumbnail');
  assert.ok(
    mediaStream1.stats().bytesServed <= 8192,
    'expected <= 8KB transferred, got ' + mediaStream1.stats().bytesServed
  );

  // 7b-3: 600 KB .media with @cover near start and @thumbnail past 500 KB -> picks @cover and aborts early!
  const bigMediaCoverFirst = makeEnkmMedia([
    { name: '@cover', width: 16, height: 16, data: coverPixels },
    { name: 'chapter1.png', width: 400, height: 1000, data: bigIllus },
    { name: '@thumbnail', width: 16, height: 4, data: thumbPixels },
  ]);
  const mediaStream2 = makeChunkedStreamFetch(bigMediaCoverFirst, 4096);
  const gotCover2 = await plugin.fetchMediaThumbnailStreaming('/download?path=/stories/big/story.media', {
    fetchFn: mediaStream2.fetchFn,
    maxBytes: 100 * 1024,
  });
  assert.deepStrictEqual(gotCover2.data, coverPixels);
  assert.strictEqual(mediaStream2.stats().aborted, true);
  assert.ok(mediaStream2.stats().bytesServed <= 8192);

  // 7b-4: 600 KB .media where both images are past maxBytes -> aborts right after reading directory header!
  const bigMediaLate = makeEnkmMedia([
    { name: 'chapter1.png', width: 400, height: 1000, data: bigIllus },
    { name: '@thumbnail', width: 16, height: 4, data: thumbPixels },
  ]);
  const mediaStream3 = makeChunkedStreamFetch(bigMediaLate, 4096);
  const gotLate = await plugin.fetchMediaThumbnailStreaming('/download?path=/stories/big/story.media', {
    fetchFn: mediaStream3.fetchFn,
    maxBytes: 100 * 1024,
  });
  assert.strictEqual(gotLate, null);
  assert.strictEqual(mediaStream3.stats().aborted, true);
  assert.ok(mediaStream3.stats().bytesServed <= 8192);

  // 7b-5: Lone Wolf / Freeway Warrior style ~600 KB .media (illustrations first, @thumbnail at the end):
  //   - greedy probe (maxMediaBytes = 128KB) reads .bin metadata, skips 600KB .media (mediaProbed=false)
  //   - expand probe (default 2MB cap) streams .media and decodes @thumbnail cleanly (mediaProbed=true)
  let bigMediaDownloads = 0;
  const lwFetch = async (url, init) => {
    if (url === '/api/files?path=%2Fstories%2Flone_wolf') {
      return {
        ok: true,
        status: 200,
        json: async () => [
          { name: 'story.bin', isDirectory: false, size: hugeBin.length },
          { name: 'story.media', isDirectory: false, size: bigMediaLate.length },
        ],
      };
    }
    if (url.endsWith('story.bin')) {
      return makeChunkedStreamFetch(hugeBin, 4096).fetchFn(url, init);
    }
    if (url.endsWith('story.media')) {
      bigMediaDownloads++;
      return makeChunkedStreamFetch(bigMediaLate, 16384).fetchFn(url, init);
    }
    throw new Error('Unexpected lwFetch: ' + url);
  };
  const lwItem = { name: 'lone_wolf', path: '/stories/lone_wolf', isDirectory: true, size: 0 };
  const greedyRes = await plugin.probeInstalledStoryOnSd(lwItem, {
    fetchFn: lwFetch,
    maxMediaBytes: 128 * 1024,
  });
  assert.strictEqual(greedyRes.title, 'Panique à Mandonez');
  assert.strictEqual(greedyRes.metaProbed, true);
  assert.strictEqual(greedyRes.mediaProbed, false);
  assert.strictEqual(bigMediaDownloads, 0, 'greedy pass must skip >128KB .media without downloading it');

  const expandRes = await plugin.probeInstalledStoryOnSd(lwItem, {
    fetchFn: lwFetch,
    needMeta: false,
    needMedia: true,
  });
  assert.strictEqual(bigMediaDownloads, 1);
  assert.strictEqual(expandRes.mediaProbed, true);
  assert.deepStrictEqual(expandRes.coverBitmap.data, thumbPixels);

  // 8. CrossPoint HTTP install flow (mkdir name+path, upload ?path=&overwrite=1)
  const uploadedFiles = {};
  const mockFetch = async (url, init = {}) => {
    if (url === '/mkdir') {
      const params = new URLSearchParams(init.body);
      assert.ok(params.get('name') && params.get('path'));
      if (params.get('name') === 'stories') {
        return { ok: false, status: 400, text: async () => 'Folder already exists' };
      }
      return { ok: true, status: 200, text: async () => 'Folder created' };
    }
    if (url.startsWith('/upload?')) {
      const u = new URL('http://device' + url);
      assert.strictEqual(u.searchParams.get('path'), '/stories/panique_mandonez');
      assert.strictEqual(u.searchParams.get('overwrite'), '1');
      const filePart = init.body.get('file');
      uploadedFiles[filePart.name] = new Uint8Array(await filePart.arrayBuffer());
      return { ok: true, status: 200, text: async () => 'OK' };
    }
    throw new Error('Unexpected fetch: ' + url);
  };

  const installRes = await plugin.installPreparedStory(pkg, { fetchFn: mockFetch });
  assert.strictEqual(installRes.destDir, '/stories/panique_mandonez');
  assert.strictEqual(installRes.fileCount, 3);
  assert.deepStrictEqual(Object.keys(uploadedFiles).sort(), [
    'MyFont.epdfont',
    'story.bin',
    'story.media',
  ]);

  // 9. Catalog .eenk install with CORS failure -> automatic api.fetchToSd fallback + cleanup
  let stagedBytes = null;
  let tempDeleted = false;
  const corsMockApi = {
    name: 'eenk',
    dir: '/plugins/eenk',
    pluginFile: (f) => '/plugin?name=eenk&file=' + encodeURIComponent(f),
    fetchToSd: async (url, dest) => {
      assert.strictEqual(url, 'https://blog.smwhr.net/share/mandonez/PaniqueAMandonez.eenk');
      assert.strictEqual(dest, '/plugins/eenk/' + plugin.TEMP_DL_FILENAME);
      stagedBytes = zipBytes;
      return { ok: true, bytes: zipBytes.length };
    },
  };
  const corsUploads = [];
  const corsMockFetch = async (url, init = {}) => {
    if (url.startsWith('https://blog.smwhr.net/')) {
      throw new TypeError('Failed to fetch (CORS)');
    }
    if (url === '/plugin?name=eenk&file=' + plugin.TEMP_DL_FILENAME) {
      return {
        ok: true,
        status: 200,
        arrayBuffer: async () =>
          stagedBytes.buffer.slice(stagedBytes.byteOffset, stagedBytes.byteOffset + stagedBytes.byteLength),
      };
    }
    if (url === '/delete') {
      const p = new URLSearchParams(init.body).get('path');
      if (p === '/plugins/eenk/' + plugin.TEMP_DL_FILENAME) tempDeleted = true;
      return { ok: true, status: 200, text: async () => 'Deleted' };
    }
    if (url === '/mkdir') return { ok: true, status: 200, text: async () => 'OK' };
    if (url.startsWith('/upload?')) {
      corsUploads.push(init.body.get('file').name);
      return { ok: true, status: 200, text: async () => 'OK' };
    }
    throw new Error('Unexpected fetch: ' + url);
  };

  const paniqueEntry = plugin.resolveCatalogEntry('panique-a-mandonez', {
    title: 'Panique à Mandonez',
    author: 'Ju / smwhr',
    action: {
      label: 'Install',
      href: '../device-manager/?url=https%3A%2F%2Fblog.smwhr.net%2Fshare%2Fmandonez%2FPaniqueAMandonez.eenk',
    },
  });
  await plugin.installCatalogEntry(paniqueEntry, { api: corsMockApi, fetchFn: corsMockFetch });
  assert.strictEqual(tempDeleted, true);
  assert.deepStrictEqual(corsUploads, ['story.bin', 'story.media', 'MyFont.epdfont']);

  // 10. Non-empty recursive folder deletion
  const delCalls = [];
  const delMockFetch = async (url, init = {}) => {
    if (url === '/api/files?path=%2Fstories%2Fpsyphon') {
      return {
        ok: true,
        status: 200,
        json: async () => [
          { name: 'story.bin', isDirectory: false, size: 100 },
          { name: 'story.media', isDirectory: false, size: 200 },
          { name: 'sub', isDirectory: true, size: 0 },
        ],
      };
    }
    if (url === '/api/files?path=%2Fstories%2Fpsyphon%2Fsub') {
      return {
        ok: true,
        status: 200,
        json: async () => [{ name: 'extra.epdfont', isDirectory: false, size: 50 }],
      };
    }
    if (url === '/delete') {
      const p = new URLSearchParams(init.body);
      delCalls.push(p.get('paths') ? JSON.parse(p.get('paths')) : p.get('path'));
      return { ok: true, status: 200, text: async () => 'OK' };
    }
    throw new Error('Unexpected fetch: ' + url);
  };
  await plugin.deletePathRecursive('/stories/psyphon', true, delMockFetch);
  assert.deepStrictEqual(delCalls, [
    ['/stories/psyphon/sub/extra.epdfont'],
    '/stories/psyphon/sub',
    ['/stories/psyphon/story.bin', '/stories/psyphon/story.media'],
    '/stories/psyphon',
  ]);

  // 11. Validate manifest.json
  const manifest = JSON.parse(
    fs.readFileSync(path.join(__dirname, '..', 'eenk.crosspoint-plugin', 'manifest.json'), 'utf8')
  );
  assert.strictEqual(manifest.name, 'eenk');
  assert.strictEqual(manifest.title, 'eenk');
  assert.strictEqual(manifest.mount, 'files');
  assert.deepStrictEqual(manifest.requires, ['psram']);
  assert.deepStrictEqual(manifest.compatibility, {
    firmware_family: ['crosspoint'],
    plugin_api_min: 1,
    recommended: { min_psram_mb: 4 },
  });
  assert.ok(
    Array.isArray(manifest.files) &&
      manifest.files.includes('manifest.json') &&
      manifest.files.includes('plugin.js') &&
      manifest.files.includes('app.bin') &&
      manifest.files.includes('README.md') &&
      manifest.files.includes('DETAILS.md')
  );

  // 12. Validate WebUI i18n (EN & FR key + placeholder parity)
  assert.strictEqual(plugin.detectWebLocale('fr'), 'fr');
  assert.strictEqual(plugin.detectWebLocale('fr-FR'), 'fr');
  assert.strictEqual(plugin.detectWebLocale('FR_CA'), 'fr');
  assert.strictEqual(plugin.detectWebLocale('en-US'), 'en');
  assert.strictEqual(plugin.detectWebLocale('de-DE'), 'en');
  const enKeys = Object.keys(plugin.I18N_STRINGS.en);
  const frKeys = Object.keys(plugin.I18N_STRINGS.fr);
  assert.deepStrictEqual(frKeys.slice().sort(), enKeys.slice().sort());
  for (const k of enKeys) {
    const enVars = (plugin.I18N_STRINGS.en[k].match(/\{[a-zA-Z0-9_]+\}/g) || []).sort();
    const frVars = (plugin.I18N_STRINGS.fr[k].match(/\{[a-zA-Z0-9_]+\}/g) || []).sort();
    assert.deepStrictEqual(frVars, enVars, `placeholder mismatch for i18n key ${k}`);
  }
  assert.strictEqual(
    plugin.translate('fr', 'installedBanner', { title: 'PSYPHON', dir: '/stories/psyphon', n: 4, size: '250.0 KB' }),
    '« PSYPHON » installée dans /stories/psyphon/ (4 fichiers, 250.0 KB)'
  );

  // 13. Z-code & Z-Blorb support (extensions, saves, IFmd + Fspc cover, ZIP, catalog, SD probe)
  for (const ok of ['a.z1', 'b.z2', 'zork1.z3', 'c.z4', 'french_demo.z5', 'd.z7', 'e.z8', 'Galatea.zblorb', 'f.ZLB']) {
    assert.strictEqual(plugin.isZStoryFilename(ok), true, 'expected Z story: ' + ok);
  }
  for (const bad of ['arthur.z6', 'story.bin', 'game.ulx', 'readme.txt', 'foo.z9']) {
    assert.strictEqual(plugin.isZStoryFilename(bad), false, 'expected non-Z story: ' + bad);
  }
  assert.strictEqual(plugin.saveFileNameForStem('zork1.z3'), 'save-zork1.sav');
  assert.strictEqual(plugin.saveFileNameForStem('Galatea.zblorb'), 'save-Galatea.sav');

  const zorkFixture = path.join(__dirname, 'fixtures', 'zork1.z3');
  if (fs.existsSync(zorkFixture)) {
    const zorkBytes = new Uint8Array(fs.readFileSync(zorkFixture));
    const zmFull = plugin.parseZStoryMetadata(zorkBytes, 'zork1.z3');
    assert.ok(zmFull && zmFull.isZCode && !zmFull.isBlorb);
    assert.strictEqual(zmFull.zVersion, 3);
    assert.strictEqual(zmFull.title, 'Zork1');
    assert.strictEqual(zmFull.author, 'Z-Machine v3');
    assert.ok(zmFull.ifid.startsWith('ZCODE-'));

    // Header-only 64-byte prefix probe (matches probeInstalledStoryOnSd streaming!)
    const zmPrefix = plugin.parseZStoryMetadata(zorkBytes.subarray(0, 64), 'zork1.z3');
    assert.ok(zmPrefix && zmPrefix.zVersion === 3);

    // Prepare loose Z-code upload & ZIP containing Z-code file
    const zPkg = plugin.prepareLooseFiles([{ name: 'zork1.z3', data: zorkBytes }]);
    assert.strictEqual(zPkg.isZCode, true);
    assert.strictEqual(zPkg.folderName, 'zork1');
    assert.deepStrictEqual(zPkg.files.map((f) => f.destFileName), ['zork1.z3']);

    const zZip = buildZip([{ name: 'archive/zork1.z3', data: zorkBytes, deflate: true }]);
    const zZipPkg = await plugin.prepareStoryPackage(zZip, 'zork1.zip');
    assert.strictEqual(zZipPkg.isZCode, true);
    assert.strictEqual(zZipPkg.files[0].destFileName, 'zork1.z3');
  }

  // Synthetic Z-Blorb with RIdx + ZCOD + JPEG + Fspc + IFmd
  function buildTestBlorb() {
    const enc = new TextEncoder();
    const zcod = new Uint8Array(128);
    zcod[0] = 5; // v5
    zcod[0x03] = 3; // release 3
    zcod[0x04] = 0x00; zcod[0x05] = 0x60; // highMem = 96
    zcod[0x0e] = 0x00; zcod[0x0f] = 0x50; // staticMem = 80
    zcod.set(enc.encode('040208'), 0x12);
    zcod[0x1c] = 0x2b; zcod[0x1d] = 0xc1;

    const jpeg = new Uint8Array([0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 0xff, 0xd9]);
    const xml = enc.encode(
      '<?xml version="1.0"?><ifindex><story>' +
        '<identification><ifid>ZCODE-3-040208-2BC1</ifid></identification>' +
        '<bibliographic><title>Galatea</title><author>Emily Short</author>' +
        '<description>An animated statue.<br/>Talk to her.</description></bibliographic>' +
        '</story></ifindex>'
    );

    function chunk(id, payload) {
      const pad = payload.length & 1;
      const buf = new Uint8Array(8 + payload.length + pad);
      buf.set(enc.encode(id), 0);
      new DataView(buf.buffer).setUint32(4, payload.length, false);
      buf.set(payload, 8);
      return buf;
    }

    // Offset layout: 12 (FORM+size+IFRS) + RIdx (8+4+24=36) = 48 (ZCOD)
    const ridxPayload = new Uint8Array(4 + 24);
    const rv = new DataView(ridxPayload.buffer);
    rv.setUint32(0, 2, false);
    const zcodChunk = chunk('ZCOD', zcod);
    const jpegChunk = chunk('JPEG', jpeg);
    const fspcPayload = new Uint8Array(4);
    new DataView(fspcPayload.buffer).setUint32(0, 1, false);
    const fspcChunk = chunk('Fspc', fspcPayload);
    const ifmdChunk = chunk('IFmd', xml);

    const zcodOff = 12 + 8 + ridxPayload.length;
    const jpegOff = zcodOff + zcodChunk.length;
    ridxPayload.set(enc.encode('Exec'), 4);
    rv.setUint32(8, 0, false);
    rv.setUint32(12, zcodOff, false);
    ridxPayload.set(enc.encode('Pict'), 16);
    rv.setUint32(20, 1, false);
    rv.setUint32(24, jpegOff, false);
    const ridxChunk = chunk('RIdx', ridxPayload);

    const bodyLen = 4 + ridxChunk.length + zcodChunk.length + jpegChunk.length + fspcChunk.length + ifmdChunk.length;
    const form = new Uint8Array(8 + bodyLen);
    form.set(enc.encode('FORM'), 0);
    new DataView(form.buffer).setUint32(4, bodyLen, false);
    form.set(enc.encode('IFRS'), 8);
    let p = 12;
    for (const c of [ridxChunk, zcodChunk, jpegChunk, fspcChunk, ifmdChunk]) {
      form.set(c, p);
      p += c.length;
    }
    return form;
  }

  const blorbBytes = buildTestBlorb();
  const bm = plugin.parseZStoryMetadata(blorbBytes, 'Galatea.zblorb');
  assert.ok(bm && bm.isBlorb && bm.isZCode);
  assert.strictEqual(bm.zVersion, 5);
  assert.strictEqual(bm.title, 'Galatea');
  assert.strictEqual(bm.author, 'Emily Short');
  assert.strictEqual(bm.ifid, 'ZCODE-3-040208-2BC1');
  assert.deepStrictEqual(bm.paragraphs, ['An animated statue.', 'Talk to her.']);
  assert.ok(bm.coverImage && bm.coverImage.mime === 'image/jpeg' && bm.coverImage.bytes.length === 8);

  const blorbPkg = plugin.prepareZCodeFiles([{ name: 'Galatea.zblorb', data: blorbBytes }]);
  assert.strictEqual(blorbPkg.folderName, 'galatea');
  assert.ok(blorbPkg.thumbDataUrl.startsWith('data:image/jpeg;base64,'));

  // Catalog Z-code entry (backwards-compatible zcode_files key) + install + merge
  const zCatEntry = plugin.resolveCatalogEntry('galatea', {
    title: 'Galatea',
    author: 'Emily Short',
    description: 'Conversation with an animated statue.',
    zcode_files: ['https://example.org/Galatea.zblorb'],
    action: { label: 'Requires eenk v0.2+', href: 'https://ifdb.org/viewgame?id=urxrv27t7qtu52lb' },
  });
  assert.strictEqual(zCatEntry.isZCode, true);
  assert.strictEqual(zCatEntry.installType, 'files');
  assert.deepStrictEqual(zCatEntry.fileUrls, ['https://example.org/Galatea.zblorb']);

  const zUploads = [];
  const zInstallFetch = async (url, init = {}) => {
    if (url === 'https://example.org/Galatea.zblorb') {
      return { ok: true, status: 200, arrayBuffer: async () => blorbBytes.buffer.slice(0) };
    }
    if (url === '/mkdir') return { ok: true, status: 200, text: async () => 'OK' };
    if (url.startsWith('/upload?')) {
      zUploads.push({ url, file: init.body.get('file').name });
      return { ok: true, status: 200, text: async () => 'OK' };
    }
    throw new Error('Unexpected fetch: ' + url);
  };
  const zInstRes = await plugin.installCatalogEntry(zCatEntry, { fetchFn: zInstallFetch });
  assert.strictEqual(zInstRes.isZCode, true);
  assert.strictEqual(zInstRes.destDir, '/stories/galatea');
  assert.deepStrictEqual(zUploads, [{ url: '/upload?path=%2Fstories%2Fgalatea&overwrite=1', file: 'Galatea.zblorb' }]);

  const mergedZ = plugin.mergeStoryEntries({
    installed: [{ name: 'galatea', isDirectory: true, size: 0 }],
    catalog: [zCatEntry],
    saves: [{ name: 'save-galatea.sav', isDirectory: false, size: 4096 }],
    localMeta: {},
  });
  assert.strictEqual(mergedZ.length, 1);
  assert.strictEqual(mergedZ[0].isZCode, true);
  assert.strictEqual(mergedZ[0].isInstalled, true);
  assert.strictEqual(mergedZ[0].saveFile.name, 'save-galatea.sav');

  // 13. Captive portal mini-browser detection (Android WebView, iOS/macOS CNA vs full browsers)
  assert.strictEqual(
    plugin.isCaptivePortalBrowser(
      'Mozilla/5.0 (Linux; Android 15; Pixel 8 Build/AP3A; wv) AppleWebKit/537.36 (KHTML, like Gecko) Version/4.0 Chrome/130.0.0.0 Mobile Safari/537.36'
    ),
    true
  );
  assert.strictEqual(
    plugin.isCaptivePortalBrowser(
      'Mozilla/5.0 (iPhone; CPU iPhone OS 18_0 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Mobile/15E148'
    ),
    true
  );
  assert.strictEqual(
    plugin.isCaptivePortalBrowser('CaptiveNetworkSupport-450 wispr'),
    true
  );
  assert.strictEqual(
    plugin.isCaptivePortalBrowser(
      'Mozilla/5.0 (Linux; Android 15; Pixel 8) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/130.0.0.0 Mobile Safari/537.36'
    ),
    false
  );
  assert.strictEqual(
    plugin.isCaptivePortalBrowser(
      'Mozilla/5.0 (iPhone; CPU iPhone OS 18_0 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/18.0 Mobile/15E148 Safari/604.1'
    ),
    false
  );
  assert.strictEqual(
    plugin.isCaptivePortalBrowser(
      'Mozilla/5.0 (X11; Linux x86_64; rv:131.0) Gecko/20100101 Firefox/131.0'
    ),
    false
  );
  assert.strictEqual(plugin.isCaptivePortalBrowser(''), false);

  console.log('  PASS (all plugin.js unit, merge, ENKM thumbnail, Z-code/Blorb, i18n, captive portal & HTTP contract tests passed)');
}

run().catch((err) => {
  console.error('FAIL:', err);
  process.exit(1);
});
