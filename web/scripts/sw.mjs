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
// Keep the first line stable for the offline installer manifest check.
const runtime=await readFile(new URL('./service-worker.js',import.meta.url),'utf8')
await writeFile(join(dist,'sw.js'),`const version=${JSON.stringify(version)}, assets=${JSON.stringify(assets)};\n${runtime}`)
console.log(version)
