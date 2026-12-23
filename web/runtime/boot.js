import {listReleases,downloadRelease,bundledReleases} from './releases.js?v=5';
import {firmwareBytes,loadFiles,saveFiles,importFiles,loadSettings,saveSettings,loadFirmwareLibrary,saveFirmwareLibrary} from './storage.js?v=5';
import {createAudio} from './audio.js?v=5';
import {log,draw,connectInput,download} from './session.js?v=5';
const VERSION = 5; // of the runtime's files, so that a browser never mixes two
const el = id => document.getElementById(id);
const status = message => { el('status').textContent = message; log('STATUS',message); };
const start = el('start');
const reset = el('reset');
const fileInput = el('firmware');
let sdFiles=[], settingsFiles=[], storageReady=false, storageBusy=false, running=false;
let firmwareLibrary=[], machine=null;
const audio=createAudio(log);
const firmwareList=el('firmware-list');
const remember=id=>{try{if(id)localStorage.setItem('q2-last-firmware',id);}catch{}}; // chosen again at the next visit
const fwStatus=message=>{el('firmware-status').textContent=message;log('FIRMWARE',message);};
function renderFirmware(){const value=firmwareList.value;firmwareList.replaceChildren(new Option('None selected',''));for(const entry of firmwareLibrary)firmwareList.add(new Option(entry.name+' ('+Math.round(entry.blob.size/1048576)+' MiB)',entry.id));if(firmwareLibrary.some(e=>e.id===value))firmwareList.value=value;}
const fwInit=loadFirmwareLibrary().then(files=>{firmwareLibrary=files;renderFirmware();let recent=null;try{recent=localStorage.getItem('q2-last-firmware');}catch{}if(!fileInput.files[0]&&!selectionPending&&!validatedFirmware&&files.some(e=>e.id===recent)){firmwareList.value=recent;return validateSelection(files.find(e=>e.id===recent).blob);}}).catch(e=>fwStatus(e.message));
el('firmware-save').onclick=async()=>{if(running||storageBusy)return;const file=fileInput.files[0];if(!file)return fwStatus('Select a local firmware file first');storageBusy=true;try{await fwInit;extractSquashfs(await firmwareBytes(file));const hash=await crypto.subtle.digest('SHA-256',await file.arrayBuffer());const id=Array.from(new Uint8Array(hash),v=>v.toString(16).padStart(2,'0')).join('');const next=firmwareLibrary.filter(e=>e.id!==id);next.push({id,name:file.name,blob:file});if(next.reduce((n,e)=>n+e.blob.size,0)>512*1048576)throw Error('Saved firmware library exceeds 512 MiB');await saveFirmwareLibrary(next);firmwareLibrary=next;renderFirmware();firmwareList.value=id;fileInput.value='';remember(id);fwStatus('Firmware validated and saved locally');}catch(e){fwStatus(e.message);}finally{storageBusy=false;}};
el('firmware-delete').onclick=async()=>{if(running||storageBusy||!firmwareList.value)return;storageBusy=true;try{const next=firmwareLibrary.filter(e=>e.id!==firmwareList.value);await saveFirmwareLibrary(next);firmwareLibrary=next;renderFirmware();fwStatus('Saved firmware removed');}catch(e){fwStatus(e.message);}finally{storageBusy=false;}};
let selectionToken=0, validatedFirmware=null, selectionPending=false;
async function validateSelection(file){
  const token=++selectionToken;
  validatedFirmware=null;
  if(!file){selectionPending=false;fwStatus('Choose a firmware to start.');start.disabled=true;return;}
  selectionPending=true;
  start.disabled=true;
  fwStatus('Validating '+file.name+'…');
  try{
    const bytes=extractSquashfs(await firmwareBytes(file));
    if(token!==selectionToken)return;
    validatedFirmware={file,bytes};
    fwStatus(file.name+' · Valid firmware image ('+Math.round(bytes.length/1048576)+' MiB). Press Boot.');
  }catch(e){
    if(token!==selectionToken)return;
    fwStatus('Firmware rejected: '+e.message);
  }finally{
    if(token===selectionToken){selectionPending=false;start.disabled=running||!validatedFirmware;}
  }
}
const releaseSelect=el('release-version'), releaseLoad=el('release-load'), releaseRefresh=el('release-refresh');
let releases=[], releaseBusy=false, catalogToken=0;
const releaseStatus=message=>{el('release-status').textContent=message;};
function syncRelease(){const entry=releases.find(r=>r.tag===releaseSelect.value);releaseLoad.disabled=running||releaseBusy||!entry;el('release-download').href=entry?.url||'https://github.com/DiamondBond/q2-pod/releases';}
function renderReleases(result){
  const previous=releaseSelect.value;
  releases=result;releaseSelect.replaceChildren(new Option('Choose firmware version',''));
  for(const [index,entry] of releases.entries())releaseSelect.add(new Option(entry.tag+(index===0?' · Latest stable in list':'')+(entry.prerelease?' · Pre-release':'')+' · '+(entry.size/1048576).toFixed(1)+' MiB',entry.tag));
  releaseSelect.value=releases.some(r=>r.tag===previous)?previous:releases[0]?.tag||'';
  releaseSelect.disabled=running||releaseBusy||!releases.length;syncRelease();
}
async function refreshReleases(){
  const token=++catalogToken;
  releaseRefresh.disabled=true;releaseStatus('Showing available versions; checking GitHub for updates…');
  try{
    const result=await listReleases();
    if(token!==catalogToken)return;
    if(!result.length)throw Error('No firmware releases returned');
    if(!releaseBusy&&!running)renderReleases(result);
    releaseStatus(result.length+' firmware releases available. Select a version and load it.');
  }catch(e){if(token===catalogToken&&!releaseBusy)releaseStatus('Live GitHub list unavailable. Showing bundled release list; you can still select a version.');}
  finally{if(token===catalogToken){releaseRefresh.disabled=running||releaseBusy;releaseSelect.disabled=running||releaseBusy||!releases.length;syncRelease();}}
}
releaseSelect.onchange=syncRelease;releaseRefresh.onclick=refreshReleases;
releaseLoad.onclick=async()=>{
  const entry=releases.find(r=>r.tag===releaseSelect.value);
  if(!entry||running||releaseBusy||storageBusy)return;
  releaseBusy=true;storageBusy=true;selectionPending=true;start.disabled=true;releaseSelect.disabled=true;releaseRefresh.disabled=true;syncRelease();
  for(const id of ['firmware','firmware-list','firmware-save','firmware-delete'])el(id).disabled=true;
  try{
    await fwInit;
    const id=entry.digest||'diamondbond:'+entry.tag+':'+entry.assetId;
    let saved=firmwareLibrary.find(f=>f.id===id);
    if(!saved){
      releaseStatus('Downloading Q2 Pod '+entry.tag+'…');
      const blob=await downloadRelease(entry,releaseStatus);
      extractSquashfs(await firmwareBytes(blob));
      saved={id,name:blob.name,blob};
      const next=firmwareLibrary.filter(f=>f.id!==id);
      while(next.reduce((n,f)=>n+f.blob.size,0)+blob.size>512*1048576){
        const index=next.findIndex(f=>f.id.startsWith('sha256:')||f.id.startsWith('diamondbond:'));
        if(index<0)break;next.splice(index,1);
      }
      if(next.reduce((n,f)=>n+f.blob.size,0)+blob.size<=512*1048576){next.push(saved);try{await saveFirmwareLibrary(next);firmwareLibrary=next;}catch(e){log('FIRMWARE_CACHE',e.message);}}
    }
    if(!firmwareLibrary.some(f=>f.id===id))firmwareLibrary.push(saved);
    fileInput.value='';renderFirmware();firmwareList.value=id;
    await validateSelection(saved.blob);
    releaseStatus(validatedFirmware?'Q2 Pod '+entry.tag+' ready. Press Boot.':'Firmware validation failed.');
  }catch(e){releaseStatus('Unable to load '+entry.tag+': '+e.message+'. Use Download from GitHub, then select the local file.');}
  finally{releaseBusy=false;storageBusy=false;selectionPending=false;start.disabled=running||!validatedFirmware;releaseSelect.disabled=running;releaseRefresh.disabled=running;for(const id of ['firmware','firmware-list','firmware-save','firmware-delete'])el(id).disabled=running;syncRelease();}
};
firmwareList.onchange=()=>{if(running||releaseBusy)return;fileInput.value='';validateSelection(firmwareLibrary.find(e=>e.id===firmwareList.value)?.blob);};
fileInput.onchange=()=>{if(running||releaseBusy)return;firmwareList.value='';validateSelection(fileInput.files[0]);};
renderReleases(bundledReleases);
refreshReleases();
const shellSelect=el('shell');
const finishes=new Set(Array.from(shellSelect.options,o=>o.value));
function applyShell(value){if(!finishes.has(value))value='silver';shellSelect.value=value;el('player').dataset.shell=value;for(const b of document.querySelectorAll('[data-finish]'))b.setAttribute('aria-pressed',String(b.dataset.finish===value));try{localStorage.setItem('q2-shell',value);}catch{}}
let savedShell='silver';try{savedShell=localStorage.getItem('q2-shell')||'silver';}catch{}
applyShell(savedShell);shellSelect.onchange=()=>applyShell(shellSelect.value);
for(const b of document.querySelectorAll('[data-finish]'))b.onclick=()=>applyShell(b.dataset.finish);
const sdStatus=()=>{el('sd-status').textContent=sdFiles.length+' files, '+Math.round(sdFiles.reduce((n,f)=>n+f.bytes.byteLength,0)/1024)+' KiB saved locally';};
const storageInit=Promise.all([loadFiles(),loadSettings()]).then(([files,settings])=>{sdFiles=files;settingsFiles=settings;storageReady=true;sdStatus();}).catch(e=>{log('STORAGE_ERROR',e.message);el('sd-status').textContent=e.message;});
for(const id of ['sd-files','sd-folder'])el(id).onchange=async e=>{
  if(running||storageBusy||!storageReady)return;
  storageBusy=true;
  try{const next=await importFiles(sdFiles,e.target.files);await saveFiles(next);sdFiles=next;sdStatus();log('SD_IMPORT',sdFiles.length+' files');}catch(error){log('STORAGE_ERROR',error.message);el('sd-status').textContent=error.message;}finally{storageBusy=false;e.target.value='';}
};
el('sd-clear').onclick=async()=>{if(running||storageBusy||!storageReady)return;if(!confirm('Delete all saved SD files?'))return;storageBusy=true;try{await saveFiles([]);sdFiles=[];sdStatus();}catch(e){log('STORAGE_ERROR',e.message);}finally{storageBusy=false;}};
// The firmware's own settings and library. Q2 Pod 2.0.7 stops at start when they name a card that is gone.
el('settings-clear').onclick=async()=>{if(running||storageBusy||!storageReady||!confirm('Reset the player to its first start? The card is kept.'))return;storageBusy=true;try{await saveSettings([]);settingsFiles=[];status('Player settings reset.');}catch(e){log('STORAGE_ERROR',e.message);}finally{storageBusy=false;}};
// What the firmware changed goes to this browser's storage: its settings within seconds, the card less often.
let saving=Promise.resolve();
function saveSession(reason,force=false){
  return saving=saving.then(async()=>{
    if(!machine)return true;
    try{
      const {sd,settings}=await machine.ask('save',{force});
      if(settings){await saveSettings(settings);settingsFiles=settings;}
      if(sd){await saveFiles(sd);sdFiles=sd;sdStatus();}
      if(sd||settings)log('SAVE',reason);
      return true;
    }catch(e){log('STORAGE_ERROR',e.message);return false;}
  });
}
el('sd-save').onclick=async()=>{const ok=await saveSession('manual',true);el('sd-status').textContent=ok?'Saved. '+sdFiles.length+' files on the card.':'Saving failed: see the session log.';};
el('sd-export').onclick=async()=>{try{await saveSession('export',true);const {zip}=await import('./zip.js?v=5');download(zip(sdFiles),'q2-sd.zip');}catch(e){log('STORAGE_ERROR',e.message);}};
function extractSquashfs(bytes) {
  const magic = data => data.length >= 4 && data[0] === 0x68 && data[1] === 0x73 && data[2] === 0x71 && data[3] === 0x73;
  if (magic(bytes)) return bytes;
  const decoder = new TextDecoder();
  const field = (off, len) => decoder.decode(bytes.subarray(off, off + len)).split('\0')[0].trim();
  for (let off = 0; off + 512 <= bytes.length;) {
    const name = field(off, 100);
    if (!name) break;
    const prefix = field(off + 345, 155);
    const sizeField = field(off + 124, 12);
    if (!/^[0-7]+$/.test(sizeField)) throw new Error('Unsupported TAR size field');
    const size = parseInt(sizeField, 8);
    const end = off + 512 + size;
    if (!Number.isSafeInteger(end) || end > bytes.length) throw new Error('Truncated TAR archive');
    const full = (prefix ? prefix + '/' : '') + name;
    if (full.replace(/^\.\//, '') === 'recovery-update/rootfs.squashfs' && (bytes[off + 156] === 48 || bytes[off + 156] === 0)) {
      const data = bytes.subarray(off + 512, end);
      if (!magic(data)) throw new Error('Invalid SquashFS magic');
      return data;
    }
    off = off + 512 + Math.ceil(size / 512) * 512;
  }
  throw new Error('No recovery-update/rootfs.squashfs in archive');
}
const controls=['firmware','firmware-list','firmware-save','firmware-delete','sd-files','sd-folder','sd-clear','settings-clear'];
function setRunning(on){
  running=on;start.disabled=on||!validatedFirmware;el('stop').disabled=reset.disabled=el('sd-save').disabled=!on;
  for(const id of controls)el(id).disabled=on;
  releaseSelect.disabled=on||!releases.length;releaseRefresh.disabled=on;syncRelease();
}
// One running player: its worker, and the page's connections to it.
class Machine{
  constructor(){this.worker=new Worker(new URL('./worker.js?v='+VERSION,import.meta.url),{type:'module'});this.waiting=new Map();this.next=1;this.timers=[];
    this.worker.onmessage=({data})=>this.receive(data);this.worker.onerror=e=>this.failed(e.message||'the emulator could not be loaded');}
  send(type,data={},transfer=[]){this.worker.postMessage({type,...data},transfer);}
  ask(type,data={}){return new Promise((resolve,reject)=>{const id=this.next++;this.waiting.set(id,{resolve,reject});this.send(type,{...data,id});});}
  boot(){
    this.began=performance.now();const firmware=validatedFirmware.bytes.slice().buffer;
    this.send('boot',{firmware,sd:sdFiles,settings:settingsFiles,audio:audio.on,version:VERSION},[firmware]);
    audio.onchange=on=>this.send('audio',{on});
  }
  receive(m){
    switch(m.type){
      case 'frame':draw(m.pixels);if(!this.shown){this.shown=true;el('lcd').dataset.ready='true';this.disconnect=connectInput((device,events)=>this.send('input',{device,events}));}break;
      case 'log':for(const l of m.lines)log('Q2',l);break;
      case 'audio':audio.play(m.pcm);break;
      case 'started':status('Starting the firmware…');break;
      case 'event':this.event(m);break;
      case 'stats':this.stats(m);break;
      case 'saved':this.waiting.get(m.id)?.resolve(m);this.waiting.delete(m.id);break;
      case 'error':log('ERROR',m.stack||m.message);if(m.id){this.waiting.get(m.id)?.reject(Error(m.message));this.waiting.delete(m.id);}else this.failed(m.message);break;
    }
  }
  event({name,status:code}){
    if(name==='drawn'){
      const s=((performance.now()-this.began)/1000).toFixed(1);el('boot-time').textContent=s+' s';el('lcd').dataset.booted='true';status('Running. Ready in '+s+' s.');log('BOOT','first picture after '+s+' s');
      this.timers.push(setInterval(()=>{if(el('autosave').checked)saveSession('automatic');},10000));
    }else if(name==='reboot')restart('The firmware restarted.');
    else if(name==='off')powerOff('The player switched itself off.');
    else if(name==='ended'){this.send('processes');status('The firmware stopped ('+(code&127?'signal '+(code&127):'exit '+(code>>8))+'). Press Restart. If it stops again, power off and reset the player settings.');el('lcd').dataset.message='Firmware stopped';el('lcd').dataset.ready='false';}
  }
  stats(m){
    el('fps').textContent=m.fps.toFixed(0);el('cpu-load').textContent=Math.round(m.load*100)+'%';el('mips').textContent=m.mips<10?m.mips.toFixed(1):Math.round(m.mips);
    const used=Math.round(m.usedKb/1024);el('guest-ram').textContent=used+' MB';el('memory-summary').textContent=used+' MB / 128 MB';
    el('memory-meter').style.setProperty('--memory',Math.min(100,used/128*100)+'%');el('memory-meter').setAttribute('aria-valuenow',String(Math.min(128,used)));
  }
  failed(message){status('The emulator stopped: '+message);log('ERROR',message);el('lcd').dataset.message='Emulator stopped';el('lcd').dataset.ready='false';for(const w of this.waiting.values())w.reject(Error(message));this.waiting.clear();}
  end(){this.disconnect?.();this.timers.forEach(clearInterval);audio.onchange=()=>{};this.worker.terminate();el('lcd').dataset.ready='false';delete el('lcd').dataset.booted;delete el('lcd').dataset.message;}
}
async function boot(){
  if(running||storageBusy||selectionPending||!validatedFirmware)return;
  setRunning(true);await Promise.all([storageInit,fwInit]);
  if(audio.on)audio.start();
  remember(firmwareList.value);
  status('Loading the emulator…');el('lcd').dataset.message='Starting…';
  machine=new Machine();machine.boot();
}
async function finish(){
  const m=machine;if(!m)return true;
  if(!await saveSession('stopping')&&!confirm('Saving failed. Stop anyway and lose recent changes?'))return false;
  machine=null;m.end();setRunning(false);return true;
}
async function powerOff(message){if(await finish()){status(message);el('lcd').dataset.message='Switched off';}}
async function restart(message){if(await finish()){status(message);await boot();}}
start.onclick=boot;
el('stop').onclick=()=>powerOff('Switched off.');
reset.onclick=()=>restart('Restarting…');
// A page being hidden may never be shown again: save now rather than at the next turn.
document.addEventListener('visibilitychange',()=>{if(document.hidden&&machine)saveSession('page hidden');});
if(typeof Worker==='undefined'||typeof WebAssembly==='undefined')status('This browser cannot run the emulator: it needs WebAssembly and workers.');
else status('Choose a firmware, then press Boot.');
// Visitors from the QEMU-based version still have its service worker.
navigator.serviceWorker?.getRegistrations().then(list=>list.forEach(r=>{if(r.active?.scriptURL.includes('coi-sw'))r.unregister();})).catch(()=>{});
