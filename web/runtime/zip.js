// The little of ZIP this page needs: read one entry, and write a plain (stored) archive.
export async function unzip(bytes, want, limit) {
  const v = new DataView(bytes.buffer, bytes.byteOffset, bytes.length), text = new TextDecoder();
  let end = bytes.length - 22; while (end >= 0 && v.getUint32(end, true) !== 0x06054b50) end--;
  if (end < 0) throw Error('Not a readable ZIP file');
  let at = v.getUint32(end + 16, true); const found = [];
  for (let n = v.getUint16(end + 10, true); n--;) {
    if (v.getUint32(at, true) !== 0x02014b50) throw Error('Damaged ZIP file');
    const nl = v.getUint16(at + 28, true), name = text.decode(bytes.subarray(at + 46, at + 46 + nl));
    found.push({name, method: v.getUint16(at + 10, true), packed: v.getUint32(at + 20, true), size: v.getUint32(at + 24, true), at: v.getUint32(at + 42, true)});
    at += 46 + nl + v.getUint16(at + 30, true) + v.getUint16(at + 32, true);
  }
  const e = want(found.filter(f => f.size <= limit)); if (!e) return null;
  const from = e.at + 30 + v.getUint16(e.at + 26, true) + v.getUint16(e.at + 28, true), data = bytes.subarray(from, from + e.packed);
  if (e.method === 0) return data.slice();
  if (e.method !== 8) throw Error('Unsupported ZIP compression');
  const out = new Uint8Array(await new Response(new Blob([data]).stream().pipeThrough(new DecompressionStream('deflate-raw'))).arrayBuffer());
  if (out.length !== e.size) throw Error('Damaged ZIP file');
  return out;
}
const table = Uint32Array.from({length: 256}, (_, n) => { for (let k = 0; k < 8; k++) n = n & 1 ? 0xedb88320 ^ n >>> 1 : n >>> 1; return n >>> 0; });
function crc32(b) { let c = ~0; for (let i = 0; i < b.length; i++) c = table[(c ^ b[i]) & 255] ^ c >>> 8; return ~c >>> 0; }
export function zip(files) { // [{name, bytes}] to a Blob
  const parts = [], dir = []; let at = 0, dirSize = 0;
  for (const {name, bytes} of files) {
    const n = new TextEncoder().encode(name), crc = crc32(bytes);
    const h = new DataView(new ArrayBuffer(30)); h.setUint32(0, 0x04034b50, true); h.setUint16(4, 20, true); h.setUint16(6, 0x800, true); h.setUint16(12, 33, true); h.setUint32(14, crc, true); h.setUint32(18, bytes.length, true); h.setUint32(22, bytes.length, true); h.setUint16(26, n.length, true);
    const d = new DataView(new ArrayBuffer(46)); d.setUint32(0, 0x02014b50, true); d.setUint16(4, 20, true); d.setUint16(6, 20, true); d.setUint16(8, 0x800, true); d.setUint16(14, 33, true); d.setUint32(16, crc, true); d.setUint32(20, bytes.length, true); d.setUint32(24, bytes.length, true); d.setUint16(28, n.length, true); d.setUint32(42, at, true);
    parts.push(h.buffer, n, bytes); dir.push(d.buffer, n); at += 30 + n.length + bytes.length; dirSize += 46 + n.length;
  }
  const e = new DataView(new ArrayBuffer(22)); e.setUint32(0, 0x06054b50, true); e.setUint16(8, files.length, true); e.setUint16(10, files.length, true); e.setUint32(12, dirSize, true); e.setUint32(16, at, true);
  return new Blob([...parts, ...dir, e.buffer], {type: 'application/zip'});
}
