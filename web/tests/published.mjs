// Read-only deployment smoke check. Never signs in or sends user data.
import assert from 'node:assert/strict'
import {readFile, readdir, mkdir} from 'node:fs/promises'
import {chromium} from 'playwright'
import {createHash} from 'node:crypto'
import path from 'node:path'
import {fileURLToPath} from 'node:url'
import {parseArgs} from 'node:util'
const {values}=parseArgs({options:{origin:{type:'string'},public:{type:'boolean'}}})
assert(values.origin,'Pass --origin https://<your-deployment> to explicitly choose a site')
const target=new URL(values.origin)
assert(target.protocol==='https:'&&[target.origin,target.origin+'/'].includes(values.origin),
  'Use an exact HTTPS origin without paths, credentials, query parameters or fragments')
const root=target.origin
const app=path.dirname(fileURLToPath(import.meta.url))
const bundle=path.join(app,values.public?'../../build/web-public/dist':'../dist')
const dest=path.join(app,values.public?'../../build/web-public/verification':'../../build/web-tests')
await readFile(path.join(bundle,'index.html'))
await mkdir(dest,{recursive:true})
const hash=blob=>createHash('sha256').update(blob).digest('hex')
const browser=await chromium.launch({headless:true,channel:process.env.PADESK_TEST_BROWSER??'chrome'})
try{
  const client=await browser.newContext({viewport:{width:390,height:844},hasTouch:true,isMobile:true,locale:'zh-CN'})
  const page=await client.newPage()
  const errors=[],external=new Set()
  page.on('pageerror',e=>errors.push(e.name))
  await client.route('**/*',route=>{
    const u=new URL(route.request().url())
    if(u.origin===root&&route.request().method()==='GET')return route.continue()
    external.add(u.host)
    return route.abort()
  })
  page.on('console',c=>{if(c.type()==='error')errors.push(c.text().slice(0,90))})
  const response=await page.goto(root,{timeout:25000,waitUntil:'domcontentloaded'})
  assert.equal(response.status(),200)
  await page.locator('form.authForm').waitFor({timeout:18000})
  const ok=await page.evaluate(async()=>{
    if(!window.isSecureContext||!crypto.subtle||!('RTCPeerConnection' in window))return false
    const reg=await Promise.race([navigator.serviceWorker.ready,new Promise(r=>setTimeout(()=>r(false),20000))])
    return !!(reg&&reg.active)
  })
  assert(ok)
  await page.screenshot({path:path.join(dest,'published-login.png')})
  const names=(await readdir(bundle,{recursive:true,withFileTypes:true})).filter(a=>a.isFile()).map(a=>path.relative(bundle,path.join(a.parentPath,a.name)).replaceAll('\\','/'))
  const diff=[]
  await Promise.all(names.map(async name=>{
    const remote=await client.request.get(root+'/'+name,{timeout:20000,maxRedirects:0})
    const expected=await readFile(path.join(bundle,name))
    if(!remote.ok()||hash(await remote.body())!==hash(expected))diff.push(name)
  }))
  console.log('Origin',response.status(),'Cloudflare',!!response.headers()['cf-ray'],'cache',response.headers()['cache-control'],'bytes', (await response.body()).length,'service worker ready',ok)
  console.log('Assets',names.length,'different',diff,'external origins',external.size,'errors',errors.length)
  assert.deepEqual(errors,[])
  assert.equal(external.size,0)
  assert.deepEqual(diff,[])
  assert.equal(hash(await response.body()),hash(await readFile(path.join(bundle,'index.html'))))
  console.log('PASS public website, app shell matches build exactly')
}finally{await browser.close()}
