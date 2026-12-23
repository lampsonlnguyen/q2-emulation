// Files stay in the browser. No firmware or SD uploads to a server.
export const LIMIT=256*1024*1024;
export function safePath(name) {
  const parts=name.replace(/\\/g,'/').split('/');
  if(parts.some(p=>!p||p==='.'||p==='..'||/[\x00-\x1f:]/.test(p))) throw Error('Invalid relative path: '+name);
  return parts.join('/');
}
export async function firmwareBytes(file) {
  if(file.size>LIMIT)throw Error('Firmware exceeds 256 MiB');
  const bytes=new Uint8Array(await file.arrayBuffer());
  if(bytes[0]!==80||bytes[1]!==75)return bytes;
  const {unzip}=await import('./zip.js');
  const image=await unzip(bytes,list=>list.find(e=>/(^|\/)update\.tar$/.test(e.name))||list.find(e=>/(^|\/)rootfs\.squashfs$/.test(e.name)),LIMIT);
  if(!image)throw Error('ZIP contains no supported firmware image within size limit');
  return image;
}
function database() {
  return new Promise((resolve,reject)=>{
    const request=indexedDB.open('q2-browser-storage',1);
    request.onupgradeneeded=()=>request.result.createObjectStore('files');
    request.onsuccess=()=>resolve(request.result);
    request.onerror=()=>reject(request.error);
  });
}
async function transaction(mode,action) {
  const db=await database();
  try{return await new Promise((resolve,reject)=>{
    const tx=db.transaction('files',mode);
    const request=action(tx.objectStore('files'));
    tx.oncomplete=()=>resolve(request.result);
    tx.onerror=()=>reject(tx.error);tx.onabort=()=>reject(tx.error||Error('Storage transaction aborted'));
  });}finally{db.close();}
}
export const loadFiles=async()=> (await transaction('readonly',s=>s.get('sd'))) || [];
export const saveFiles=files=>transaction('readwrite',s=>s.put(files,'sd'));
export async function importFiles(existing,selected) {
  const map=new Map(existing.map(f=>[f.name,f]));
  let total=existing.reduce((n,f)=>n+f.bytes.byteLength,0);
  for(const file of selected) {
    const name=safePath(file.webkitRelativePath||file.name);
    total+=file.size-(map.get(name)?.bytes.byteLength||0);
    if(total>LIMIT)throw Error('Virtual SD exceeds 256 MiB');
    map.set(name,{name,bytes:new Uint8Array(await file.arrayBuffer()),mtime:file.lastModified});
  }
  return [...map.values()];
}
export const loadSettings=async()=> (await transaction('readonly',s=>s.get('settings'))) || [];
export const saveSettings=files=>transaction('readwrite',s=>s.put(files,'settings'));

export const loadFirmwareLibrary=async()=> (await transaction('readonly',s=>s.get('firmware-library'))) || [];
export const saveFirmwareLibrary=files=>transaction('readwrite',s=>s.put(files,'firmware-library'));
