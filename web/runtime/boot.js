import {listReleases,bundledReleases,hostedReleases,downloadHosted} from './releases.js?v=10';
import {firmwareBytes,loadFiles,saveFiles,importFiles,loadSettings,saveSettings,loadFirmwareLibrary,saveFirmwareLibrary} from './storage.js?v=10';
import {createAudio} from './audio.js?v=10';
import {log,draw,connectInput,download} from './session.js?v=10';
const VERSION = 10; // of the runtime's files, so that a browser never mixes two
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
const LIBRARY=512*1048576; // of saved firmware, in this browser
// Keeps a validated file, known by its SHA-256, and names it after its release when it is one.
async function keepFirmware(file){
  const hash=Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256',await file.arrayBuffer())),v=>v.toString(16).padStart(2,'0')).join('');
  const release=releases.find(e=>e.digest==='sha256:'+hash),next=firmwareLibrary.filter(e=>bare(e.id)!==hash);
  next.push({id:hash,name:release?'Q2 Pod '+release.tag:file.name,blob:file});
  if(next.reduce((n,e)=>n+e.blob.size,0)>LIBRARY)throw Error('Saved firmware exceeds 512 MiB: remove one first');
  await saveFirmwareLibrary(next);navigator.storage?.persist?.().catch(()=>{});
  firmwareLibrary=next;renderFirmware();firmwareList.value=hash;fileInput.value='';remember(hash);renderReleases(releases);
  return firmwareLibrary.at(-1);
}
const bare=id=>String(id).replace(/^sha256:/,'');
el('firmware-delete').onclick=async()=>{if(running||storageBusy||!firmwareList.value)return;storageBusy=true;try{const next=firmwareLibrary.filter(e=>e.id!==firmwareList.value);await saveFirmwareLibrary(next);firmwareLibrary=next;renderFirmware();renderReleases(releases);validateSelection(null);fwStatus('Saved firmware removed');}catch(e){fwStatus(e.message);}finally{storageBusy=false;}};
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
let releases=[], catalogToken=0, hosted=[];
const hostedRelease=entry=>entry?.digest&&hosted.find(h=>h.digest===entry.digest);
const releaseStatus=message=>{el('release-status').textContent=message;};
const savedRelease=entry=>entry?.digest&&firmwareLibrary.find(f=>bare(f.id)===bare(entry.digest));
function syncRelease(){const entry=releases.find(r=>r.tag===releaseSelect.value);releaseLoad.disabled=running||storageBusy||!entry;releaseLoad.textContent=savedRelease(entry)?'Run':hostedRelease(entry)?'Download and run':'Download from GitHub';}
function renderReleases(result){
  const previous=releaseSelect.value;
  releases=result;releaseSelect.replaceChildren(new Option('Choose firmware version',''));
  for(const [index,entry] of releases.entries())releaseSelect.add(new Option(entry.tag+(index===0?' · Latest stable in list':'')+(entry.prerelease?' · Pre-release':'')+' · '+(savedRelease(entry)?'Saved here':hostedRelease(entry)?'One press':(entry.size/1048576).toFixed(1)+' MiB'),entry.tag));
  releaseSelect.value=releases.some(r=>r.tag===previous)?previous:'';
  releaseSelect.disabled=running||storageBusy||!releases.length;syncRelease();
}
async function refreshReleases(){
  const token=++catalogToken;
  releaseRefresh.disabled=true;releaseStatus('Showing available versions; checking GitHub for updates…');
  try{
    hosted=await hostedReleases().catch(()=>hosted);if(!storageBusy&&!running)renderReleases(releases);
    const result=await listReleases();
    if(token!==catalogToken)return;
    if(!result.length)throw Error('No firmware releases returned');
    if(!storageBusy&&!running)renderReleases(result);
    if(releaseSelect.value)releaseSelect.onchange();else releaseStatus('Pick a version. It is downloaded once, then kept in this browser.');
  }catch(e){if(token===catalogToken&&!storageBusy)releaseStatus('Live GitHub list unavailable. Showing bundled release list; you can still select a version.');}
  finally{if(token===catalogToken){releaseRefresh.disabled=running||storageBusy;releaseSelect.disabled=running||storageBusy||!releases.length;syncRelease();}}
}
releaseRefresh.onclick=refreshReleases;
// A saved version starts at once, and one this site has a copy of is fetched, saved and started. Any other is an
// ordinary download: GitHub does not let a page on another site read its release files, so the downloaded file
// has to be chosen here once.
releaseSelect.onchange=()=>{const entry=releases.find(r=>r.tag===releaseSelect.value);syncRelease();if(entry)releaseStatus(savedRelease(entry)?'Saved in this browser. Press Run.':hostedRelease(entry)?'Press Download and run. It is kept in this browser for next time.':(hosted.length&&entry===releases.find(r=>!r.prerelease)?entry.tag+' is new, and this site has no copy of it yet; it is added within a few hours. '+hosted[0].tag+' runs in one press. Otherwise: ':'')+'Press Download from GitHub, then choose the file below.');};
releaseLoad.onclick=async()=>{
  const entry=releases.find(r=>r.tag===releaseSelect.value);if(!entry||running||storageBusy)return;
  const saved=savedRelease(entry),here=hostedRelease(entry);
  if(!saved&&here)return runHosted(entry,here);
  if(!saved){const a=document.createElement('a');a.href=entry.url;a.rel='noopener';a.click();releaseStatus('Downloading update.tar for '+entry.tag+'. When it is done, choose it under “Downloaded firmware”: it starts by itself.');return;}
  fileInput.value='';firmwareList.value=saved.id;await validateSelection(saved.blob);await boot();
};
async function runHosted(entry,here){
  storageBusy=true;releaseSelect.disabled=releaseRefresh.disabled=true;syncRelease();let file=null,shown=-1;
  try{
    file=await downloadHosted(here,part=>{const p=Math.floor(part*100);if(p!==shown){shown=p;releaseStatus('Downloading Q2 Pod '+entry.tag+'… '+p+'%');}});
  }catch(e){log('FIRMWARE',e.message);releaseStatus('The download failed: '+e.message+'. Press the button to try again.');}
  finally{storageBusy=false;releaseSelect.disabled=releaseRefresh.disabled=false;syncRelease();}
  if(file)await useFile(file);
}
firmwareList.onchange=()=>{if(running||storageBusy)return;fileInput.value='';validateSelection(firmwareLibrary.find(e=>e.id===firmwareList.value)?.blob);};
// A chosen file is checked, kept and started. When it cannot be kept (a full disk), it still starts.
fileInput.onchange=async()=>{
  const file=fileInput.files[0];if(file)await useFile(file);
};
async function useFile(file){
  if(running||storageBusy)return;
  firmwareList.value='';await fwInit;await validateSelection(file);
  if(!validatedFirmware||validatedFirmware.file!==file)return;
  storageBusy=true;try{const kept=await keepFirmware(file);releaseStatus(kept.name+' is saved in this browser.');}catch(e){fwStatus('Not saved: '+e.message);}finally{storageBusy=false;syncRelease();}
  await boot();
}
renderReleases(bundledReleases);fwInit.then(()=>{if(!storageBusy)renderReleases(releases);});
refreshReleases();
const shellSelect=el('shell');
const finishes=new Set(Array.from(shellSelect.options,o=>o.value));
function applyShell(value){if(!finishes.has(value))value='silver';shellSelect.value=value;el('player').dataset.shell=value;el('finish-dot').style.background=getComputedStyle(el('player')).getPropertyValue('--top');try{localStorage.setItem('q2-shell',value);}catch{}}
let savedShell='silver';try{savedShell=localStorage.getItem('q2-shell')||'silver';}catch{}
applyShell(savedShell);shellSelect.onchange=()=>applyShell(shellSelect.value);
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
el('sd-export').onclick=async()=>{try{await saveSession('export',true);const {zip}=await import('./zip.js?v=10');download(zip(sdFiles),'q2-sd.zip');}catch(e){log('STORAGE_ERROR',e.message);}};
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
const controls=['internet','firmware','firmware-list','firmware-delete','sd-files','sd-folder','sd-clear','settings-clear'];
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
    this.send('boot',{firmware,sd:sdFiles,settings:settingsFiles,audio:audio.on,internet:el('internet').checked,version:VERSION},[firmware]);
    audio.onchange=on=>this.send('audio',{on});
  }
  receive(m){
    switch(m.type){
      case 'frame':draw(m.pixels);if(!this.shown){this.shown=true;el('lcd').dataset.ready='true';this.disconnect=connectInput((device,events)=>this.send('input',{device,events}));}break;
      case 'log':for(const l of m.lines)log('Q2',l);break;
      case 'audio':audio.play(m.pcm);break;
      case 'need-file':this.needFile(m);break;
      case 'drop-file':if(this.file===m.id)this.fileDone();break;
      case 'started':status('Starting the firmware…');break;
      case 'event':this.event(m);break;
      case 'stats':this.stats(m);break;
      case 'saved':this.waiting.get(m.id)?.resolve(m);this.waiting.delete(m.id);break;
      case 'error':log('ERROR',m.stack||m.message);if(m.id){this.waiting.get(m.id)?.reject(Error(m.message));this.waiting.delete(m.id);}else this.failed(m.message);break;
    }
  }
  // The Q2 downloads a GitHub release file, which this page may not read: the person fetches it for the Q2.
  needFile({id,url,name}){
    this.file=id;el('net-file-name').textContent=name;el('net-file-link').href=url;el('net-file-input').value='';el('net-file').hidden=false;
    el('net-file-input').onchange=async e=>{const f=e.target.files[0];if(!f||this.file!==id)return;const bytes=await f.arrayBuffer();if(this.file!==id)return;this.fileDone();this.send('file',{id,bytes},[bytes]);};
    el('net-file-cancel').onclick=()=>{this.fileDone();this.send('file',{id,bytes:null});};
  }
  fileDone(){this.file=null;el('net-file').hidden=true;}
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
  end(){this.fileDone();this.disconnect?.();this.timers.forEach(clearInterval);audio.onchange=()=>{};this.worker.terminate();el('lcd').dataset.ready='false';delete el('lcd').dataset.booted;delete el('lcd').dataset.message;}
}
const internet=el('internet');try{internet.checked=localStorage.getItem('q2-internet')!=='off';}catch{}
internet.onchange=()=>{try{localStorage.setItem('q2-internet',internet.checked?'on':'off');}catch{}};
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
