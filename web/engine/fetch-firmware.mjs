// Puts the newest Q2 Pod releases on the site, so that the page can fetch them itself: GitHub does not let a
// page read its release files. Run as the site is deployed. A file that cannot be fetched is left out, and the
// page then asks for a manual download of it. Usage: node fetch-firmware.mjs folder [count]
import fs from 'node:fs'; import path from 'node:path'; import {createHash} from 'node:crypto';
import {parseReleases} from '../runtime/releases.js';
const dir = process.argv[2], count = Number(process.argv[3] || 6), MAX = 95 * 1048576; // GitHub Pages takes 1 GB in all
const headers = {Accept: 'application/vnd.github+json', ...(process.env.GITHUB_TOKEN ? {Authorization: 'Bearer ' + process.env.GITHUB_TOKEN} : {})};
const list = await fetch('https://api.github.com/repos/DiamondBond/q2-pod/releases?per_page=30', {headers});
if (!list.ok) throw Error('GitHub answered ' + list.status);
fs.mkdirSync(dir, {recursive: true}); const have = [];
for (const r of parseReleases(await list.json()).filter(r => !r.prerelease && r.digest && r.size <= MAX && /^[\w.-]+$/.test(r.tag)).slice(0, count)) {
  try {
    const a = await fetch(r.url); if (!a.ok) throw Error('HTTP ' + a.status);
    const bytes = Buffer.from(await a.arrayBuffer());
    if ('sha256:' + createHash('sha256').update(bytes).digest('hex') !== r.digest) throw Error('wrong SHA-256');
    fs.writeFileSync(path.join(dir, r.tag + '.tar'), bytes); have.push({tag: r.tag, size: bytes.length, digest: r.digest}); console.log(r.tag, bytes.length);
  } catch (e) { console.log('::warning::Q2 Pod ' + r.tag + ' left out: ' + e.message); }
}
fs.writeFileSync(path.join(dir, 'index.json'), JSON.stringify(have) + '\n');
