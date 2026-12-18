// Optional two-binary migration. The service and encrypted browser profile are
// created at run time, on the same random loopback origin, then removed.
import {randomUUID} from 'node:crypto'
import assert from 'node:assert/strict'
import {action,fixture,sign} from './fixture.mjs'
import {approveDevice,enterFriend,friendRow,invite,pair,ready} from './friend-navigation.mjs'

const upgradeFrom=process.env.PACORE_TEST_LEGACY_BIN
assert(upgradeFrom&&!process.env.PADESK_QA_MODE)
const user='legacytest',name='主窗口',friend='legacyfriend',device='好友主机'
const drafts='仅本机草稿 '+randomUUID(),queued='未发送 '+randomUUID()
const messages=Array.from({length:52},(_,i)=>'旧服务记录 '+i+' '+randomUUID())
const send=async(p,text)=>{
  await p.locator('.composerText').fill(text)
  await action(p,'发送').click()
}
await fixture(async({open,code,password,events,stub,upgrade,root})=>{
  const [a,b]=await Promise.all([open(),open()])
  const original=await (await fetch(root+'/v1/health')).json()
  assert(!original.opaque&&!original.history_sync)
  await sign(a,user,password,name,code)
  await ready(a.locator('.noPeers'))
  await sign(b,friend,password,device,await invite(a,'邀请新成员'))
  await ready(b.locator('.noPeers'))
  await pair(a,b);await enterFriend(a,device)
  for(const text of messages){
    await send(a,text)
    await a.locator('.history [data-mid]').filter({hasText:text}).waitFor()
  }
  const recent=await a.locator('.history [data-mid]').evaluateAll(list=>list.slice(-4).map(row=>row.dataset.mid))
  const [expired,missing,damaged,mismatch]=recent
  await a.locator('[data-mid="'+missing+'"]').getByRole('button',{name:'消息选项'}).click()
  await action(a,'从本机移除').click()
  await a.locator('[data-mid="'+missing+'"]').waitFor({state:'hidden'})
  stub.failMessage=true
  await send(a,queued)
  await action(a,'重试').waitFor()
  await a.locator('.composerText').fill(drafts)
  await a.waitForTimeout(380)
  await Promise.all([a.reload(),b.reload()])
  await upgrade()
  const modern=await (await fetch(root+'/v1/health')).json()
  assert.equal(modern.opaque,1);assert.equal(modern.history_sync,1)
  events.length=0
  let leaks=false,started=0,records=0,batches=0
  const migrated=new Set()
  // Exercise the 30-day retirement path on this temporary service only. The
  // real endpoint still checks every submitted envelope and owner.
  const pending='**/v1/history/pending?*'
  await a.route(pending,async route=>{
    const response=await route.fetch()
    const page=await response.json()
    for(const m of page.messages){
      if([expired,missing,mismatch].includes(m.id)){
        m.body='';m.delivery_expired=true
        if(m.id===mismatch)m.created_at+=1
      }else if(m.id===damaged)m.body='invalid-envelope'
    }
    await route.fulfill({response,json:page})
  })
  for(const p of [a,b])p.on('request',r=>{
    if(r.method()!=='POST')return
    const path=new URL(r.url()).pathname
    if(!path.startsWith('/v1/'))return
    const body=r.postData()||''
    if(body.includes(password)||body.includes(queued)||body.includes(drafts)||messages.some(text=>body.includes(text)))leaks=true
    if(path==='/v1/auth/opaque/start'){
      const data=r.postDataJSON()
      if(data.request.login&&data.request.registration)started++
    }
    if(path==='/v1/history/batch'){
      const list=r.postDataJSON().entries
      assert(list.length>0&&list.length<=48&&body.length<8388608)
      for(const x of list)migrated.add(x.id)
      batches++;records+=list.length
    }
  })
  await sign(a,user,password,name)
  await ready(friendRow(a))
  for(let i=0;i<100&&records<messages.length-3;i++)await a.waitForTimeout(180)
  assert.equal(migrated.size,messages.length-3)
  assert(migrated.has(expired)&&![missing,damaged,mismatch].some(id=>migrated.has(id)))
  await action(a,'云盘').click();await action(a,'聊天记录').click()
  await a.locator('.syncStatus').filter({hasText:/原设备缺少 1 条本机记录.*2 条记录未通过验证/}).waitFor()
  await a.unroute(pending)
  await action(a,'立即同步').click()
  for(let i=0;i<60&&migrated.size<messages.length;i++)await a.waitForTimeout(180)
  assert.equal(migrated.size,messages.length)
  assert(records>=messages.length&&batches>=4,'Bounded background migration did not complete')
  await action(a,'关闭').click()
  console.log('PASS retired device packet restored from verified local record, missing/damaged/mismatched rows counted and skipped, retry completed')
  assert(!events.some(([m,u])=>m==='POST'&&['/v1/messages','/v1/messages/read','/v1/auth/login'].includes(u)))
  assert(!events.some(([m,u])=>m==='GET'&&u==='/v1/history/index'),'Background migration opened a chat')
  await enterFriend(a,device)
  await a.locator('.history [data-mid]').filter({hasText:messages.at(-1)}).waitFor()
  await a.locator('.history .outbox').filter({hasText:queued}).waitFor()
  assert.equal(await a.locator('.composerText').inputValue(),drafts)
  await sign(b,friend,password,device)
  await ready(friendRow(b))
  assert.equal(started,2)
  assert(!leaks)
  const c=await open()
  await sign(c,user,password,'升级后新窗口')
  await approveDevice(a,c,'升级后新窗口')
  await enterFriend(c,device)
  await c.locator('.history [data-mid]').filter({hasText:messages.at(-1)}).waitFor()
  assert.equal(await c.locator('.history [data-mid]').count(),40)
  await action(c,'加载更早消息').click()
  await c.locator('.history [data-mid]').filter({hasText:messages[0]}).waitFor()
  assert.equal(await c.locator('.history [data-mid]').count(),52)
  assert.equal(await c.locator('.history .outbox').count(),0)
  assert.equal(await c.locator('.composerText').inputValue(),'')
  await a.reload();await sign(a,user,password,name)
  assert.equal(started,2,'One-time migration was repeated')
  assert(!events.some(([m,u])=>m==='POST'&&['/v1/messages','/v1/auth/login'].includes(u)))
  assert(!leaks)
  console.log('PASS in-place transition from legacy PaCore, two original passwords migrated once, 52 rows backfilled in bounded encrypted batches, drafts and outbox stayed local')
// WebKit may otherwise let the service worker bypass the synthetic retired
// envelopes above and silently exercise the healthy path for all 52 records.
},{upgradeFrom,intercept:true})
