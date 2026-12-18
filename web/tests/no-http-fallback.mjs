// Give the browser a non-loopback HTTPS origin. All network requests are
// intercepted locally. A failing WebRTC constructor prevents real ICE / STUN.
import assert from 'node:assert/strict'
import {action,fixture,sign} from './fixture.mjs'

assert(!process.env.PADESK_QA_MODE)
process.env.PADESK_QA_BLOCK_SW='1'
await fixture(async({open,root,code,password,events})=>{
  const p=await open()
  const site='https://app.example.invalid'
  await p.context().route('**/*',async route=>{
    const req=route.request(),url=new URL(req.url())
    if(url.origin!==site)return route.abort()
    if(url.pathname==='/v1/events')url.searchParams.set('wait_ms','100')
    const headers=await req.allHeaders()
    delete headers.host
    delete headers['content-length']
    if(headers.origin)headers.origin=root
    if(headers.referer)headers.referer=root+'/'
    const response=await p.context().request.fetch(root+url.pathname+url.search,{
      method:req.method(),headers,data:req.postDataBuffer()??undefined,maxRedirects:0
    }).catch(()=>{throw Error('Local test request failed')})
    await route.fulfill({response})
  })
  await p.addInitScript(()=>{
    window.attempts=0
    window.RTCPeerConnection=class {constructor(){window.attempts++;throw Error('模拟直连失败')}}
  })
  await p.goto(site)
  await sign(p,'test-policy',password,'临时设备',code)
  await p.locator('.noPeers').waitFor()
  await action(p,'云盘').click()
  const [picker]=await Promise.all([p.waitForEvent('filechooser'),action(p,'上传文件').click()])
  await picker.setFiles({name:'sample.bin',mimeType:'application/octet-stream',buffer:Buffer.alloc(512,7)})
  await action(p,'上传').click()
  const failed=p.locator('dialog[open] .errorText')
  await failed.waitFor()
  const attempts=await p.evaluate(()=>window.attempts)
  assert(attempts>0)
  await action(p,'继续传输').first().click()
  await p.waitForFunction(n=>window.attempts>n,attempts)
  await failed.waitFor()
  await p.goto('about:blank')
  await p.context().unrouteAll({behavior:'wait'})
  assert(events.some(([m,u])=>m==='POST'&&u==='/v1/transfers'))
  assert(!events.some(([m,u])=>m==='PUT'||u.includes('/chunks/')))
  console.log('PASS non-local upload and retry, failed direct connection, no HTTP file blocks')
})
