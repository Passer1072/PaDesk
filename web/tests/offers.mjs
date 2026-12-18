import assert from 'node:assert/strict'
import fs from 'node:fs/promises'
import {randomBytes,createHash} from 'node:crypto'
import {action,fixture,sign,screenshot} from './fixture.mjs'
import {invite,ready,pair,enterFriend} from './friend-navigation.mjs'

assert(!process.env.PADESK_QA_MODE)
const webkit=process.env.PADESK_TEST_BROWSER==='webkit'
const hash=data=>createHash('sha256').update(data).digest('hex')
const wait={timeout:23000}
const post=async(p,name,data)=>{
  const [chooser]=await Promise.all([p.waitForEvent('filechooser'),action(p,'添加文件').click()])
  await chooser.setFiles({name,mimeType:'application/octet-stream',buffer:data})
  await action(p,'发送').click()
}
const card=(p,name)=>p.locator('.history .bubble.hasFile').filter({hasText:name})
const save=async(p,original)=>{
  const link=p.getByRole('link',{name:'保存文件'})
  await link.waitFor(wait)
  const [download]=await Promise.all([p.waitForEvent('download'),link.click()])
  assert.equal(hash(await fs.readFile(await download.path())),hash(original))
  await action(p,'关闭').click()
}
const progress=async(p,label)=>{
  if(process.env.PADESK_QA_OFFERS!=='1')return
  console.log(label,(await p.locator('.history .hasFile,.history .pendingBody,dialog[open] .jobs,.toast').allTextContents()).join(' / '))
}
await fixture(async({open,code,password,events,root})=>{
  if((await (await fetch(root+'/v1/health')).json()).transfer_offers!==1){
    console.log('Legacy core without file invitations');return
  }
  const a=await open(),b=await open(360,480,true)
  const posts=[],signals=[]
  const count=(method,part)=>events.filter(([m,path])=>m===method&&path.includes(part)).length
  for(const p of [a,b]){
    p.on('request',r=>{
      const path=new URL(r.url()).pathname
      if(r.method()!=='POST')return
      if(path==='/v1/messages')posts.push(r.postDataJSON())
      if(path==='/v1/sessions'&&r.postDataJSON().kind==='files')signals.push(r.postDataJSON().transfer_id)
    })
    if(process.env.PADESK_QA_OFFERS==='1')p.on('response',r=>{
      const path=new URL(r.url()).pathname.replace(/[0-9a-f-]{34,}/gi,'…')
      if(path.includes('/transfers')||path.includes('/sessions')||!r.ok())console.log(p===a?'A':'B',r.request().method(),path,r.status())
    })
  }
  await sign(a,'offer-sender',password,'书房电脑',code)
  await ready(a.locator('.noPeers'))
  await sign(b,'offer-friend',password,'好友手机',await invite(a,'邀请新成员'))
  await ready(b.locator('.noPeers'))
  await pair(a,b)
  await enterFriend(a,'好友手机')
  await enterFriend(b,'书房电脑')
  await Promise.all([a,b].map(p=>p.locator('.toast').waitFor({state:'hidden'})))
  const run=async(name,size,mode)=>{
    const data=randomBytes(size),before=posts.length,first=signals.length
    events.length=0
    await post(a,name,data)
    const sender=card(a,name),receiver=card(b,name)
    await sender.waitFor(wait)
    await receiver.waitFor(wait)
    await progress(a,'offered');await progress(b,'invite')
    const id=await sender.locator('.fileCard').getAttribute('data-file')
    assert.equal(posts.length,before+1)
    assert.equal(posts.at(-1).offer_size,size)
    assert.equal(posts.at(-1).offer_direct,true)
    assert.equal(posts.at(-1).transfer_id,id)
    assert(!JSON.stringify(posts.at(-1)).includes(name))
    assert.equal(signals.length,first)
    assert.equal(count('POST','/v1/transfers'),0)
    assert.equal(count('GET','/chunks/'),0)
    assert.equal(count('PUT','/chunks/'),0)
    await action(receiver,'接收').waitFor()
    if(mode==='rtc'||mode==='fallback'){
      await screenshot(a,'offer-waiting-desktop')
      await screenshot(b,'offer-incoming-phone')
    }
    if(mode==='decline'){
      await action(receiver,'拒绝').click()
      await sender.filter({hasText:'对方已拒绝'}).waitFor(wait)
      assert.equal(count('POST','/offer/decline'),1)
      assert.equal(signals.length,first)
      assert.equal(count('GET','/chunks/')+count('PUT','/chunks/'),0)
      console.log('PASS declined, no bytes or negotiation')
      return
    }
    if(mode==='now'){
      await action(sender,'立即发送').click()
      await action(receiver,'下载').waitFor(wait)
      assert.equal(count('GET','/chunks/'),0)
      assert.equal(count('POST','/offer/accept'),0)
      assert.equal(count('PUT','/chunks/'),1)
      await screenshot(b,'offer-cloud-download')
      await action(receiver,'下载').click()
    }else {
      if(mode==='direct-only'){
        assert.equal(await action(sender,'立即发送').count(),0)
        assert.match(await sender.textContent(),/仅直连/)
      }
      await action(receiver,'接收').click()
    }
    try{
      await save(b,data)
      await sender.filter({hasText:mode==='direct-only'?'对方已接收 · 仅直连':'对方已接收 · 已归档'}).waitFor(wait)
    }catch(e){await progress(a,'sender');await progress(b,'receiver');throw e}
    assert.equal(posts.length,before+1)
    assert.equal(count('POST','/offer/accept'),1)
    assert.equal(count('POST','/offer/received'),1)
    if(mode==='rtc'||mode==='direct-only'){
      assert(signals.length-first>=2)
      assert(signals.slice(first).every(x=>x===id))
      assert(count('GET','/direct')>=1+Math.ceil(size/4194304))
      assert.equal(count('GET','/chunks/'),0)
    }else{
      assert.equal(signals.length,first)
      assert.equal(count('GET','/chunks/'),Math.ceil(size/4194304))
    }
    if(mode==='direct-only'){
      assert.equal(count('POST','/offer/cloud'),0)
      assert.equal(count('PUT','/chunks/'),0)
    }else{
      assert.equal(count('POST','/offer/cloud'),1)
      assert.equal(count('PUT','/chunks/'),Math.ceil(size/4194304))
      assert.equal(count('POST','/commit'),1)
    }
    console.log('PASS',mode,size,'verified, explicit consent, single message and scope',signals.length-first,'signal frames')
  }
  await run('夜航设计稿.png',219000,webkit?'fallback':'rtc')
  await run('旅途资料.zip',938000,'now')
  await run('暂不接收.bin',64000,'decline')
  await run('空白文档.txt',0,'empty')
  if(!webkit)await run('仅直连的原件.bin',5*1000*1000,'direct-only')
},{quota:8000000})
