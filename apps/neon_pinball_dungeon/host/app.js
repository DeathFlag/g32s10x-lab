/* Neon Pinball Dungeon — WASM host glue.
 * Multi-touch pointer input, mouse, keyboard, RGB565 -> RGBA canvas blit.
 * Works both as standalone index.html (fetches npd.wasm) and as the inlined
 * single-file play.html (base64 wasm injected as window.NPD_WASM_BASE64).
 */
(function () {
  'use strict';

  var W = 480, H = 854;
  var canvas = document.getElementById('screen');
  var ctx = canvas.getContext('2d', { alpha: false });
  var loadingEl = document.getElementById('loading');
  var img = ctx.createImageData(W, H);
  var pixels32 = new Uint32Array(img.data.buffer);

  // RGB565 expansion tables.
  var R5 = new Uint8Array(32), G6 = new Uint8Array(64), B5 = new Uint8Array(32);
  for (var i = 0; i < 32; i++) { R5[i] = (i * 255 / 31 + 0.5) | 0; B5[i] = R5[i]; }
  for (i = 0; i < 64; i++) G6[i] = (i * 255 / 63 + 0.5) | 0;

  var api = null;         // wasm exports
  var memory = null;      // WebAssembly.Memory
  var fbPtr = 0;
  var statusPtr = 0;
  var lastBuffer = null;
  var u16 = null;
  var statusI32 = null;
  var rafId = 0;
  var bootTime = 0;
  var lastTimeMs = 0;
  var running = false;
  var pointerMap = new Map(); // pointerId -> slot 0..3
  var usedSlots = new Set();

  function b64ToBytes(b64) {
    var bin = atob(b64);
    var len = bin.length;
    var out = new Uint8Array(len);
    for (var k = 0; k < len; k++) out[k] = bin.charCodeAt(k);
    return out;
  }

  function loadWasmBytes() {
    if (window.NPD_WASM_BASE64) {
      return Promise.resolve(b64ToBytes(window.NPD_WASM_BASE64));
    }
    return fetch('npd.wasm').then(function (r) {
      if (!r.ok) throw new Error('npd.wasm HTTP ' + r.status);
      return r.arrayBuffer();
    }).then(function (ab) { return new Uint8Array(ab); });
  }

  function syncViews() {
    if (memory.buffer !== lastBuffer) {
      lastBuffer = memory.buffer;
      u16 = new Uint16Array(lastBuffer);
      statusI32 = new Int32Array(lastBuffer);
    }
  }

  function blit() {
    syncViews();
    var p = fbPtr >>> 1;
    var out = pixels32;
    var n = W * H;
    for (var k = 0; k < n; k++) {
      var c = u16[p + k];
      var r = R5[(c >>> 11) & 31];
      var g = G6[(c >>> 5) & 63];
      var b = B5[c & 31];
      out[k] = (0xff000000 | (b << 16) | (g << 8) | r) >>> 0;
    }
    ctx.putImageData(img, 0, 0);
  }

  function readStatus() {
    if (!statusI32 || !statusPtr) return null;
    var base = statusPtr >>> 2;
    // npd_status_t field order (all int32):
    // state, stage, loop, score, combo, max_combo, mult_x10, lives, kills,
    // mods_mask, demo, win, cards[3], card_count, shield_charges, cannon_charge,
    // boss_core_hp, boss_core_max, enemies_alive, balls_active, auto_shield,
    // stage_progress, frame
    return {
      state: statusI32[base + 0], stage: statusI32[base + 1], loop: statusI32[base + 2],
      score: statusI32[base + 3], combo: statusI32[base + 4], maxCombo: statusI32[base + 5],
      multX10: statusI32[base + 6], lives: statusI32[base + 7], kills: statusI32[base + 8],
      modsMask: statusI32[base + 9], demo: statusI32[base + 10], win: statusI32[base + 11],
      cards: [statusI32[base + 12], statusI32[base + 13], statusI32[base + 14]],
      cardCount: statusI32[base + 15], shieldCharges: statusI32[base + 16],
      cannonCharge: statusI32[base + 17], bossCoreHp: statusI32[base + 18],
      bossCoreMax: statusI32[base + 19], enemiesAlive: statusI32[base + 20],
      ballsActive: statusI32[base + 21], autoShield: statusI32[base + 22],
      stageProgress: statusI32[base + 23], frame: statusI32[base + 24]
    };
  }

  function frame(nowMs) {
    if (!running) return;
    if (nowMs < lastTimeMs) nowMs = lastTimeMs;
    lastTimeMs = nowMs;
    var elapsed = nowMs - bootTime;
    api.npd_wasm_tick(elapsed >>> 0);
    fbPtr = api.npd_wasm_render() >>> 0;
    blit();
    rafId = requestAnimationFrame(frame);
  }

  function startLoop() {
    if (running) return;
    running = true;
    bootTime = performance.now();
    lastTimeMs = bootTime;
    rafId = requestAnimationFrame(frame);
  }

  // ---- canvas coordinate mapping --------------------------------------
  function toGameXY(ev) {
    var rect = canvas.getBoundingClientRect();
    var x = (ev.clientX - rect.left) / rect.width * W;
    var y = (ev.clientY - rect.top) / rect.height * H;
    x = Math.max(0, Math.min(W - 1, Math.floor(x)));
    y = Math.max(0, Math.min(H - 1, Math.floor(y)));
    return { x: x, y: y };
  }

  function allocSlot(pointerId) {
    if (pointerMap.has(pointerId)) return pointerMap.get(pointerId);
    var slot = -1;
    for (var s = 0; s < 4; s++) if (!usedSlots.has(s)) { slot = s; break; }
    if (slot < 0) slot = pointerId % 4;
    usedSlots.add(slot);
    pointerMap.set(pointerId, slot);
    return slot;
  }

  function bindPointerEvents() {
    canvas.addEventListener('pointerdown', function (ev) {
      ev.preventDefault();
      try { canvas.setPointerCapture(ev.pointerId); } catch (e) {}
      var p = toGameXY(ev);
      var slot = allocSlot(ev.pointerId);
      api.npd_wasm_touch(slot, p.x, p.y, 1);
    }, { passive: false });

    canvas.addEventListener('pointermove', function (ev) {
      var p = toGameXY(ev);
      if (pointerMap.has(ev.pointerId)) {
        ev.preventDefault();
        var slot = pointerMap.get(ev.pointerId);
        api.npd_wasm_touch(slot, p.x, p.y, 1);
      } else if (ev.pointerType === 'mouse') {
        api.npd_wasm_hover(p.x, p.y);
      }
    }, { passive: false });

    function up(ev) {
      if (pointerMap.has(ev.pointerId)) {
        var slot = pointerMap.get(ev.pointerId);
        var p = toGameXY(ev);
        api.npd_wasm_touch(slot, p.x, p.y, 0);
        usedSlots.delete(slot);
        pointerMap.delete(ev.pointerId);
      }
    }
    canvas.addEventListener('pointerup', up);
    canvas.addEventListener('pointercancel', up);
    canvas.addEventListener('lostpointercapture', up);
    canvas.addEventListener('contextmenu', function (ev) { ev.preventDefault(); });
    window.addEventListener('blur', function () {
      pointerMap.forEach(function (slot) { api.npd_wasm_touch(slot, 0, 0, 0); });
      pointerMap.clear(); usedSlots.clear();
      [65, 68, 37, 39, 32].forEach(function (k) { api.npd_wasm_key(k, 0); });
    });
  }

  // ---- keyboard --------------------------------------------------------
  var KEYMAP = {
    'a': 65, 'A': 65, 'ArrowLeft': 0x25,
    'd': 68, 'D': 68, 'ArrowRight': 0x27,
    ' ': 32, 'Spacebar': 32,
    'p': 80, 'P': 80, 'Escape': 27,
    'r': 82, 'R': 82,
    'm': 77, 'M': 77,
    '1': 49, '2': 50, '3': 51,
    'Enter': 13
  };

  function keyCodeFor(ev) {
    if (KEYMAP[ev.key] !== undefined) return KEYMAP[ev.key];
    if (ev.code === 'ArrowLeft') return 0x25;
    if (ev.code === 'ArrowRight') return 0x27;
    if (ev.code === 'Space') return 32;
    if (ev.key && ev.key.length === 1) return ev.key.toUpperCase().charCodeAt(0);
    return -1;
  }

  function bindKeyboard() {
    window.addEventListener('keydown', function (ev) {
      var code = keyCodeFor(ev);
      if (code < 0) return;
      if (['ArrowLeft', 'ArrowRight', ' ', 'Spacebar'].indexOf(ev.key) >= 0) ev.preventDefault();
      if (ev.repeat) return;
      api.npd_wasm_key(code, 1);
    });
    window.addEventListener('keyup', function (ev) {
      var code = keyCodeFor(ev);
      if (code < 0) return;
      api.npd_wasm_key(code, 0);
    });
  }

  // ---- public debug / host surface ------------------------------------
  window.NPD = {
    ready: false,
    status: function () { return api ? readStatus() : null; },
    advance: function (n) { for (var k = 0; k < (n || 1); k++) api.npd_wasm_advance(); },
    start: function () { api.npd_wasm_start(); },
    restart: function () { api.npd_wasm_restart(); },
    toTitle: function () { api.npd_wasm_to_title(); },
    setDemo: function (on) { api.npd_wasm_set_demo(on ? 1 : 0); },
    pause: function (on) { api.npd_wasm_pause(on ? 1 : 0); },
    selectCard: function (i) { api.npd_wasm_select_card(i); },
    touch: function (id, x, y, down) { api.npd_wasm_touch(id, x, y, down ? 1 : 0); },
    key: function (k, down) { api.npd_wasm_key(k, down ? 1 : 0); },
    render: function () { fbPtr = api.npd_wasm_render() >>> 0; blit(); return fbPtr; },
    nonzeroPixels: function () { return api.npd_wasm_nonzero_pixels(); },
    fbHash: function () { return api.npd_wasm_fb_hash(); },
    exports: function () { return api; }
  };

  async function boot() {
    try {
      var bytes = await loadWasmBytes();
      var result = await WebAssembly.instantiate(bytes, {});
      api = result.instance.exports;
      memory = api.memory;
      syncViews();
      api.npd_wasm_init(0);
      bootTime = performance.now();
      lastTimeMs = bootTime;
      fbPtr = api.npd_wasm_render() >>> 0;
      statusPtr = api.npd_wasm_status() >>> 0;
      blit();
      if (loadingEl) loadingEl.classList.add('hidden');
      bindPointerEvents();
      bindKeyboard();
      window.NPD.ready = true;
      startLoop();
    } catch (err) {
      console.error(err);
      if (loadingEl) loadingEl.textContent = '启动失败: ' + (err && err.message ? err.message : err);
    }
  }

  document.addEventListener('visibilitychange', function () {
    if (document.hidden) { if (rafId) cancelAnimationFrame(rafId); rafId = 0; running = false; }
    else if (window.NPD.ready) { bootTime = performance.now(); lastTimeMs = bootTime; startLoop(); }
  });

  boot();
})();
