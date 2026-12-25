#!/usr/bin/env node
'use strict';

const assert = require('assert');
const fs = require('fs');
const path = require('path');
const zlib = require('zlib');

const plugin = require('../plugin.js');

/* ── Helpers to construct valid eenk binaries & ZIP/.eenk archives ───── */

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
  // Fake payload after 128-byte header
  buf.set(enc.encode('INK_PAYLOAD_BYTES'), 128);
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

/**
 * Build a standard ZIP buffer supporting STORE (method 0) and DEFLATE (method 8)
 * plus optional trailing archive comment.
 */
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
  // 1. Folder sanitization (exact match to EenkPackage.cpp)
  assert.strictEqual(plugin.folderNameFromTitle('PSYPHON'), 'psyphon');
  assert.strictEqual(
    plugin.folderNameFromTitle('Love is like sinking into a pinpoint black hole '),
    'love_is_like_sinking_into_a_pinp'
  );
  assert.strictEqual(plugin.folderNameFromTitle('Panique à Mandonez'), 'panique_mandonez');
  assert.strictEqual(plugin.folderNameFromTitle('', 'My-Cool-Story.eenk'), 'my_cool_story');
  assert.strictEqual(plugin.folderNameFromTitle('!!!', ''), 'story');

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

  // 3. StoryMetadata parsing (synthetic + real fixture)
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

  const fixturePath = path.join(__dirname, 'fixtures', 'checkpoints_demo', 'story.bin');
  if (fs.existsSync(fixturePath)) {
    const fixtureBytes = new Uint8Array(fs.readFileSync(fixturePath));
    const fm = plugin.parseStoryMetadata(fixtureBytes);
    assert.ok(fm && fm.title.length > 0, 'real fixture story.bin should parse');
  }

  // 4. ZIP (.eenk) unpacking with STORE + DEFLATE + comment + junk/unsafe entries
  const mediaBytes = new Uint8Array([0x45, 0x4e, 0x4b, 0x4d, 0, 0, 0, 0, 1, 2, 3, 4]);
  const fontBytes = new TextEncoder().encode('EPDFONT_TEST_DATA_'.repeat(30));
  const zipBytes = buildZip(
    [
      { name: 'panique/core.bin', data: synBin, deflate: false },
      { name: 'panique/core.media', data: mediaBytes, deflate: true },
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
  assert.deepStrictEqual(
    pkg.files.map((f) => f.destFileName),
    ['story.bin', 'story.media', 'MyFont.epdfont']
  );
  assert.deepStrictEqual(pkg.files[0].data, synBin);
  assert.deepStrictEqual(pkg.files[1].data, mediaBytes);
  assert.deepStrictEqual(pkg.files[2].data, fontBytes);

  // Reject archive with invalid .bin
  const badZip = buildZip([{ name: 'story.bin', data: new Uint8Array(200), deflate: false }]);
  await assert.rejects(() => plugin.prepareStoryPackage(badZip, 'bad.eenk'), /Invalid eenk story/);

  // 5. Catalog resolution (real catalog.json if present alongside repo)
  const catalogPath = path.join(__dirname, '..', '..', 'eenk', 'docs', 'catalog.json');
  if (fs.existsSync(catalogPath)) {
    const rawCatalog = JSON.parse(fs.readFileSync(catalogPath, 'utf8'));
    const entries = Object.keys(rawCatalog).map((s) => plugin.resolveCatalogEntry(s, rawCatalog[s]));
    const bySlug = Object.fromEntries(entries.map((e) => [e.slug, e]));

    assert.strictEqual(bySlug['psyphon'].installType, 'files');
    assert.strictEqual(
      bySlug['psyphon'].fileUrls[0],
      'https://t0mg.github.io/eenk/assets/stories/psyphon/core.bin'
    );
    assert.strictEqual(bySlug['love'].expectedFolderName, 'love_is_like_sinking_into_a_pinp');
    assert.ok(bySlug['love'].aliasFolders.includes('love'));
    assert.strictEqual(bySlug['panique-a-mandonez'].installType, 'eenk');
    assert.strictEqual(
      bySlug['panique-a-mandonez'].packageUrl,
      'https://blog.smwhr.net/share/mandonez/PaniqueAMandonez.eenk'
    );
    assert.strictEqual(bySlug['panique-a-mandonez'].expectedFolderName, 'panique_mandonez');
    assert.strictEqual(bySlug['lone-wolf'].installType, 'external');
    assert.strictEqual(bySlug['lone-wolf'].actionUrl, 'https://t0mg.github.io/eenk/eenky/');
    assert.ok(!bySlug['lone-wolf'].description.includes('<'), 'HTML must be stripped');
  }

  // 6. CrossPoint HTTP install flow (mkdir name+path, upload ?path=&overwrite=1)
  const calls = [];
  const uploadedFiles = {};
  const mockFetch = async (url, init = {}) => {
    calls.push({ url, method: init.method || 'GET', body: init.body });
    if (url === '/mkdir') {
      const params = new URLSearchParams(init.body);
      assert.ok(params.get('name'), '/mkdir requires name');
      assert.ok(params.get('path'), '/mkdir requires path');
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
      assert.ok(filePart, 'FormData must contain file field');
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
  assert.deepStrictEqual(uploadedFiles['story.bin'], synBin);
  assert.deepStrictEqual(uploadedFiles['story.media'], mediaBytes);

  // 7. Catalog .eenk install with CORS failure -> automatic api.fetchToSd fallback + cleanup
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
      return { ok: true, status: 200, arrayBuffer: async () => stagedBytes.buffer.slice(stagedBytes.byteOffset, stagedBytes.byteOffset + stagedBytes.byteLength) };
    }
    if (url === '/delete') {
      const p = new URLSearchParams(init.body).get('path');
      if (p === '/plugins/eenk/' + plugin.TEMP_DL_FILENAME) tempDeleted = true;
      return { ok: true, status: 200, text: async () => 'Deleted' };
    }
    if (url === '/mkdir') {
      return { ok: true, status: 200, text: async () => 'OK' };
    }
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
  assert.strictEqual(tempDeleted, true, 'Temp staged .eenk must be deleted after unpacking');
  assert.deepStrictEqual(corsUploads, ['story.bin', 'story.media', 'MyFont.epdfont']);

  // 8. Catalog relay fallback when browser fetch fails
  const relayedCatalog = await plugin.fetchCatalog({
    fetchFn: async () => {
      throw new TypeError('offline browser');
    },
    api: {
      relay: async () => ({
        status: 200,
        body: JSON.stringify({
          psyphon: {
            title: 'PSYPHON',
            author: 'Jon Ingold',
            files: ['../assets/stories/psyphon/core.bin'],
          },
        }),
      }),
    },
  });
  assert.strictEqual(relayedCatalog.length, 1);
  assert.strictEqual(relayedCatalog[0].slug, 'psyphon');

  // 9. Non-empty recursive folder deletion (CrossPoint POST /delete requires empty dir before rmdir)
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

  // 10. Validate manifest.json schema
  const manifest = JSON.parse(fs.readFileSync(path.join(__dirname, '..', 'manifest.json'), 'utf8'));
  assert.strictEqual(manifest.title, 'eenk');
  assert.strictEqual(manifest.mount, 'files');
  assert.deepStrictEqual(manifest.requires, ['psram']);
  assert.ok(Array.isArray(manifest.files) && manifest.files.includes('plugin.js') && manifest.files.includes('app.bin'));

  console.log('  PASS (all plugin.js unit & contract tests passed)');
}

run().catch((err) => {
  console.error('FAIL:', err);
  process.exit(1);
});
