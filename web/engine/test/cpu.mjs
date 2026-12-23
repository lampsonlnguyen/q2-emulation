// Random MIPS programs, run by the interpreter, by freshly and by lazily compiled code, and by QEMU: all four
// must leave the same registers and memory. Usage: node cpu.mjs FROM TO  (needs clang, ld.lld, python3 and
// qemu-mipsel; Q2_QEMU names another one). NaN bits are not compared: the architectures differ in them.
import fs from 'fs';import os from 'os';import path from 'path';import {execFileSync} from 'child_process';
const here=import.meta.dirname,tmp=fs.mkdtempSync(path.join(os.tmpdir(),'q2cpu-')),QEMU=process.env.Q2_QEMU||'qemu-mipsel-static',T=f=>path.join(tmp,f);
execFileSync(path.join(here,'../build.sh'),[T('ct.wasm')],{env:{...process.env,Q2_SRC:'util.c cpu.c jit.c test/cputest.c'},stdio:['ignore','ignore','inherit']});
const bytes=fs.readFileSync(T('ct.wasm'));let mem,tab,inst;
const env={js_log:(p,n)=>console.log(Buffer.from(mem.buffer,p,n).toString()),js_now:()=>performance.now(),js_wall:()=>Date.now(),js_random(){},js_audio(){},js_event(){},
 js_slots:n=>tab.grow(n),js_jit:(p,n)=>{const c=new Uint8Array(mem.buffer,p,n).slice();try{new WebAssembly.Instance(new WebAssembly.Module(c),{e:{m:mem,t:tab}});return 0;}catch(e){fs.writeFileSync(T('bad.wasm'),c);console.log('JIT module',e.message);process.exit(2);}}};
inst=new WebAssembly.Instance(new WebAssembly.Module(bytes),{env}).exports;mem=inst.memory;tab=inst.__indirect_function_table;
const base=inst.ct_init();const f32=(a)=>new Float32Array(new Uint32Array([a]).buffer)[0];
let bad=0;const [from,to]=[process.argv[2]||0,process.argv[3]||60].map(Number);
for(let s=from;s<to;s++){
 fs.writeFileSync(T('t.s'),execFileSync('python3',[path.join(here,'random-program.py'),String(s)]));
 execFileSync('clang',['--target=mipsel-linux-gnu','-march=mips32r2','-mabi=32','-mfp64','-mnan=2008','-mabs=2008','-fno-pic','-mno-abicalls','-w','-c',T('t.s'),'-o',T('t.o')]);
 execFileSync('ld.lld',['-m','elf32ltsmip','-Ttext=0x400000','-Tdata=0x800000',T('t.o'),'-o',T('t.elf')]);
 const ref=execFileSync(QEMU,[T('t.elf')],{maxBuffer:1e8});
 const elf=fs.readFileSync(T('t.elf'));const ph=elf.readUInt32LE(28),np=elf.readUInt16LE(44);let text;
 for(let i=0;i<np;i++){const o=ph+32*i;if(elf.readUInt32LE(o)===1&&elf.readUInt32LE(o+8)<=0x400000&&elf.readUInt32LE(o+24)&1){text=elf.subarray(elf.readUInt32LE(o+4)+0x400000-elf.readUInt32LE(o+8),elf.readUInt32LE(o+4)+elf.readUInt32LE(o+16));}}
 for(const jit of [0,3,24]){
  const u8=new Uint8Array(mem.buffer);u8.fill(0,base+0x400000,base+0x900000);u8.set(text,base+0x400000);
  const t=inst.ct_run(text.length,jit,1e6);const out=new DataView(mem.buffer,base+0x800000,8192),r=new DataView(ref.buffer,ref.byteOffset,8192);
  let d=[];for(let o=0;o<8192;o+=4){let a=out.getUint32(o,true),b=r.getUint32(o,true);if(a===b)continue;
   if((o>=0x1900&&o<0x1940)&&isNaN(f32(a))&&isNaN(f32(b)))continue;
   if(o>=0x1a00&&o<0x1b00){const q=o&~7;if(isNaN(out.getFloat64(q,true))&&isNaN(r.getFloat64(q,true)))continue;}
   if(o>=2048&&o<4200){const q=o&~7;if((isNaN(f32(a))&&isNaN(f32(b)))||(isNaN(out.getFloat64(q,true))&&isNaN(r.getFloat64(q,true))))continue;}
   if(o===0x1c08)if((a^b)&0xfe800000);else continue;
   d.push(o.toString(16)+':'+a.toString(16)+'!='+b.toString(16));}
  if(t!==1||d.length){bad++;console.log('seed',s,'jit',jit,'trap',t,d.slice(0,8).join(' '));}
 }}
console.log('done',to-from,'bad',bad,'regions',inst.ct_stat());
fs.rmSync(tmp,{recursive:true});process.exit(bad?1:0);
