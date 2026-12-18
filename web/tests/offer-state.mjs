import assert from 'node:assert/strict'
import fs from 'node:fs/promises'
import {randomBytes,createHash} from 'node:crypto'
import {action,fixture,sign,screenshot} from './fixture.mjs'
import {invite,ready,pair,enterFriend} from './friend-navigation.mjs'
import {unavailableFileChannel} from './simulated-https.mjs'

assert(!process.env.PADESK_QA_MODE)
const webkit=process.env.PADESK_TEST_BROWSER==='webkit'
const wait={timeout:27000}
const hash=b=>createHash('sha256').update(b).digest('hex')
const card=(p,name)=>p.locator('.history .bubble.hasFile').filter({hasText:name})
const post=async(p,name,n)=>{
  const data=randomBytes(n)
  const [choose]=await Promise.all([p.waitForEvent('filechooser'),action(p,'添加文件').click()])
  await choose.setFiles({name,mimeType:'application/octet-stream',buffer:data})
  await action(p,'发送').click()
  const view=card(p,name)
  await view.waitFor(wait)
  return {view,data,name,id:await view.locator('[data-file]').getAttribute('data-file')}
}
const receive=async(p,{name,data})=>{
  const link=p.getByRole('link',{name:'保存文件'})
  await link.waitFor(wait)
  const [download]=await Promise.all([p.waitForEvent('download'),link.click()])
  assert.equal(hash(await fs.readFile(await download.path())),hash(data),name)
  await action(p,'关闭').click()
}
const prepare=async({open,code,password,events,root},simulated=false)=>{
  const a=await open(1250,760),b=await open(1090,720)
  const done=[]
  if(simulated)for(const page of [a,b])done.push(await unavailableFileChannel(page,root,false,true))
  const sender=async()=>sign(a,'offer1',password,'电脑')
  const receiver=async()=>sign(b,'offer2',password,'平板')
  await sign(a,'offer1',password,'电脑',code)
  await ready(a.locator('.noPeers'))
  await sign(b,'offer2',password,'平板',await invite(a,'邀请新成员'))
  await ready(b.locator('.noPeers'))
  await pair(a,b);await enterFriend(a,'平板');await enterFriend(b,'电脑')
  const count=(method,path)=>events.filter(([m,u])=>m===method&&u.includes(path)).length
  const writes=()=>events.filter(([m,u])=>m==='POST'&&u==='/v1/messages').length
  events.length=0
  return {a,b,sender,receiver,count,writes,done}
}
let supported=false
await fixture(async ctx=>{
  supported=(await (await fetch(ctx.root+'/v1/health')).json()).transfer_offers===1
  if(!supported){console.log('Legacy core without file invitations');return}
  const {a,b,sender,receiver,count,writes}=await prepare(ctx)
  const pending=await post(a,'继续等待.bin',219000)
  await action(pending.view,'立即发送').waitFor()
  await a.reload()
  await sender();await enterFriend(a,'平板')
  await action(pending.view,'立即发送').waitFor()
  assert.equal(writes(),1)
  assert.equal(count('POST','/transfers'),0)
  if(!webkit){
    await action(card(b,pending.name),'接收').click()
    await receive(b,pending)
    await pending.view.filter({hasText:'对方已接收 · 已归档'}).waitFor(wait)
    assert.equal(count('GET','/chunks/'),0)
    assert.equal(count('GET','/direct'),2)
    assert.equal(writes(),1)
    console.log('PASS sender re-login, encrypted source restored without reposting, one-block verified direct transfer')
    ctx.stub.denyDirect=1
    const denied=await post(a,'停止读取.bin',80000)
    const before=count('POST','/offer/cloud')
    await action(card(b,denied.name),'接收').click()
    await b.locator('.jobs .errorText').filter({hasText:/授权|校验/}).waitFor(wait)
    assert.equal(count('POST','/offer/cloud'),before)
    await screenshot(b,'offer-source-refused')
    await action(b,'关闭').click()
    await action(card(b,denied.name),'拒绝').click()
    await denied.view.filter({hasText:'对方已拒绝'}).waitFor(wait)
    console.log('PASS sender-side authorization refusal stops transfer without switching to an archive')
  }else await action(card(b,pending.name),'拒绝').click()
  const paused=await post(a,'保留暂停状态.bin',97000)
  await action(paused.view,'立即发送').waitFor()
  await action(a,'传输记录').first().click()
  const job=a.locator('.job').filter({hasText:paused.name})
  await action(job,'暂停').click()
  await action(job,'继续传输').waitFor()
  await action(a,'关闭').click()
  const turning=await post(a,'途中下线.zip',938000)
  await action(turning.view,'立即发送').waitFor()
  // Observe a complete periodic presence probe. There is no timeout that
  // forces cloud while the peer remains online, even across an app reload.
  await a.reload();await sender();await enterFriend(a,'平板')
  await action(turning.view,'立即发送').waitFor()
  await paused.view.filter({hasText:'已暂停'}).waitFor()
  const sent=writes()
  await a.waitForResponse(r=>new URL(r.url()).pathname.endsWith('/'+turning.id+'/offer'),{timeout:15000})
  assert.equal(count('PUT','/'+turning.id+'/chunks/'),0)
  await action(b,'我的账号').click()
  await action(b,'退出登录').click();await action(b,'退出登录').click()
  await b.locator('.authForm').waitFor()
  await turning.view.filter({hasText:'已归档'}).waitFor(wait)
  assert.equal(count('PUT','/'+turning.id+'/chunks/'),1)
  const offline=await post(a,'离线收件.bin',127000)
  await offline.view.filter({hasText:'已归档'}).waitFor(wait)
  assert.equal(count('PUT','/'+offline.id+'/chunks/'),1)
  assert.equal(writes(),sent+1)
  assert.equal(count('PUT','/'+paused.id+'/chunks/'),0)
  assert.equal(count('POST','/'+paused.id+'/offer/cloud'),0)
  await receiver();await enterFriend(b,'电脑')
  await action(card(b,turning.name),'下载').waitFor(wait)
  await action(card(b,offline.name),'下载').waitFor(wait)
  assert.equal(count('GET','/chunks/'),0)
  assert.equal(count('POST','/'+offline.id+'/offer/accept'),0)
  await screenshot(b,'offer-offline-inbox')
  await action(card(b,turning.name),'下载').click();await receive(b,turning)
  await action(card(b,offline.name),'下载').click();await receive(b,offline)
  assert.equal(count('POST','/'+turning.id+'/offer/accept'),1)
  assert.equal(count('POST','/'+offline.id+'/offer/accept'),1)
  assert.equal(count('GET','/chunks/'),2)
  await action(a,'传输记录').first().click()
  await action(job,'取消传输').click()
  await action(a,'取消传输').click()
  await card(b,paused.name).filter({hasText:'发送已取消'}).waitFor(wait)
  assert.equal(count('PUT','/'+paused.id+'/chunks/'),0)
  console.log('PASS online wait, offline during wait + initial offline auto archive, recipient login no GET before click, pause persisted and cancellation stopped file')
})
if(supported){
  process.env.PADESK_QA_BLOCK_SW='1'
  await fixture(async ctx=>{
    const {a,b,count,writes,done}=await prepare(ctx,true)
    try{
      for(const [name,size] of [['签收图.png',219000],['原始资料.zip',938000]]){
        const item=await post(a,name,size)
        const row=card(b,name)
        await action(row,'接收').waitFor()
        assert.equal(count('PUT','/'+item.id+'/fallback'),0)
        assert.equal(count('GET','/'+item.id+'/fallback'),0)
        await action(row,'接收').click()
        await receive(b,item)
        await item.view.filter({hasText:'对方已接收 · 已归档'}).waitFor(wait)
        assert.equal(count('POST','/'+item.id+'/offer/cloud'),1)
        assert.equal(count('PUT','/'+item.id+'/fallback'),1)
        assert.equal(count('GET','/'+item.id+'/fallback'),1)
      }
      assert.equal(writes(),2)
      const queued=await post(a,'大文件不拆分.bin',2000001)
      await action(queued.view,'立即发送').click()
      await queued.view.filter({hasText:'排队'}).waitFor(wait)
      assert.equal(count('PUT','/'+queued.id+'/fallback'),0)
      assert.equal(count('GET','/'+queued.id+'/fallback'),0)
      assert.equal(count('POST','/'+queued.id+'/offer/accept'),0)
      await screenshot(a,'offer-large-queued')
      await action(a,'传输记录').first().click()
      const row=a.locator('.job').filter({hasText:queued.name})
      await action(row,'暂停').click()
      await row.filter({hasText:'已暂停'}).waitFor()
      assert.equal(count('GET','/chunks/')+count('PUT','/chunks/'),0)
      assert.equal(count('POST','/sessions'),0)
      assert.equal(writes(),3)
      console.log('PASS unavailable RTC, accepted 219 KB + 938 KB encrypted whole-file fallback, over-limit queue, no ordinary HTTPS chunks')
    }finally{for(const close of done)await close()}
  })
}
