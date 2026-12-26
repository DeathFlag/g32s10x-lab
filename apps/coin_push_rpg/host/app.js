(async function () {
  const status = document.querySelector('#status');
  const canvas = document.querySelector('canvas');
  const ctx = canvas.getContext('2d', {alpha:false});
  const bytes = Uint8Array.from(atob(embedded), c => c.charCodeAt(0));
  const {instance} = await WebAssembly.instantiate(bytes);
  const e = instance.exports;
  const save = new Uint8Array(e.memory.buffer, e.data_ptr(), 4096);
  const key = 'cpr.starfall.v3';
  e.cpr_game_init(Date.now() >>> 0);
  function persist() {
    try {
      const n = e.encode();
      if (!n) throw Error('encode');
      localStorage.setItem(key, btoa(String.fromCharCode(...save.subarray(0,n))));
      status.textContent = '进度已保存到本机';
    } catch {
      status.textContent = '存档不可用，本次进度仅在内存中';
    }
  }
  try {
    const data = localStorage.getItem(key);
    status.textContent = '新远征';
    if (data) {
      const raw = atob(data);
      save.set(Uint8Array.from(raw, c => c.charCodeAt(0)));
      status.textContent = e.decode(raw.length) ? '已读取本机进度' : '存档损坏，已恢复初始状态';
    }
  } catch {status.textContent = '未能读取存档';}
  addEventListener('pagehide', persist);
  setInterval(persist, 5000);

  const frame = new Uint16Array(e.memory.buffer, e.paint(),854*480);
  const image = ctx.createImageData(854,480);
  const output = new Uint32Array(image.data.buffer);
  const lut = new Uint32Array(65536);
  for(let i=0;i<lut.length;i++) {
    const r=i>>11,g=(i>>5)&63,b=i&31;
    lut[i]=0xff000000|((b<<3|b>>2)<<16)|((g<<2|g>>4)<<8)|(r<<3|r>>2);
  }
  let audio, bus, lastWin = -1, run = 0, voices = 0, limit = 36;
  function unlock() {
    if (!window.AudioContext) return;
    if (!audio) {
      audio = new AudioContext();
      bus = audio.createGain();
      bus.gain.value = .65;
      bus.connect(audio.destination);
    }
    if (audio.state === 'suspended') audio.resume();
  }
  // Short, band-limited cabinet transients. A bounded voice count also
  // covers a full stack landing between two requestAnimationFrame calls.
  function tone(hz, end, length, level, wave = 'sine', delay = 0) {
    if (voices >= limit) return;
    const osc = audio.createOscillator(), gain = audio.createGain();
    const t = audio.currentTime + delay;
    osc.type = wave;
    osc.frequency.setValueAtTime(hz, t);
    osc.frequency.exponentialRampToValueAtTime(end, t + length);
    gain.gain.setValueAtTime(.0001, t);
    gain.gain.linearRampToValueAtTime(level, t + .002);
    gain.gain.exponentialRampToValueAtTime(.0001, t + length);
    osc.connect(gain).connect(bus);
    voices++;
    osc.onended = () => { voices--; osc.disconnect(); gain.disconnect(); };
    osc.start(t);
    osc.stop(t + length + .003);
  }
  const pitches = [698, 880, 1175, 1568];
  const sparkle = [1, 1.25, 1.5, 2, 2.5, 3];
  function sound(mask) {
    if (!mask || !audio || audio.state !== 'running') return;
    const now = audio.currentTime;
    if (mask & 65536) {
      // Inharmonic overtones and a short attack for the pin impact.
      tone(3990, 3790, .064, .06);
      tone(1774, 1761, .24, .10, 'triangle');
      tone(2596, 2582, .155, .06, 'sine', .005);
    }
    for (let i = 0; i < 3; ++i) {
      if (!(mask & (131072 << i))) continue;
      const f = [720, 970, 1430][i];
      tone(f, f*2, .15, .09, 'triangle');
      tone(f*2.41, f*2.38, .30, .05, 'sine', .08);
    }
    if (mask & 16) {
      limit = 48;
      tone(186, 45, .48, .19, 'triangle');
      tone(300, 2800, .42, .055, 'sawtooth');
      [523, 659, 784, 1047, 1568].forEach((f,i) => {
        tone(f, f*1.006, .93, .09, 'triangle', .025*i);
        tone(f*2, f*2, .42, .035, 'sine', .13+.025*i);
      });
      limit = 36;
    } else if (mask & 8) {
      tone(820, 1640, .22, .10, 'triangle');
      tone(1640, 1650, .28, .055, 'sine', .08);
    }
    if (mask & 1) {
      tone(2450, 1770, .054, .075);
      tone(1010, 1070, .19, .09, 'triangle', .018);
      tone(3180, 3130, .09, .034, 'sine', .018);
    }
    if (mask & 2) {
      if (now - lastWin > .24) run = 0;
      lastWin = now;
      const count = Math.min(6, Math.max(1, (mask >>> 12) & 15));
      const values = pitches.filter((_,i) => mask & (256 << i));
      for (let i=0; i<count; i++) {
        const f = values[i % values.length] || pitches[0];
        const delay = .031*i;
        tone(f, f*.994, .21, .075, 'sine', delay);
        tone(2.71*f, 2.66*f, .082, .03, 'sine', delay);
        if (run) {
          const a = 660*sparkle[run % sparkle.length];
          tone(a, a*1.01, .16, .056, 'triangle', delay+.012);
        }
        run++;
      }
    }
    if (mask & 128) {
      tone(3600, 125, .108, .066, 'sawtooth');
      tone(240, 48, .16, .14, 'triangle', .023);
      tone(1920, 1560, .19, .043, 'sine', .034);
    } else if (mask & 4) tone(198, 78, .082, .093, 'triangle');
    if (mask & 32) tone(1140, 480, .037, .055, 'square');
    if (mask & 64) {
      tone(1600, 520, .038, .066, 'triangle');
      tone(560, 209, .065, .045, 'square', .008);
    }
  }
  let pointer=null;
  function input(ev,kind){
    const r=canvas.getBoundingClientRect();
    e.cpr_game_touch(kind,(ev.clientX-r.left)*854/r.width,(ev.clientY-r.top)*480/r.height);
  }
  canvas.onpointerdown=ev=>{
    if(pointer!==null || ev.button!==0)return;
    unlock();pointer=ev.pointerId;canvas.setPointerCapture(pointer);input(ev,0);
  };
  canvas.onpointermove=ev=>{if(ev.pointerId===pointer)input(ev,1);};
  canvas.onpointerup=canvas.onpointercancel=canvas.onlostpointercapture=ev=>{
    if(ev.pointerId===pointer){input(ev,2);pointer=null;}
  };
  canvas.addEventListener('wheel',ev=>{
    ev.preventDefault();unlock();e.cpr_game_key(32);
  },{passive:false});
  addEventListener('keydown',ev=>{
    const k=ev.key.toLowerCase();
    if(ev.metaKey||ev.ctrlKey||ev.altKey||k.length!==1||!' abfsw12345mpxv'.includes(k))return;
    ev.preventDefault();
    if(ev.repeat&&k!==' ')return;
    unlock();e.cpr_game_key(k.charCodeAt(0));
  });
  addEventListener('blur',()=>{pointer=null;e.cpr_game_touch(2,0,0);persist();});
  let last=performance.now(),lag=0;
  function draw(now){
    lag+=Math.min(now-last,100);last=now;
    while(lag>=1000/60){e.cpr_game_tick();lag-=1000/60;}
    e.paint();
    for(let i=0;i<frame.length;i++)output[i]=lut[frame[i]];
    ctx.putImageData(image,0,0);
    sound(e.sounds());
    requestAnimationFrame(draw);
  }
  requestAnimationFrame(draw);
})().catch(err=>{document.querySelector('#status').textContent=String(err);console.error(err);});
