(async function () {
  const status = document.querySelector('#status');
  const canvas = document.querySelector('canvas');
  const ctx = canvas.getContext('2d', {alpha:false});
  const bytes = Uint8Array.from(atob(embedded), c => c.charCodeAt(0));
  const {instance} = await WebAssembly.instantiate(bytes);
  const e = instance.exports;
  const save = new Uint8Array(e.memory.buffer, e.data_ptr(), 4096);
  const key = 'cpr.starfall.v1';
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

  const frame = new Uint16Array(e.memory.buffer, e.paint(),480*854);
  const image = ctx.createImageData(480,854);
  const output = new Uint32Array(image.data.buffer);
  const lut = new Uint32Array(65536);
  for(let i=0;i<lut.length;i++) {
    const r=i>>11,g=(i>>5)&63,b=i&31;
    lut[i]=0xff000000|((b<<3|b>>2)<<16)|((g<<2|g>>4)<<8)|(r<<3|r>>2);
  }
  let audio;
  function unlock(){
    if(!window.AudioContext) return;
    audio ??= new AudioContext();
    if(audio.state==='suspended')audio.resume();
  }
  // Short synthesized cabinet effects. No audio assets or backing track.
  function ping(freq,seconds,type){
    if(!audio || audio.state!=='running')return;
    const osc=audio.createOscillator(),gain=audio.createGain(),t=audio.currentTime;
    osc.type=type;
    osc.frequency.setValueAtTime(freq,t);
    osc.frequency.exponentialRampToValueAtTime(freq*1.45,t+seconds);
    gain.gain.setValueAtTime(.038,t);
    gain.gain.exponentialRampToValueAtTime(.0001,t+seconds);
    osc.connect(gain).connect(audio.destination);
    osc.start(); osc.stop(t+seconds);
  }
  function sound(mask){
    if(mask&16)ping(330,.65,'sawtooth');
    if(mask&8)ping(950,.35,'triangle');
    if(mask&4)ping(130,.09,'triangle');
    if(mask&2)ping(1290,.15,'sine');
    if(mask&1)ping(700,.075,'sine');
  }
  let pointer=null;
  function input(ev,kind){
    const r=canvas.getBoundingClientRect();
    e.cpr_game_touch(kind,(ev.clientX-r.left)*480/r.width,(ev.clientY-r.top)*854/r.height);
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
    if(ev.metaKey||ev.ctrlKey||ev.altKey||k.length!==1||!' asw12345mpx'.includes(k))return;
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
