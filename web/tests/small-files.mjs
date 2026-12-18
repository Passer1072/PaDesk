import assert from 'node:assert/strict'
import fs from 'node:fs/promises'
import path from 'node:path'
import {randomBytes,createHash} from 'node:crypto'
import {archiveFixture as fixture,sign,action,screenshot} from './fixture.mjs'
import {ready,invite,pair,enterFriend} from './friend-navigation.mjs'
import {unavailableFileChannel} from './simulated-https.mjs'

assert(!process.env.PADESK_QA_MODE)
process.env.PADESK_QA_BLOCK_SW='1'
const sha=data=>createHash('sha256').update(data).digest('hex')
const wait={timeout:23000}
const close=p=>action(p,'关闭').click()
const retry=p=>action(p,'重试发送')
const upload=async(p,name,buffer,mimeType='application/octet-stream')=>{
  const [picker]=await Promise.all([p.waitForEvent('filechooser'),action(p,'添加文件').click()])
  await picker.setFiles({name,mimeType,buffer})
  await action(p,'发送').click()
}
await fixture(async({open,root,code,password,events,tmp})=>{
  if((await (await fetch(root+'/v1/health')).json()).small_file_bytes!==2000000)return
  const a=await open(),b=await open(360,480,true)
  const simulated={}
  const leaveA=await unavailableFileChannel(a,root,false,true,simulated)
  const leaveB=await unavailableFileChannel(b,root,false,true,simulated)
  await sign(a,'small-sender',password,'书房电脑',code)
  await ready(a.locator('.noPeers'))
  await sign(b,'small-receiver',password,'好友手机',await invite(a,'邀请新成员'))
  await ready(b.locator('.noPeers'))
  await pair(a,b)
  await enterFriend(a,'好友手机')
  await enterFriend(b,'书房电脑')
  const calls=[]
  for(const p of [a,b])p.on('request',r=>{
    const path=new URL(r.url()).pathname
    if(!path.endsWith('/fallback'))return
    const headers=r.headers()
    calls.push({method:r.method(),path,authenticated:/^Bearer .+/.test(headers.authorization??''),
      content:headers['content-type'],sha:headers['x-chunk-sha256'],body:r.postDataBuffer()})
  })
  const output=b.getByRole('link',{name:'保存文件'})
  const held=[]
  let hold=true
  await a.route('**/v1/transfers/*/fallback',async route=>{
    if(hold)await new Promise(done=>held.push(done))
    await route.fallback()
  })
  for(const [name,size] of [['屏幕截图.png',219000],['文档.zip',938000],['精确边界.bin',2000000]]){
    const payload=randomBytes(size),i=calls.length
    const card=b.locator('.history .fileCard').filter({hasText:name})
    await upload(a,name,payload)
    if(hold){
      try{
        await a.locator('.pendingStatus').filter({hasText:'直连未通，正在用加密备用通道'}).waitFor(wait)
        await screenshot(a,'fallback-encrypted')
        assert.equal(await card.count(),0)
      }finally{hold=false;held.forEach(done=>done())}
    }
    await card.waitFor(wait)
    assert.equal(calls.length,i+1)
    const request=calls[i]
    assert.equal(request.authenticated,true)
    assert.equal(request.content,'application/octet-stream')
    assert.equal(request.method,'PUT')
    assert.equal(request.body.length,size+40)
    assert(!request.body.includes(payload.subarray(0,60)))
    assert.equal(request.sha,sha(request.body))
    if(size===219000){
      simulated.corrupt=true
      await card.click()
      await b.locator('dialog[open] .errorText').filter({hasText:'校验失败'}).waitFor(wait)
      assert.equal(simulated.corrupt,false)
      assert.equal(await output.count(),0)
      assert.equal(calls.length,i+2,'bad SHA must not cause automatic rerouting')
      await action(b,'继续传输').click()
    }else if(size===938000){
      // Hold ICE past its deadline, then hold the *real* authenticated GET
      // response to check that neither network wait pretends to be data.
      await b.evaluate(()=>{
        window.blockedRTC=window.RTCPeerConnection
        window.RTCPeerConnection=class {
          createDataChannel(){return {readyState:'connecting',close(){}}}
          createOffer(){window.waitingForIce=true;return new Promise(()=>{})}
          close(){window.closedRTC=true}
        }
      })
      const start=performance.now()
      let release
      simulated.hold=new Promise(resolve=>release=resolve)
      try{
        await card.click()
        await b.waitForFunction(()=>window.waitingForIce)
        const job=b.locator('.job').filter({hasText:name})
        await job.getByText('正在连接文件通道',{exact:true}).waitFor()
        assert.equal(await job.locator('progress').getAttribute('value'),null)
        assert.equal(calls.length,i+1)
        await job.getByText('直连未通，正在用加密备用通道',{exact:true}).waitFor(wait)
        assert(performance.now()-start>=3600,'should wait for the direct route before switching')
        assert.equal(await b.evaluate(()=>window.closedRTC),true)
        assert.equal(await output.count(),0)
        await screenshot(b,'fallback-slow-download')
      }finally{
        await b.evaluate(()=>{window.RTCPeerConnection=window.blockedRTC})
        release();delete simulated.hold
      }
      console.log('PASS delayed ICE, indeterminate progress, pending encrypted GET stays unsaved until verified')
    }else await card.click()
    await output.waitFor(wait)
    const [download]=await Promise.all([b.waitForEvent('download'),output.click()])
    assert.equal(sha(await fs.readFile(await download.path())),sha(payload))
    assert.equal(calls.length,i+(size===219000?3:2))
    assert.equal(calls.at(-1).path,request.path)
    assert.equal(calls.at(-1).method,'GET')
    assert.equal(calls.at(-1).authenticated,true)
    assert.equal(events.filter(([method,u])=>method==='POST'&&u==='/v1/messages').length,[219000,938000,2000000].indexOf(size)+1,
      'a recipient retry must never resend the message')
    assert.equal(events.filter(([method,u])=>method==='POST'&&u.endsWith('/commit')).length,[219000,938000,2000000].indexOf(size)+1,
      'a recipient retry must never re-archive a file')
    await screenshot(b,'fallback-verified-'+size)
    await close(b)
    console.log('PASS encrypted fallback verified bytes',size,size===219000?'bad SHA rejected, one manual retry':'one PUT and GET')
  }
  const count=calls.length
  for(const [name,size,type] of [['额外一字节.bin',2000001],['视频.mov',32000],['视频.wmv',32000],['视频伪装.bin',32000,'video/mp4'],['大文件带小尾块.bin',4194304+219000]]){
    if(size>4194304)simulated.resume=true
    await upload(a,name,randomBytes(size),type)
    const pending=a.locator('.pendingFile').filter({hasText:name})
    await retry(pending).waitFor(wait)
    if(size>4194304)assert.equal(simulated.resume,false,'fixture did not exercise the small final block')
    assert.equal(calls.length,count,'forbidden fallback '+name)
    await pending.getByRole('button',{name:'查看传输详情'}).click()
    await action(a,'取消传输').click()
    await action(a,'取消传输').click()
    await pending.waitFor({state:'hidden'})
  }
  const folder=path.join(tmp,'视频目录')
  await fs.mkdir(folder)
  await fs.writeFile(path.join(folder,'视频.mp4'),randomBytes(42000))
  const [pick]=await Promise.all([a.waitForEvent('filechooser'),action(a,'文件夹').click()])
  await pick.setFiles(folder)
  await action(a,'发送').click()
  await retry(a).waitFor(wait)
  assert.equal(calls.length,count,'video entry inside a directory')
  assert(!events.some(([,p])=>p.includes('/chunks/')))
  assert(!events.some(([m,p])=>m==='POST'&&p==='/v1/sessions'))
  await leaveA();await leaveB()
  console.log('PASS no fallback for video or oversized files, no public chunks or unapproved signaling')
})


