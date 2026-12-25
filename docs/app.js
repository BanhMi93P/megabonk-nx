const ROOT = 'switch/megabonk_nx/';
const OBB = 'main.39.com.megabonk.nativeport.splittest.obb';
const OBB_SHA = '5e57197c6ed213095b3dc66fb518b9d1cfd6318d8961baed50a7a187383e445d';
const RELEASE_FILES = {
  'megabonk_nx.nro': {size: 5303137, sha256: '3b56f9d85eafc4a02ebfe88206b8377ae427f88230d9f1d552a200a2cd9d405f'},
  'shaders.dkpack': {size: 16147896, sha256: '27626232edcea063dfd680da569c385a3dc7f3acef18d414164acf33fd6e7fff'},
};
const $ = id => document.getElementById(id);
const encode = new TextEncoder();
const decode = new TextDecoder();
const table = Uint32Array.from({ length: 256 }, (_, n) => {
  for (let k = 0; k < 8; k++) n = n & 1 ? 0xedb88320 ^ (n >>> 1) : n >>> 1;
  return n >>> 0;
});
function crcUpdate(crc, bytes) {
  for (const byte of bytes) crc = table[(crc ^ byte) & 255] ^ (crc >>> 8);
  return crc >>> 0;
}
function view(bytes) { return new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength); }
function record(size, signature) { const a = new Uint8Array(size); view(a).setUint32(0, signature, true); return a; }
function safePath(path) {
  return path && !path.startsWith('/') && !path.includes('\\') && !path.split('/').some(s => !s || s === '.' || s === '..') && !/[:\x00-\x1f]/.test(path);
}

// Read the central directory without loading the complete APK into memory.
async function openZip(file) {
  const tailOffset = Math.max(0, file.size - 65557);
  const tail = new Uint8Array(await file.slice(tailOffset).arrayBuffer());
  const t = view(tail);
  let end = -1;
  for (let i = tail.length - 22; i >= 0; i--) {
    if (t.getUint32(i, true) === 0x06054b50 && i + 22 + t.getUint16(i + 20, true) === tail.length) { end = i; break; }
  }
  if (end < 0) throw Error(`${file.name}: not a supported ZIP archive`);
  const count = t.getUint16(end + 10, true), size = t.getUint32(end + 12, true), offset = t.getUint32(end + 16, true);
  if (t.getUint16(end + 4, true) || t.getUint16(end + 6, true) || t.getUint16(end + 8, true) !== count || count === 0xffff || size === 0xffffffff || offset === 0xffffffff || offset + size > tailOffset + end || size > 64 * 1024 * 1024) throw Error(`${file.name}: split or ZIP64 input is not supported`);
  const bytes = new Uint8Array(await file.slice(offset, offset + size).arrayBuffer()), d = view(bytes), entries = new Map();
  let p = 0;
  for (let i = 0; i < count; i++) {
    if (p + 46 > size || d.getUint32(p, true) !== 0x02014b50) throw Error(`${file.name}: invalid ZIP directory`);
    const flags = d.getUint16(p + 8, true), method = d.getUint16(p + 10, true);
    const compressed = d.getUint32(p + 20, true), length = d.getUint32(p + 24, true);
    const n = d.getUint16(p + 28, true), extra = d.getUint16(p + 30, true), comment = d.getUint16(p + 32, true);
    if (p + 46 + n + extra + comment > size) throw Error(`${file.name}: truncated ZIP directory`);
    const name = decode.decode(bytes.subarray(p + 46, p + 46 + n));
    if (!name.endsWith('/')) {
      if (!safePath(name) || entries.has(name)) throw Error(`${file.name}: unsafe or duplicate ZIP path: ${name}`);
      entries.set(name, { file, name, flags, method, compressed, length, crc: d.getUint32(p + 16, true), offset: d.getUint32(p + 42, true) });
    }
    p += 46 + n + extra + comment;
  }
  if (p !== size) throw Error(`${file.name}: invalid ZIP directory size`);
  return entries;
}

