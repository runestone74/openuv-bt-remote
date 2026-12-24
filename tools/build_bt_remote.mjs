// Build the OpenUV BT Remote app with the site WebAssembly toolchain.
// Usage: node tools/build_bt_remote.mjs
import { readdirSync, readFileSync, statSync, writeFileSync, mkdirSync } from 'node:fs';
import { gunzipSync } from 'node:zlib';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = join(dirname(fileURLToPath(import.meta.url)), '..');
const fork = process.env.OPENUV_FORK || '/tmp/src/openuv-fork';
const toolchain = process.env.OPENUV_TOOLCHAIN || '/tmp/openuv-site/toolchain';
const appDir = join(root, 'openuv/bt_remote');

const { baseFS, compile, link } = await import(join(fork, 'web/lib/buildcore.js'));
const { buildUser, HEADER } = await import(join(fork, 'web/lib/userapp.js'));
const { joinFiles } = await import(join(fork, 'web/lib/appfiles.js'));
const { SDK_LIBS, BUILTINS } = await import(join(fork, 'web/lib/plan.js'));
const { layoutOf } = await import(join(fork, 'web/lib/patch.js'));

const files = {};
const walk = d => {
  for (const n of readdirSync(d)) {
    const p = `${d}/${n}`;
    if (statSync(p).isDirectory()) walk(p);
    else if (/\.(c|h|S|s|ld|inc|mk)$/.test(n)) files[p.slice(fork.length + 1)] = readFileSync(p, 'utf8').replace(/\r/g, '');
  }
};
walk(join(fork, 'src'));
for (const n of readdirSync(fork)) {
  if (n === 'Makefile' || n.endsWith('.mk')) files[n] = readFileSync(join(fork, n), 'utf8').replace(/\r/g, '');
}
if (!files[HEADER]) throw new Error('OpenUV sources have no app/userapp.h');

const manifest = JSON.parse(readFileSync(join(appDir, 'manifest.json'), 'utf8'));
const code = joinFiles(manifest.sources.map(name => ({
  name,
  text: readFileSync(join(appDir, name), 'utf8').replace(/\r/g, ''),
})));

const module = await WebAssembly.compile(gunzipSync(readFileSync(join(toolchain, 'llvm.wasm.gz'))));
const inc = JSON.parse(readFileSync(join(toolchain, 'clang-include.json'), 'utf8'));
const libs = {};
for (const k of SDK_LIBS) libs[k] = new Uint8Array(0);
libs[BUILTINS] = new Uint8Array(readFileSync(join(toolchain, 'libclang_rt.builtins.a')));

const { sourcesOf } = await import(join(fork, 'web/lib/appfiles.js'));
const fs = baseFS({ ...files, ...libs, ...sourcesOf(code) }, inc);
const log = [];
const layout = layoutOf(+(/#define MAP_LAYOUT\s+(\d+)u/.exec(files['src/module/map.h'] || '')?.[1]));
const shelf = { run: layout.run, len: 0x4000, free: 255, of: 255, max: 32, big: layout.big, blen: 0xC000 };
let built;
try {
  built = await buildUser({
    files,
    code,
    have: { mods: [], ext: [], all: [], shelf },
    log: l => log.push(l),
    compile: async job => compile(module, fs, job),
    link: async (plan, objs) => link(module, fs, plan, objs),
  });
} catch (err) {
  if (log.length) console.error(log.join('\n'));
  throw err;
}

mkdirSync(join(root, 'build'), { recursive: true });
const out = join(root, 'build/bt_remote.bin');
writeFileSync(out, built.data);
console.log(`BT Remote: ${built.name}, ${built.size} bytes, id ${built.id}`);
console.log(out);
if (log.length) console.log(log.join('\n'));