// Negotiation failures with a concrete server answer are deliberately not
// network fallbacks. The driver never contacts a non-loopback ICE server.
if(process.env.PADESK_TEST_BROWSER!=='webkit')await fixture(async({open,root,code,password,events})=>{
  if((await (await fetch(root+'/v1/health')).json()).small_file_bytes!==2000000)return
  const a=await open(),simulate={offerStatus:403}
  const done=await unavailableFileChannel(a,root,true,true,simulate)
  await sign(a,'restricted-file',password,'受限端',code)
  await ready(a.locator('.noPeers'))
  await action(a,'云盘').click()
  const [pick]=await Promise.all([a.waitForEvent('filechooser'),action(a,'上传文件').click()])
  await pick.setFiles(binary('验证授权.bin'))
  await action(a,'上传').click()
  const resume=action(a,'继续传输')
  await resume.waitFor(wait)
  assert.equal(simulate.offers,1)
  const check=()=>assert(!events.some(([,p])=>p.endsWith('/fallback')||p.includes('/chunks/')))
  check()
  simulate.offerStatus=200
  await resume.click()
  await a.locator('dialog[open] .errorText').filter({hasText:'应答无效'}).waitFor(wait)
  assert.equal(simulate.offers,2)
  check()
  await a.evaluate(()=>{
    window.workingRTC=window.RTCPeerConnection
    window.RTCPeerConnection=class {
      createDataChannel(){return {readyState:'connecting',close(){}}}
      createOffer(){window.held=true;return new Promise(()=>{})}
      close(){window.paused=true}
    }
  })
  await resume.click()
  await a.waitForFunction(()=>window.held)
  await action(a,'暂停').click()
  await resume.waitFor()
  await a.waitForFunction(()=>window.paused)
  check()
  await a.evaluate(()=>{window.RTCPeerConnection=window.workingRTC})
  simulate.offerStatus=401
  await resume.click()
  await a.locator('.authForm').waitFor(wait)
  assert.equal(simulate.offers,3)
  check()
  await done()
  console.log('PASS no backup upload after 403, malformed SDP, manual pause or 401 expiration')
})

function binary(name){return {name,mimeType:'application/octet-stream',buffer:randomBytes(19200)}}
