// Isolated app QA. Only generated users, a temporary data dir, and loopback sockets.
import {chromium,webkit} from 'playwright'
import fs from 'node:fs/promises'
import {spawn} from 'node:child_process'
import {once} from 'node:events'
import {createServer,request} from 'node:http'
import {request as tlsRequest} from 'node:https'
import {randomBytes} from 'node:crypto'
import path from 'node:path'
import {fileURLToPath} from 'node:url'
import {setTimeout as delay} from 'node:timers/promises'
import assert from 'node:assert/strict'
import {lanOrigin} from '../scripts/lan.mjs'
const here=path.dirname(fileURLToPath(import.meta.url))
const wired=process.env.PADESK_QA_MODE==='wired'
const native=process.env.PADESK_QA_MODE==='native'
const safariEngine=process.env.PADESK_TEST_BROWSER==='webkit'
const release=process.env.PADESK_TEST_PUBLIC==='1'
assert(!release||(!native&&!wired),'Keep the public browser suite separate from laboratory builds')
const built=path.join(here,release?'../../build/web-public/dist':native&&process.env.PADESK_QA_NATIVE_RELEASE!=='1'?'../../build/desktop-network/web-dist':wired?'../../build/web-rtc':'../dist')
export const out=path.join(here,release?'../../build/web-public':'../../build',native?'desktop-network/web-tests':safariEngine?'webkit-tests':'web-tests')
const ext={'.html':'text/html; charset=utf-8','.js':'text/javascript','.css':'text/css','.svg':'image/svg+xml','.png':'image/png','.txt':'text/plain; charset=utf-8','.webmanifest':'application/manifest+json'}
const csp="default-src 'none'; script-src 'self' 'wasm-unsafe-eval'; style-src 'self' 'unsafe-inline'; connect-src 'self'; worker-src 'self' blob:; img-src 'self' data: blob:; media-src 'self' blob:; manifest-src 'self'; font-src 'self'; object-src 'none'; base-uri 'none'; form-action 'self'; frame-ancestors 'none'"
export async function fixture(fn,{voice=false,quota}={}){
  if(safariEngine)assert(!wired&&!native&&!voice,'WebKit QA is limited to isolated non-media tests')
  if(voice||quota!==undefined)assert(!wired&&!native,'Options are for isolated browser tests only')
  if(quota!==undefined)assert(Number.isSafeInteger(quota)&&quota>0&&quota<=60000000)
  const configured=process.env.PACORE_TEST_BIN
  if(!wired)assert(configured&&path.isAbsolute(configured),'Set PACORE_TEST_BIN to the absolute path of an isolated test executable')
  const lab=wired?new URL(lanOrigin(process.env.PADESK_LAB_ORIGIN)):undefined
  if(wired)assert(path.isAbsolute(process.env.PADESK_LAB_CA||''),'Set PADESK_LAB_CA to the lab certificate path')
  const ca=wired?await fs.readFile(process.env.PADESK_LAB_CA):undefined
  const code=wired?process.env.PADESK_LAB_ENROLLMENT:randomBytes(20).toString('hex')
  const nonce=wired?process.env.PADESK_LAB_TAG:''
  if(wired)assert(/^[a-f0-9]{64}$/.test(code)&&/^[a-f0-9]{32}$/.test(nonce),'Temporary lab not initialized')
  await fs.mkdir(out,{recursive:true})
  const tmp=await fs.mkdtemp(path.join(out,'fixture-'))
  const binary=path.join(tmp,process.platform==='win32'?'pacore.exe':'pacore')
  if(!wired)await fs.copyFile(configured,binary)
  const password=randomBytes(16).toString('hex')
  let core,browser,port,site
  const errors=[],events=[]
  const apiPort=process.env.PACORE_FIXTURE_PORT?Number(process.env.PACORE_FIXTURE_PORT):0
  const next=createServer()
  next.listen(apiPort,'127.0.0.1');await once(next,'listening')
  port=next.address().port
  await new Promise(r=>next.close(r))
  const stub={failChunk:0,hold:0,delay:0,denyDirect:0}
  try{
    site=createServer(async(req,res)=>{
      const url=new URL(req.url,'http://127.0.0.1')
      if(process.env.PADESK_QA_TIMING==='1'){
        const kind=url.pathname.replace(/-[^/]+\.js$/,'.js').replace(/[0-9a-f-]{30,}/gi,'...')
        console.log(Math.floor(performance.now()),req.method,kind)
        res.on('finish',()=>console.log(Math.floor(performance.now()),'sent',kind,res.statusCode))
      }
      if(url.pathname.startsWith('/v1/')){
        events.push([req.method,url.pathname,url.search])
        const origin='http://127.0.0.1:'+site.address().port
        if(req.headers.origin&&req.headers.origin!==origin)errors.push('invalid browser Origin')
        if(req.headers.referer&&req.headers.referer!==origin+'/')errors.push('unexpected referrer')
        if(url.pathname.includes('/chunks/')&&req.method==='PUT'&&stub.failChunk&&--stub.failChunk===0){
          req.resume();res.writeHead(503,{'content-type':'application/json'})
          res.end(JSON.stringify({error:'unavailable',message:'模拟中断'}));return
        }
        if(url.pathname.endsWith('/direct')&&stub.denyDirect>0&&--stub.denyDirect===0){
          req.resume();res.writeHead(403,{'content-type':'application/json'})
          res.end(JSON.stringify({error:'forbidden',message:'临时拒绝读取源快照'}));return
        }
        if(url.pathname==='/v1/drive/cleanup/preview'&&stub.waitForPreview)await stub.waitForPreview
        if(!wired&&url.pathname==='/v1/messages'&&req.method==='POST'){
          if(stub.waitForMessage)await stub.waitForMessage
          if(stub.failMessage){
            stub.failMessage=false
            req.resume();res.writeHead(503,{'content-type':'application/json'})
            res.end(JSON.stringify({error:'unavailable',message:'模拟发送失败'}));return
          }
        }
        if(url.pathname.includes('/chunks/')&&stub.delay)await delay(stub.delay)
        const headers={...req.headers}
        const dest=wired?{hostname:lab.hostname,port:Number(lab.port||443),ca,allowPartialTrustChain:true}:{hostname:'127.0.0.1',port}
        if(wired){
          if(url.pathname.includes('/chunks/')){errors.push('unexpected HTTP chunk');req.resume();res.writeHead(403);res.end();return}
          headers.host=lab.host
          headers.origin=lab.origin
          headers['x-padesk-lab']=nonce
        }
        const target=(wired?tlsRequest:request)({...dest,path:req.url,method:req.method,headers},r=>{
          if(wired&&r.statusCode>=400)console.log('lab returned',req.method,url.pathname.split('/')[2],r.statusCode)
          res.writeHead(r.statusCode,r.headers)
          r.pipe(res)
        })
        res.on('close',()=>target.destroy())
        target.on('error',e=>{if(wired)console.log('test transport',e.code);if(!res.headersSent)res.writeHead(502);res.end()})
        req.pipe(target)
        return
      }
      const file=path.join(built,url.pathname==='/'?'index.html':url.pathname.slice(1))
      try{
        assert(file.startsWith(built+path.sep))
        const b=await fs.readFile(file)
        res.writeHead(200,{'content-type':ext[path.extname(file)]||'application/octet-stream','Content-Security-Policy':csp,'Referrer-Policy':'no-referrer','Cache-Control':'no-cache','X-Content-Type-Options':'nosniff'})
        res.end(b)
      }catch{res.writeHead(404);res.end()}
    })
    site.listen(0,'127.0.0.1')
    await once(site,'listening')
    const root='http://127.0.0.1:'+site.address().port
    const env={...Object.fromEntries(Object.entries(process.env).filter(([key])=>!/^(PACORE_|RUST_LOG|RUST_BACKTRACE)/i.test(key))),
      PACORE_LISTEN:'127.0.0.1:'+port,PACORE_DATA_DIR:path.join(tmp,'state'),PACORE_ALLOWED_ORIGINS:root,PACORE_FLOOR_BYTES:'0',
      PACORE_CAPACITY_BYTES:native?'120000000':'80000000',PACORE_OWNER_BYTES:native?'80000000':String(quota??60000000),PACORE_MEMBER_BYTES:native?'30000000':'10000000',PACORE_BOOTSTRAP_CODE:code}
    if(!wired){
    core=spawn(binary,[],{env,cwd:tmp,windowsHide:true,stdio:['ignore','pipe','pipe']})
    const ready=await Promise.race([once(core.stdout,'data').then(()=>true),once(core,'exit').then(()=>false),delay(5000,false,{ref:false})])
    assert(ready,'Isolated core did not start')
    }
    const channel=process.env.PADESK_TEST_BROWSER??(process.platform==='win32'?'chrome':undefined)
    const safeEnv=Object.fromEntries(Object.entries(process.env).filter(([k])=>!/^(PACORE_|PADESK_LAB_)/i.test(k)))
    browser=safariEngine?await webkit.launch({env:safeEnv,headless:true}):await chromium.launch({channel,env:safeEnv,headless:true,args:['--disable-background-networking','--no-first-run','--disable-component-update',...(voice?['--use-fake-device-for-media-stream','--use-fake-ui-for-media-stream']:[])]})
    const open=async(width=1240,height=760,mobile=false)=>{
      const c=await browser.newContext({viewport:{width,height},deviceScaleFactor:1,serviceWorkers:process.env.PADESK_QA_BLOCK_SW==='1'?'block':'allow',isMobile:mobile,hasTouch:mobile,acceptDownloads:true,locale:'zh-CN',reducedMotion:'reduce'})
      const p=await c.newPage()
      if(process.env.PADESK_QA_TIMING==='1'){
        p.on('request',r=>console.log('send',Math.round(performance.now()),new URL(r.url()).pathname.replace(/[0-9a-f-]{30,}/gi,'...')))
        p.on('requestfinished',r=>console.log('done',Math.round(performance.now()),new URL(r.url()).pathname.replace(/[0-9a-f-]{30,}/gi,'...')))
      }
      p.setDefaultTimeout(wired?35000:safariEngine?14000:9000)
      p.on('pageerror',e=>errors.push(e.name+' '+e.message.slice(0,160)))
      p.on('console',e=>{if(e.type()==='error'&&/Content Security Policy|Refused to/i.test(e.text()))errors.push('CSP violation')})
      await p.goto(root)
      try{await p.locator('.authForm').waitFor()}catch{throw Error('Startup failed '+errors.join(' '))}
      return p
    }
    await fn({open,root,tmp,code,password,events,errors,stub})
    assert.deepEqual(errors,[])
  }finally{
    await browser?.close()
    site?.closeAllConnections()
    site?.close()
    if(core?.exitCode===null){
      const done=once(core,'exit')
      core.kill()
      await done
    }
    // Files are a self-contained fixture created by this exact run.
    const rel=path.relative(out,tmp)
    if(/^fixture-[a-z0-9]{6}$/i.test(rel)&&path.dirname(tmp)===out)
      await fs.rm(tmp,{force:true,recursive:true,maxRetries:3,retryDelay:200})
  }
}
export const action=(p,name)=>p.getByRole('button',{name,exact:true})
export const screenshot=(p,name)=>p.screenshot({path:path.join(out,name+'.png'),animations:'disabled'})
export async function sign(p,username,password,device,code=''){
  if(code)await action(p,'使用邀请码注册').click()
  const form=p.locator('form')
  await form.locator('[name="username"]').fill(username)
  await form.locator('[name="password"]').fill(password)
  await form.getByLabel('本机名称',{exact:true}).fill(device)
  if(code)await form.getByLabel('邀请码',{exact:true}).fill(code)
  const start=performance.now()
  await form.locator('.submit').click()
  try{await form.waitFor({state:'hidden',timeout:safariEngine?24000:7000})}
  catch{throw Error('Auth failed '+(await form.locator('.errorText').allTextContents()).join(' '))}
  if(safariEngine)console.log('WebKit test sign-in (ms)',Math.round(performance.now()-start))
  if(process.env.PADESK_QA_TIMING==='1')console.log(await p.evaluate(()=>performance.getEntriesByType('resource')
    .filter(r=>/\/assets\/|\/v1\/auth\//.test(r.name)).map(r=>[new URL(r.name).pathname.replace(/-.*\./,'.'),Math.round(r.startTime),Math.round(r.duration),Math.round(r.requestStart),Math.round(r.responseStart)])))
}














