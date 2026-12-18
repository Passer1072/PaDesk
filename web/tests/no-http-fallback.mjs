// Give the browser a non-loopback HTTPS origin. All network requests are
// intercepted locally. A failing WebRTC constructor prevents real ICE / STUN.
import assert from 'node:assert/strict'
import {action,fixture,sign} from './fixture.mjs'
import {unavailableFileChannel} from './simulated-https.mjs'

assert(!process.env.PADESK_QA_MODE)
process.env.PADESK_QA_BLOCK_SW='1'
await fixture(async({open,root,code,password,events})=>{
  const p=await open()
  const finish=await unavailableFileChannel(p,root)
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
  await finish()
  assert(events.some(([m,u])=>m==='POST'&&u==='/v1/transfers'))
  assert(!events.some(([m,u])=>m==='PUT'||u.includes('/chunks/')))
  console.log('PASS non-local upload and retry, failed direct connection, no HTTP file blocks')
})
