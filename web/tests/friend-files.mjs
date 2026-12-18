// All files are inert buffers. No executable is read, downloaded or launched.
// Both accounts belong to this disposable loopback fixture only.
import assert from 'node:assert/strict'
import {action,archiveFixture as fixture,screenshot,sign} from './fixture.mjs'
import {unavailableFileChannel} from './simulated-https.mjs'
import {ready,enterFriend as friend} from './friend-navigation.mjs'

assert(!process.env.PADESK_QA_MODE,'Only isolated loopback fixtures are supported')
process.env.PADESK_QA_BLOCK_SW='1'
const user='qa-friend-sender',sender='书房电脑',target='好友手机'
const sample='给好友的本机测试文件-2026-12-18-完整文件名-归档未完成.exe'
const size=1250000
const pending=p=>p.locator('.history .pendingFile[data-pending-file]')
const messages=p=>p.locator('.history [data-mid] [data-file]')
const close=p=>action(p,'关闭').click()
async function pair({open,code,password,root},simulate){
  const a=await open(),b=await open(390,844,true)
  const finish=simulate?await unavailableFileChannel(a,root):undefined
  const invite=async name=>{
    await a.locator('.top [aria-label="添加设备或好友"]').click()
    await action(a,name).click()
    const code=await a.locator('dialog[open] code').textContent()
    await close(a)
    return code
  }
  await sign(a,user,password,sender,code)
  await ready(a.locator('.noPeers'))
  await sign(b,'qa-friend-recipient',password,target,await invite('邀请新成员'))
  await ready(b.locator('.noPeers'))
  const link=await invite('生成好友码')
  await b.locator('.top [aria-label="添加设备或好友"]').click()
  await b.getByLabel('好友码',{exact:true}).fill(link)
  await action(b,'添加好友').click()
  await friend(a,target)
  await friend(b,sender)
  const starts=[],sends=[]
  a.on('request',r=>{
    if(r.method()!=='POST')return
    const path=new URL(r.url()).pathname
    if(path!=='/v1/transfers'&&path!=='/v1/messages')return
    const {id,to,transfer_id}=r.postDataJSON()
    if(path==='/v1/transfers')starts.push({id,to})
    else if(transfer_id)sends.push({id,to,transfer_id})
  })
  return {a,b,starts,sends,finish}
}
async function send(p,name){
  const [picker]=await Promise.all([p.waitForEvent('filechooser'),action(p,'添加文件').click()])
  await picker.setFiles({name,mimeType:'application/octet-stream',buffer:Buffer.alloc(size,0x31)})
  const draft=p.locator('.draftShelf')
  await draft.waitFor()
  assert((await draft.getAttribute('aria-label')).includes(target)&&(await draft.textContent()).includes(name),'missing recipient or filename before send')
  await action(p,'发送').click()
  await p.locator('dialog[open]').waitFor({state:'hidden'})
}
async function narrow(p){
  const shifted=[]
  for(const [width,height] of [[390,844],[360,480],[360,294],[320,294]]){
    await p.locator('.history').evaluate(el=>{el.scrollTop=el.scrollHeight})
    await p.evaluate(()=>new Promise(done=>requestAnimationFrame(()=>requestAnimationFrame(done))))
    await p.setViewportSize({width,height})
    await p.evaluate(()=>new Promise(done=>requestAnimationFrame(()=>requestAnimationFrame(done))))
    const end=await p.locator('.history').evaluate(el=>el.scrollHeight-el.clientHeight-el.scrollTop)
    if(end>2){
      shifted.push({width,height,offset:end})
      await screenshot(p,'friend-shift-'+width+'x'+height)
    }
    await p.locator('.history').evaluate(el=>{el.scrollTop=0})
    await p.locator('.pendingCount').click()
    await p.evaluate(()=>new Promise(done=>requestAnimationFrame(()=>requestAnimationFrame(done))))
    const issues=await pending(p).evaluate(card=>{
      const errors=[],history=card.closest('.history').getBoundingClientRect()
      if(document.documentElement.scrollWidth>innerWidth+1)errors.push('document overflow')
      if(card.scrollWidth>card.clientWidth+1)errors.push('card width')
      for(const node of [card,...card.querySelectorAll('button')]){
        const r=node.getBoundingClientRect(),label=node.ariaLabel||'card'
        if(!r.width||!r.height||r.left<history.left-1||r.right>history.right+1)errors.push(label+' width')
        if(node!==card&&(r.top<history.top-1||r.bottom>history.bottom+1||
            !node.contains(document.elementFromPoint(r.x+r.width/2,r.y+r.height/2))))errors.push(label+' blocked')
        const icon=node===card?null:node.querySelector('svg')?.getBoundingClientRect()
        if(icon&&(icon.width<14||icon.height<14||icon.left<r.left-1||icon.right>r.right+1||icon.top<r.top-1||icon.bottom>r.bottom+1))errors.push(label+' clipped')
      }
      return errors
    })
    await screenshot(p,'friend-file-'+width+'x'+height)
    assert.deepEqual(issues,[],JSON.stringify({width,height,issues}))
  }
  return shifted
}
let shiftedOnResize=[]
await fixture(async ctx=>{
  const {a,b,starts,sends,finish}=await pair(ctx,true)
  const {events,password}=ctx
  const text='文件通道断开时，文字仍可正常送达'
  await a.locator('.composerText').fill(text)
  await action(a,'发送').click()
  await b.locator('.history').getByText(text,{exact:true}).waitFor()
  await send(a,sample)
  const card=pending(a),retry=action(a,'重试发送'),details=action(a,'查看传输详情')
  await retry.waitFor()
  assert.equal(starts.length,1)
  const {id}=starts[0]
  const verify=async()=>{
    assert.equal(await card.count(),1)
    assert.equal(await card.getAttribute('data-pending-file'),id)
    assert((await card.textContent()).includes(sample),'local card lost filename')
    assert.match(await card.locator('.pendingTop .muted').innerText(),/1\.3 MB.*EXE/)
    assert.equal(await card.locator('xpath=ancestor-or-self::*[@data-mid]').count(),0)
    assert.equal(await messages(a).count(),0)
    assert.equal(await messages(b).count(),0)
    assert.equal(await pending(b).count(),0)
    assert.equal(await a.locator('dialog[open]').count(),0)
    assert.equal(sends.length,0,'an unarchived attachment became a message')
    assert(starts.every(t=>t.id===id&&t.to===starts[0].to),'retry allocated another transfer or changed recipient')
  }
  await verify()
  assert.match(await card.textContent(),/未发送.*文件通道连接失败/s)
  assert(!/消息已发送|已归档|已送达|100%/.test(await card.textContent()))
  assert(await a.evaluate(()=>window.attempts>0),'file connection was never attempted')
  const draft='保留这条未发送的文字'
  await a.locator('.composerText').fill(draft)
  shiftedOnResize=await narrow(a)
  assert.equal(await a.locator('.composerText').inputValue(),draft)
  await a.setViewportSize({width:360,height:480})
  await details.click()
  const job=a.locator('dialog[open] .jobs .job')
  await job.locator('.errorText').waitFor()
  assert.equal(await job.count(),1)
  assert.equal(await job.locator('bdi').innerText(),'.exe')
  assert.match(await job.textContent(),/未发送.*文件通道连接失败/s)
  assert(await action(a,'继续传输').isEnabled())
  await screenshot(a,'friend-file-transfer-error')
  const drive=a.waitForResponse(r=>new URL(r.url()).pathname==='/v1/drive'&&r.ok())
  await a.locator('dialog[open] .segmented').getByRole('button',{name:'云盘'}).click()
  const page=await (await drive).json()
  assert.equal(page.used_bytes,page.chat_bytes??0)
  if(page.history_sync)assert.equal(page.chat_count,1,'Only the delivered text can be billed to chat history')
  assert.equal(page.reserved_bytes,size)
  assert.equal(page.available_bytes,(page.file_quota_bytes??page.quota_bytes)-size)
  assert.deepEqual(page.items.map(t=>[t.id,t.state]),[[id,'uploading']])
  const row=a.locator('dialog[open] .driveRow[data-state=uploading]')
  await row.waitFor()
  assert.equal(await row.locator('bdi').innerText(),'.exe')
  assert.match(await row.textContent(),/未完成.*不可下载/s)
  assert(await row.getByRole('button',{name:/下载/}).isDisabled())
  assert.match(await a.locator('.driveSummary .quota').textContent(),/已用.*0 B.*上传预留.*可用/s)
  await screenshot(a,'friend-file-reservation')
  await close(a)
  await verify()
  assert.equal(await a.locator('.composerText').inputValue(),draft)
  await a.reload()
  await sign(a,user,password,sender)
  await friend(a,target)
  await retry.waitFor()
  await verify()
  assert.equal(await a.locator('.composerText').inputValue(),draft)
  const attempts=await a.evaluate(()=>window.attempts)
  await retry.click()
  await a.waitForFunction(n=>window.attempts>n,attempts)
  await retry.waitFor()
  await verify()
  assert.match(await card.textContent(),/未发送.*文件通道连接失败/s)
  // An indefinitely pending offer must be pausable without waiting for the
  // network or constructing any real RTCPeerConnection.
  await a.evaluate(()=>{
    window.RTCPeerConnection=class {
      createDataChannel(){return {readyState:'connecting',close(){}}}
      createOffer(){window.heldOffer=true;return new Promise(()=>{})}
      close(){window.closedOffer=true}
    }
  })
  await retry.click()
  await a.waitForFunction(()=>window.heldOffer)
  await card.locator('.pendingStatus').filter({hasText:'正在连接文件通道'}).waitFor()
  const progress=card.locator('progress')
  assert(await progress.isVisible())
  assert.equal(await progress.getAttribute('value'),null,'connection handshake must be indeterminate')
  await screenshot(a,'friend-file-connecting')
  await details.click()
  const pause=action(a,'暂停')
  await pause.focus()
  await a.keyboard.press('Enter')
  await action(a,'继续传输').waitFor({timeout:3500})
  assert.equal(await a.evaluate(()=>window.closedOffer),true)
  assert.equal(await action(a,'继续传输').evaluate(n=>document.activeElement===n),true,'pause lost keyboard focus')
  await action(a,'取消传输').click()
  await action(a,'取消').click()
  await verify()
  assert.equal(events.filter(([m,path])=>m==='DELETE'&&path==='/v1/transfers/'+id).length,0)
  await details.click()
  await action(a,'取消传输').click()
  await action(a,'取消传输').click()
  await card.waitFor({state:'hidden'})
  assert.equal(await a.locator('.pendingCount:visible').count(),0)
  assert.equal(await a.locator('.composerText').inputValue(),draft)
  assert.equal(events.filter(([m,path])=>m==='DELETE'&&path==='/v1/transfers/'+id).length,1)
  await a.setViewportSize({width:1100,height:760})
  const cleared=a.waitForResponse(r=>new URL(r.url()).pathname==='/v1/drive'&&r.ok())
  await action(a,'云盘').click()
  const empty=await (await cleared).json()
  assert.equal(empty.used_bytes,empty.chat_bytes??0)
  assert.equal(empty.reserved_bytes,0)
  assert.equal(empty.available_bytes,empty.file_quota_bytes??empty.quota_bytes)
  assert.deepEqual(empty.items,[])
  assert.equal(sends.length,0)
  assert.equal(await messages(b).count(),0)
  assert(!events.some(([m,path])=>m==='PUT'||path.includes('/chunks/')||path.endsWith('/commit')),'non-local HTTP file fallback or premature commit')
  await finish()
  console.log('PASS HTTPS text with blocked file channel, one unsent .exe card, narrow viewports, reload, retry, pause and release of reservation')
})

