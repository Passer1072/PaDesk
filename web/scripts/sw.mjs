import {readdir,readFile,writeFile} from 'node:fs/promises'
import {createHash} from 'node:crypto'
import {relative,join} from 'node:path'
import {notices} from './notices.mjs'
const dist=process.argv.includes('--public')?'../build/web-public/dist':
  process.argv.includes('--lan')?'../build/web-lan/dist':'dist'
await writeFile(join(dist,'THIRD-PARTY-NOTICES.txt'),await notices())
const assets=(await readdir(dist,{recursive:true,withFileTypes:true})).filter(d=>d.isFile()&&d.name!=='sw.js')
  .map(d=>'/'+relative(dist,join(d.parentPath,d.name)).replaceAll('\\','/')).sort()
const hash=createHash('sha256').update('static-v2\0')
for(const a of assets)hash.update(a).update(await readFile(dist+a))
const version='padesk-shell-'+hash.digest('hex').slice(0,16)
// Avoid changing the controller under a live login or transfer. The first
// page already has a complete matching HTML and script generation. A newly
// installed worker controls the next navigation, after older clients close.
// Never cache an authenticated response, dynamic URL, invite, message, token or file block.
await writeFile(join(dist,'sw.js'),`const version=${JSON.stringify(version)}, assets=${JSON.stringify(assets)};
self.addEventListener('install',e=>e.waitUntil(caches.open(version).then(c=>c.addAll(assets))));
self.addEventListener('activate',e=>e.waitUntil(caches.keys().then(keys=>Promise.all(keys.filter(k=>k.startsWith('padesk-shell-')&&k!==version).map(k=>caches.delete(k))))));
self.addEventListener('fetch',e=>{
  const req=e.request,u=new URL(req.url);
  const key=u.pathname==='/'?'/index.html':u.pathname;
  if(req.method!=='GET'||u.origin!==self.location.origin||u.search||req.headers.has('authorization')||!assets.includes(key))return;
  e.respondWith(caches.open(version).then(c=>c.match(key)).then(hit=>hit||fetch(req)));
});
`)
console.log(version)