async function entryStream(e) {
  if ((e.flags & 1) || ![0, 8].includes(e.method) || e.compressed === 0xffffffff || e.length === 0xffffffff) throw Error(`Unsupported ZIP entry: ${e.name}`);
  const local = new Uint8Array(await e.file.slice(e.offset, e.offset + 30).arrayBuffer());
  if (local.length !== 30 || view(local).getUint32(0, true) !== 0x04034b50) throw Error(`Invalid ZIP entry: ${e.name}`);
  const h = view(local), start = e.offset + 30 + h.getUint16(26, true) + h.getUint16(28, true);
  if (start + e.compressed > e.file.size) throw Error(`Truncated ZIP entry: ${e.name}`);
  let stream = e.file.slice(start, start + e.compressed).stream();
  if (e.method === 8) stream = stream.pipeThrough(new DecompressionStream('deflate-raw'));
  return stream;
}
function required(entries, name) { const e = entries.get(name); if (!e) throw Error(`Missing ${name}`); return e; }
async function checkRelease(entry, name) {
  const expected = RELEASE_FILES[name];
  if (entry.length !== expected.size) throw Error(`The release ZIP must be the official Megabonk NX v1.0.4 (${name} has the wrong size).`);
  const bytes = await new Response(await entryStream(entry)).arrayBuffer();
  if (bytes.byteLength !== expected.size) throw Error(`Invalid release entry: ${name}`);
  const digest = new Uint8Array(await crypto.subtle.digest('SHA-256', bytes));
  if ([...digest].map(x => x.toString(16).padStart(2, '0')).join('') !== expected.sha256) throw Error(`The release ZIP must be the official Megabonk NX v1.0.4 (${name} SHA-256 mismatch).`);
}

class ZipOutput {
  constructor(file) { this.file = file; this.offset = 0; this.files = []; }
  async write(data) { await this.file.write(data); this.offset += data.length; if (this.offset >= 0xffffffff) throw Error('Package exceeds the ZIP size limit'); }
  async add(path, entry, onChunk) {
    const name = encode.encode(path), start = this.offset, h = record(30, 0x04034b50), v = view(h);
    v.setUint16(4, 20, true); v.setUint16(6, 0x808, true); v.setUint16(26, name.length, true);
    await this.write(h); await this.write(name);
    let crc = 0xffffffff, length = 0;
    const reader = (await entryStream(entry)).getReader();
    try { while (true) { const {value, done} = await reader.read(); if (done) break; length += value.length; if (length > entry.length) throw Error(`Invalid size: ${entry.name}`); crc = crcUpdate(crc, value); if (onChunk) onChunk(value); await this.write(value); } } finally { reader.releaseLock(); }
    crc = (crc ^ 0xffffffff) >>> 0;
    if (length !== entry.length || crc !== entry.crc) throw Error(`Corrupt ZIP entry: ${entry.name}`);
    const desc = record(16, 0x08074b50), d = view(desc); d.setUint32(4, crc, true); d.setUint32(8, length, true); d.setUint32(12, length, true); await this.write(desc);
    this.files.push({name, start, crc, length});
  }
  async finish() {
    const start = this.offset;
    for (const f of this.files) {
      const h = record(46, 0x02014b50), v = view(h);
      v.setUint16(4, 20, true); v.setUint16(6, 20, true); v.setUint16(8, 0x808, true); v.setUint32(16, f.crc, true); v.setUint32(20, f.length, true); v.setUint32(24, f.length, true); v.setUint16(28, f.name.length, true); v.setUint32(42, f.start, true);
      await this.write(h); await this.write(f.name);
    }
    if (this.files.length >= 65535) throw Error('Too many files for ZIP output');
    const end = record(22, 0x06054b50), v = view(end); v.setUint16(8, this.files.length, true); v.setUint16(10, this.files.length, true); v.setUint32(12, this.offset - start, true); v.setUint32(16, start, true); await this.write(end);
  }
}

