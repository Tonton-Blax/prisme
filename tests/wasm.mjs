import {startEmu} from '../.upstream/fm1-base/tests/emu_harness.mjs';
import assert from 'node:assert/strict';
const rate = Number(process.argv[2]);
const emu = await startEmu('prisme/build/emu',{sampleRate:rate});
emu.run(600);
emu.send({type:'enc',role:2,n:3}); // SINE
emu.run(100);
emu.send({type:'keys',mask:1<<16}); // F3 + 16 = A4
assert(emu.run(100) > 0.01);
const data=emu.record(1000);
let crossings=0;
for(let i=1;i<data.length;i++) if(data[i-1]<0 && data[i]>=0) crossings++;
const hz=crossings*rate/data.length;
assert(Math.abs(hz-440)<1);
emu.send({type:'keys',mask:0});
emu.run(750);
assert(emu.run(100)<0.0001);
console.log(rate, 'Hz audio worklet, measured A4', hz.toFixed(2), 'Hz, release OK');
