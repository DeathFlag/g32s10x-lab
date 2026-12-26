import fs from 'node:fs';
import assert from 'node:assert/strict';
import vm from 'node:vm';
import { fileURLToPath } from 'node:url';

const local = name => fileURLToPath(new URL(name, import.meta.url));
const read = name => fs.readFileSync(local(name),'utf8');
const bytes = fs.readFileSync(process.argv[2]);
const {instance, module} = await WebAssembly.instantiate(bytes, {});
assert.equal(WebAssembly.Module.imports(module).length,0);
const e=instance.exports;
const step = n=>{while(n--)e.cpr_game_tick();};
const key = k=>e.cpr_game_key(k.charCodeAt(0));
e.cpr_game_init(331);
const pixels = new Uint16Array(e.memory.buffer,e.paint(),854*480);
assert(new Set(pixels).size>100);
const start = pixels.slice();
assert.equal(e.state(16),854);
assert.equal(e.state(17),480);
key('b');assert.equal(e.state(13),0);
e.cpr_game_touch(0,300,150);
assert(e.state(3)<70 && e.state(15)===12);
e.cpr_game_touch(1,548,230);
assert(e.state(3)>300);
step(19);e.cpr_game_touch(2,0,0);
assert(e.sounds()&1);
key('b');assert.equal(e.state(13),1);
key('f');step(2);assert.equal(e.state(0),23);
key('f');assert.equal(e.state(14),0);
key('a');assert.equal(e.state(5),1);
key('s');key('w');
assert(e.state(7)>0 && e.state(6)>0);
for(const tab of '12453'){key(tab);step(11);assert.equal(e.state(2),Number(tab));e.paint();}
for(let i=1;i<=4;i++){key('m');step(60);assert.equal(e.state(1),i%4);}
assert.notDeepEqual(pixels,start);
const n=e.encode();
assert.equal(n,4064);
const buf=new Uint8Array(e.memory.buffer,e.data_ptr(),n);
const snap=buf.slice();
const tick=e.state(0);
step(15);
assert(e.decode(n));assert.equal(e.state(0),tick);
assert.equal(e.encode(),n);assert.deepEqual(buf,snap);
buf[100]^=1;assert.equal(e.decode(n),0);assert.equal(e.state(0),0);
const html=read('index.html').replace('/* CSS */',()=>read('style.css'))
  .replace('BASE64',()=>bytes.toString('base64')).replace('/* JS */',()=>read('app.js'));
assert(!/<(?:script|link)[^>]+(?:src|href)=/i.test(html));
assert.deepEqual(Buffer.from(html.match(/const embedded = "([^"]+)"/)[1],'base64'),bytes);
// Execute both embedded scripts with the real WASM and a deterministic
// WebAudio scheduler double. No browser, network or speaker is required.
const events = {}, voices = [], errors = [];
let live, savedKey, raf, status = {}, elapsed = 0, frames = 0, forced = 0, real = 0;
const canvas = {
  getContext: () => ({
    createImageData(w,h) { assert.equal(w,854); assert.equal(h,480); return {data:new Uint8ClampedArray(w*h*4)}; },
    putImageData(image) { assert.equal(image.data[3],255); frames++; }
  }),
  getBoundingClientRect() {return {left:100,top:20,width:427,height:240};},
  setPointerCapture(id) {assert.equal(id,7);},
  addEventListener() {}
};
function param() {
  const p = {values:[]};
  for (const op of ['setValueAtTime','linearRampToValueAtTime','exponentialRampToValueAtTime']) {
    p[op] = (v,t) => {
      assert(Number.isFinite(v) && v>0 && t>=elapsed);
      p.values.push(v);
    };
  }
  return p;
}
class AudioContext {
  state = 'running';
  destination = {};
  get currentTime() { return elapsed; }
  createGain() { return {gain:param(),connect(v){return v;},disconnect(){}}; }
  createOscillator() {
    return {frequency:param(),connect(v){return v;},disconnect(){},
      start(t) { this.at=t; voices.push(this); },
      stop(t) { assert(t>this.at && t-this.at<1); this.end=t; }};
  }
}
const sandbox = vm.createContext({
  console: {error(err){errors.push(err);}}, atob,btoa,performance:{now:()=>0},
  window:{AudioContext},AudioContext,
  document:{querySelector:s=>s==='canvas'?canvas:status},
  localStorage:{getItem:()=>null,setItem(k){savedKey=k;}}, setInterval(){},
  addEventListener:(event,handler)=>{events[event]=handler;},
  requestAnimationFrame:cb=>{raf=cb;},
  WebAssembly: {async instantiate(raw){
    const {instance} = await WebAssembly.instantiate(raw);
    const api=live=instance.exports;
    return {instance:{exports:{...api,sounds(){
      real=api.sounds();
      return forced || real;
    }}}};
  }}
});
for (const match of html.matchAll(/<script>([\s\S]*?)<\/script>/g))
  await vm.runInContext(match[1], sandbox);
assert.deepEqual(errors,[]);
events.keydown({key:' ',preventDefault(){}});
function play(mask) {
  forced=mask;
  elapsed+=.017;
  raf(elapsed*1000);
  const notes=voices.splice(0);
  for(const v of notes) v.onended();
  return notes;
}
assert.equal(play(0).length,3);
assert(real & 1);
const coins = [0,1,2,3].map(k=>play(2 | (256<<k) | 4096)[0].frequency.values[0]);
assert.equal(new Set(coins).size,4);
assert(new Set(play(2 | 256 | (6<<12)).map(v=>v.at)).size>=6);
for (const [mask,min] of [[32,1],[64,2],[128,3],[16,12]])
  assert(play(mask).length>=min);
const clang=play(65536);assert.equal(clang.length,3);
const jp=[0,1,2].map(tier=>play(131072<<tier)[0].frequency.values[0]);
assert.equal(new Set(jp).size,3);
assert.equal(frames,14);
assert.match(html,/<canvas width="854" height="480"/);

const press = key => events.keydown({key,preventDefault(){}});
press('B'); assert.equal(live.state(13),0);
const ptr = x=>({clientX:100+x/2,clientY:100,button:0,pointerId:7});
canvas.onpointerdown(ptr(300));
assert(live.state(3)<70);
canvas.onpointermove(ptr(556));
assert(live.state(3)>300);
canvas.onpointerup(ptr(556));
press('A'); assert.equal(live.state(5),1);
press('F'); assert.equal(live.state(14),1);
for(const tab of '12345'){press(tab);assert.equal(live.state(2),Number(tab));}
press('M');assert.equal(live.state(1),1);
press('M');press('M');assert.equal(live.state(1),3);
press('V');assert.equal(live.state(18),1);
for(let i=0;i<24;i++){live.cpr_game_tick();live.paint();}
assert.equal(live.state(19),24);
canvas.onpointerdown({...ptr(790),clientY:44});
assert.equal(live.state(18),0);
events.blur();
assert.equal(savedKey,'cpr.starfall.v3');
console.log('HTML PASS: inline startup and frames, WebAudio schedules for drop, values, streak, reels, wheel, crit, Clang, JP1/2/3 and ALL');
fs.writeFileSync(local('play.html'),html);
console.log('WASM PASS: 0 imports, input, modes, RGB565, save '+n+' bytes');
console.log('wasm '+bytes.length+' bytes, play.html '+Buffer.byteLength(html)+' bytes');