async function prepare(runtime, data, release) {
  const [fix, dat, rel] = await Promise.all([openZip(runtime), openZip(data), openZip(release)]);
  const files = [];
  for (const lib of ['libunity.so', 'libil2cpp.so']) files.push([ROOT + lib, required(fix, `lib/arm64-v8a/${lib}`)]);
  const lua = fix.get('lib/arm64-v8a/libmegabonk_lua.so'); if (lua) files.push([ROOT + 'libmegabonk_lua.so', lua]);
  required(fix, 'assets/bin/Data/boot.config');
  for (const [name, entry] of fix) if (name.startsWith('assets/') && !['assets/dexopt/', 'assets/openbonk-diagnostic/', 'assets/openbonk-migrations/'].some(x => name.startsWith(x)) && !name.toLowerCase().endsWith('.obb')) files.push([ROOT + name, entry]);
  const obb = required(dat, 'assets/' + OBB); if (obb.length !== 374365435) throw Error('The OBB has the wrong size; select the supported 0.1.37 full APK.');
  files.push([ROOT + 'obb/' + OBB, obb]);
  for (const name of ['megabonk_nx.nro', 'shaders.dkpack']) {
    const matches = [...rel.values()].filter(e => e.name === name || e.name === ROOT + name);
    if (matches.length !== 1 || !matches[0].length) throw Error(`Release ZIP must contain exactly one ${name} at the root or in ${ROOT}`);
    await checkRelease(matches[0], name);
    files.push([ROOT + name, matches[0]]);
  }
  if (new Set(files.map(x => x[0])).size !== files.length) throw Error('Duplicate output paths');
  return {files, obb};
}

$('build').addEventListener('click', async () => {
  const inputs = ['runtime', 'data', 'release'].map(id => $(id).files[0]);
  if (inputs.some(x => !x)) { window.installerI18n.setStatus('missing'); return; }
  if (!window.showSaveFilePicker || !window.DecompressionStream || !crypto.subtle) { window.installerI18n.setStatus('browser'); return; }
  let out;
  try {
    const handle = await window.showSaveFilePicker({suggestedName: 'megabonk-nx-sd.zip', types: [{description:'ZIP archive', accept:{'application/zip':['.zip']}}]});
    $('build').disabled = true; $('progress').value = 0; window.installerI18n.setStatus('checking');
    const {files, obb} = await prepare(...inputs);
    // Web Crypto requires the complete OBB in memory for SHA-256 verification.
    window.installerI18n.setStatus('hashing');
    const chunks = []; let sum = 0, crc = 0xffffffff;
    const reader = (await entryStream(obb)).getReader();
    while (true) { const {value, done} = await reader.read(); if (done) break; sum += value.length; if (sum > obb.length) throw Error('Invalid OBB size'); crc = crcUpdate(crc, value); chunks.push(value); }
    if (sum !== obb.length || ((crc ^ 0xffffffff) >>> 0) !== obb.crc) throw Error('The OBB is corrupt.');
    const digest = new Uint8Array(await crypto.subtle.digest('SHA-256', await new Blob(chunks).arrayBuffer()));
    if ([...digest].map(x => x.toString(16).padStart(2, '0')).join('') !== OBB_SHA) throw Error('OBB SHA-256 mismatch. Select the supported 0.1.37 full APK.');
    chunks.length = 0;
    out = await handle.createWritable(); const zip = new ZipOutput(out);
    const total = files.reduce((n, [,e]) => n + e.length, 0); let completed = 0;
    for (const [path, entry] of files) { window.installerI18n.setStatus('packing', {path}); await zip.add(path, entry, chunk => { completed += chunk.length; $('progress').value = Math.floor(completed / total * 100); }); }
    await zip.finish(); await out.close(); out = null; $('progress').value = 100;
    window.installerI18n.setStatus('done');
  } catch (error) {
    if (out) { try { await out.abort(); } catch (_) {} }
    error.name === 'AbortError' ? window.installerI18n.setStatus('cancelled') : window.installerI18n.setStatus('error', {error: error.message});
  } finally { $('build').disabled = false; }
});
