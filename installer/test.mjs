// Run with Node.js 22+; fixtures contain no game data.
import {readFile, writeFile, mkdtemp, rm} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {execFileSync} from 'node:child_process';
import vm from 'node:vm';
import assert from 'node:assert/strict';

const dir = await mkdtemp(join(tmpdir(), 'megabonk-installer-'));
try {
  execFileSync('python', ['-c', `import zipfile,sys
with zipfile.ZipFile(sys.argv[1], 'w') as z:
 z.writestr('assets/plain.txt', b'plain data', compress_type=zipfile.ZIP_STORED)
 z.writestr('assets/deflated.txt', b'deflated data' * 1000, compress_type=zipfile.ZIP_DEFLATED)
with zipfile.ZipFile(sys.argv[2], 'w') as z: z.writestr('../escape', b'bad')
`, join(dir, 'input.zip'), join(dir, 'unsafe.zip')]);
  const elements = new Proxy({}, {get: (o, k) => o[k] ??= {addEventListener() {}}});
  const context = vm.createContext({Uint8Array, Uint32Array, DataView, TextEncoder, TextDecoder, Blob, DecompressionStream, document: {getElementById: id => elements[id]}, console});
  const code = await readFile(new URL('./app.js', import.meta.url), 'utf8');
  vm.runInContext(code + '\nglobalThis.testAPI = {openZip, ZipOutput};', context);
  const {openZip, ZipOutput} = context.testAPI;
  const input = new Blob([await readFile(join(dir, 'input.zip'))]); input.name = 'input.zip';
  const entries = await openZip(input); assert.equal(entries.size, 2);
  const chunks = [];
  const zip = new ZipOutput({async write(b) {chunks.push(Uint8Array.from(b));}});
  for (const [name, entry] of entries) await zip.add('switch/megabonk_nx/' + name, entry);
  await zip.finish(); await writeFile(join(dir, 'output.zip'), Buffer.concat(chunks));
  execFileSync('python', ['-c', `import zipfile,sys
with zipfile.ZipFile(sys.argv[1]) as z:
 assert z.testzip() is None
 assert z.read('switch/megabonk_nx/assets/plain.txt') == b'plain data'
 assert z.read('switch/megabonk_nx/assets/deflated.txt') == b'deflated data' * 1000
`, join(dir, 'output.zip')]);
  const unsafe = new Blob([await readFile(join(dir, 'unsafe.zip'))]); unsafe.name = 'unsafe.zip';
  await assert.rejects(() => openZip(unsafe), /unsafe or duplicate/);
  const bad = {...entries.get('assets/plain.txt'), crc: 0};
  await assert.rejects(() => new ZipOutput({async write() {}}).add('bad', bad), /Corrupt ZIP entry/);
  console.log('Installer ZIP tests passed');
} finally { await rm(dir, {recursive: true, force: true}); }