// Here the loopback archive is reachable. Isolate a rejected message POST
// from a successful POST whose response never reaches the sender.
await fixture(async ctx=>{
  const {a,b,starts,sends}=await pair(ctx,false)
  const {stub,events,password,root}=ctx
  const posted=messages(a),arrived=messages(b),retry=action(a,'重试发送')
  const match=async(name,id)=>{
    const mine=posted.filter({hasText:name}),theirs=arrived.filter({hasText:name})
    await mine.waitFor()
    await theirs.waitFor()
    await pending(a).waitFor({state:'hidden'})
    assert.equal(await mine.count(),1)
    assert.equal(await theirs.count(),1)
    assert.equal(await mine.getAttribute('data-file'),id)
    assert.equal(await theirs.getAttribute('data-file'),id)
    assert.equal(await a.locator('.pendingCount:visible').count(),0)
  }
  const retrySample='测试文件-归档完成后发送失败.exe'
  const ackSample='测试文件-发送确认丢失.exe'
  stub.failMessage=true
  await send(a,retrySample)
  await retry.waitFor()
  assert.match(await pending(a).textContent(),/已归档.*发送结果待确认/s)
  assert.equal(await posted.count(),0)
  assert.equal(await arrived.count(),0)
  assert.equal(sends.length,1)
  assert.equal(starts.length,1)
  const [first]=starts
  await screenshot(a,'friend-file-archived-unsent')
  await a.reload()
  await sign(a,user,password,sender)
  await friend(a,target)
  await retry.waitFor()
  assert.equal(sends.length,1,'reloading must not post a message')
  assert.equal(await pending(a).getAttribute('data-pending-file'),first.id)
  await retry.click()
  await match(retrySample,first.id)
  assert.equal(sends.length,2,'expected one failed attempt and one manual retry')
  assert.deepEqual(sends[1],sends[0],'retry changed message UUID, recipient or transfer')
  assert(starts.every(t=>t.id===first.id&&t.to===first.to))
  assert.equal(events.filter(([m,path])=>m==='PUT'&&path.includes('/chunks/')).length,1)
  assert.equal(events.filter(([m,path])=>m==='POST'&&path.endsWith('/commit')).length,1)
  await action(a,'传输记录').first().click()
  const done=a.locator('.jobs .job').filter({hasText:retrySample})
  await done.locator('.jobText').filter({hasText:'消息已发送'}).waitFor()
  assert.equal(await done.count(),1)
  await close(a)
  console.log('PASS archived file with failed message, manual retry retained UUID, one uploaded block and one friend receipt')

  assert.match(root,/^http:\/\/127\.0\.0\.1:\d+$/)
  let dropped=0
  await a.route(root+'/v1/messages',async route=>{
    if(route.request().method()!=='POST')return route.continue()
    const response=await route.fetch({maxRedirects:0})
    assert(response.ok(),'fixture must accept the write before dropping its reply')
    dropped++
    await route.abort('failed')
  },{times:1})
  await send(a,ackSample)
  await arrived.filter({hasText:ackSample}).waitFor()
  const second=starts.at(-1)
  assert.notEqual(second.id,first.id)
  await match(ackSample,second.id)
  assert.equal(dropped,1)
  assert.equal(sends.filter(t=>t.transfer_id===second.id).length,1,'lost acknowledgement led to a duplicate message POST')
  await a.reload()
  await sign(a,user,password,sender)
  await friend(a,target)
  await match(retrySample,first.id)
  await match(ackSample,second.id)
  assert.equal(await posted.count(),2)
  assert.equal(await arrived.count(),2)
  assert.equal(sends.length,3)
  assert.equal(events.filter(([m,path])=>m==='PUT'&&path.includes('/chunks/')).length,2)
  await screenshot(a,'friend-file-two-confirmed')
  console.log('PASS lost successful acknowledgement, no duplicate POST, two distinct confirmed files after reload')
})
assert.deepEqual(shiftedOnResize,[],'conversation pinned at the end before resizing should remain pinned')
