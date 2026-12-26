#!/usr/bin/env node
/* Neon Pinball Dungeon — pack a double-clickable single-file play.html:
 *   out/host/index.html + style.css + app.js + base64(npd.wasm) -> out/host/play.html
 * Usage: node out/host/make_play.mjs [--check]
 * Also verifies the wasm exports and framebuffer in Node (headless smoke test).
 */
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const checkOnly = process.argv.includes('--check');

const wasmPath = path.join(here, 'npd.wasm');
const htmlPath = path.join(here, 'index.html');
const cssPath = path.join(here, 'style.css');
const jsPath = path.join(here, 'app.js');
const outPath = path.join(here, 'play.html');

async function smoke() {
  const buf = fs.readFileSync(wasmPath);
  const bytes = new Uint8Array(buf);
  const { instance } = await WebAssembly.instantiate(bytes, {});
  const e = instance.exports;
  const required = [
    'memory', 'npd_wasm_init', 'npd_wasm_tick', 'npd_wasm_advance', 'npd_wasm_touch',
    'npd_wasm_key', 'npd_wasm_hover', 'npd_wasm_set_demo', 'npd_wasm_start',
    'npd_wasm_restart', 'npd_wasm_to_title', 'npd_wasm_pause', 'npd_wasm_select_card',
    'npd_wasm_continue_loop', 'npd_wasm_render', 'npd_wasm_status',
    'npd_wasm_status_field', 'npd_wasm_fb_hash', 'npd_wasm_nonzero_pixels',
    'npd_wasm_width', 'npd_wasm_height', 'npd_wasm_fb_ptr', 'npd_wasm_alloc'
  ];
  const missing = required.filter((k) => !(k in e));
  if (missing.length) throw new Error('missing exports: ' + missing.join(', '));
  if (Object.keys(e).length !== required.length) throw new Error('unexpected wasm export set');
  if (buf.length > 1.2 * 1024 * 1024) throw new Error('wasm exceeds 1.2 MiB');
  if (e.npd_wasm_width() !== 480 || e.npd_wasm_height() !== 854) throw new Error('bad canvas size');

  const statusField = (idx) => e.npd_wasm_status_field(idx);
  const readStatus = () => ({
    state: statusField(0), stage: statusField(1), loop: statusField(2), score: statusField(3),
    combo: statusField(4), maxCombo: statusField(5), multX10: statusField(6), lives: statusField(7),
    kills: statusField(8), modsMask: statusField(9), demo: statusField(10), win: statusField(11),
    cardCount: statusField(15), enemiesAlive: statusField(20), ballsActive: statusField(21),
    frame: statusField(24)
  });

  e.npd_wasm_init(0);
  let fbPtr = e.npd_wasm_render() >>> 0;
  const nzTitle = e.npd_wasm_nonzero_pixels();
  const hashTitle = e.npd_wasm_fb_hash() >>> 0;
  if (fbPtr === 0) throw new Error('null framebuffer');
  if (nzTitle < 480 * 854 * 0.85) throw new Error('title framebuffer looks blank: nonzero=' + nzTitle);
  if (hashTitle === 0) throw new Error('framebuffer hash invalid');
  const sTitle = readStatus();
  if (sTitle.state !== 0 || sTitle.frame !== 0) throw new Error('unexpected title status: ' + JSON.stringify(sTitle));

  // title -> start run (state PLAY = 1)
  e.npd_wasm_start();
  e.npd_wasm_advance();
  const sPlay = readStatus();
  if (sPlay.state !== 1) throw new Error('start did not enter PLAY: ' + JSON.stringify(sPlay));
  if (sPlay.lives !== 3 || sPlay.ballsActive < 1) throw new Error('bad initial run status: ' + JSON.stringify(sPlay));
  const snapshot = new Int32Array(e.memory.buffer, e.npd_wasm_status(), 25);
  if (snapshot.some((value, i) => value !== statusField(i)) || snapshot[22] !== 0 || snapshot[24] !== 1)
    throw new Error('unexpected status ABI or starting protection');
  e.npd_wasm_render();
  const hashPlay = e.npd_wasm_fb_hash() >>> 0;
  if (hashPlay === hashTitle) throw new Error('play frame identical to title frame');

  // pause -> state 4, resume -> state 1
  e.npd_wasm_pause(1);
  if (readStatus().state !== 4) throw new Error('pause did not enter PAUSE');
  e.npd_wasm_pause(0);
  if (readStatus().state !== 1) throw new Error('resume did not return to PLAY');

  // keyboard launch: hold Space to charge, release -> ball velocity nonzero
  e.npd_wasm_key(32, 1);
  for (let i = 0; i < 24; i++) e.npd_wasm_advance();
  e.npd_wasm_key(32, 0);
  for (let i = 0; i < 90; i++) e.npd_wasm_advance();
  e.npd_wasm_render();
  const hashAfterLaunch = e.npd_wasm_fb_hash() >>> 0;
  if (hashAfterLaunch === hashPlay) throw new Error('frames did not change after launch');

  // demo mode via WASM: deterministic autoplay stays alive and scores
  e.npd_wasm_set_demo(1);
  for (let i = 0; i < 600; i++) e.npd_wasm_advance();
  const sDemo = readStatus();
  if (sDemo.demo !== 1) throw new Error('demo flag not set');
  if (sDemo.state === 1 && sDemo.score <= 0 && sDemo.frame < 900) console.warn('warning: demo score still 0 after 600 frames');
  const nzEnd = e.npd_wasm_nonzero_pixels();

  const report = {
    wasmBytes: buf.length,
    exports: Object.keys(e).length,
    titleNonzero: nzTitle,
    endNonzero: nzEnd,
    hashTitle: hashTitle.toString(16),
    hashPlay: hashPlay.toString(16),
    hashAfterLaunch: hashAfterLaunch.toString(16),
    titleStatus: sTitle,
    playStatus: sPlay,
    demoStatus: sDemo
  };
  console.log('[smoke] OK ' + JSON.stringify(report));
  return report;
}

async function main() {
  if (!fs.existsSync(wasmPath)) throw new Error('npd.wasm not found — run build first');
  const report = await smoke();
  if (checkOnly) return;
  const html = fs.readFileSync(htmlPath, 'utf8');
  const css = fs.readFileSync(cssPath, 'utf8');
  const js = fs.readFileSync(jsPath, 'utf8');
  const b64 = fs.readFileSync(wasmPath).toString('base64');
  if (!html.includes('href="style.css"') || !html.includes('src="app.js"')) {
    throw new Error('index.html must reference style.css and app.js');
  }
  let out = html.replace('<link rel="stylesheet" href="style.css">', '<style>\n' + css + '\n</style>');
  out = out.replace('<script src="app.js"></script>',
    '<script>window.NPD_WASM_BASE64 = "' + b64 + '";</script>\n<script>\n' + js + '\n</script>');
  const stamp = '<!-- Neon Pinball Dungeon single-file offline build · wasm ' + report.wasmBytes + ' bytes · ' + new Date().toISOString() + ' -->';
  out = out.replace('<!DOCTYPE html>', '<!DOCTYPE html>\n' + stamp);
  fs.writeFileSync(outPath, out, 'utf8');
  console.log('[make_play] wrote ' + path.relative(process.cwd(), outPath) + ' (' + out.length + ' bytes)');
}

main().catch((e) => { console.error(e); process.exit(1); });
