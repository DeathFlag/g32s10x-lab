import fs from 'node:fs';
import assert from 'node:assert/strict';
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
const pixels = new Uint16Array(e.memory.buffer,e.paint(),480*854);
assert(new Set(pixels).size>100);
const start = pixels.slice();
e.cpr_game_touch(0,50,323);
assert(e.state(3)<70);
e.cpr_game_touch(1,435,345);
assert(e.state(3)>300);
step(19);e.cpr_game_touch(2,0,0);
assert(e.sounds()&1);
key('a');assert.equal(e.state(2),3);
e.cpr_game_touch(0,60,470);key('a');assert.equal(e.state(5),1);
key('s');key('w');
assert(e.state(7)>0 && e.state(6)>0);
for(const tab of '12453'){key(tab);step(11);assert.equal(e.state(2),Number(tab));e.paint();}
for(let i=1;i<=4;i++){key('m');step(60);assert.equal(e.state(1),i%4);}
assert.notDeepEqual(pixels,start);
const n=e.encode();
assert(n>0 && n<4096);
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
new Function(read('app.js'));
fs.writeFileSync(local('play.html'),html);
console.log('WASM PASS: 0 imports, input, modes, RGB565, save '+n+' bytes');
console.log('wasm '+bytes.length+' bytes, play.html '+Buffer.byteLength(html)+' bytes');
