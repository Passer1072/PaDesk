// Four isolated browser profiles. A2 is approved before the friendship, B2
// afterwards. All names, messages and file bytes are generated for this run.
import assert from 'node:assert/strict'
import {readFile} from 'node:fs/promises'
import {action,fixture,screenshot,sign} from './fixture.mjs'
import {accountSync,approveDevice,checkRoom,chooseDevice,deviceList,enterFriend,friendDevices,friendRow,isDeviceList,manageFriend,ready,setExpanded} from './friend-navigation.mjs'

assert(!process.env.PADESK_QA_MODE,'Account sync checks require a local isolated fixture')
const account='sync-home',other='sync-travel'
const a1='书房电脑',a2='客厅电脑',b1='出行手机',b2='旅行平板'
const alias='小周 · 旅行照片',note='只在书房的草稿',secondNote='客厅给手机的草稿'
const firstText='只发给出行手机',secondText='只发给旅行平板'
const room=p=>p.locator('.workspace.inRoom')
const input=p=>p.locator('.composerText')
const history=(p,text)=>p.locator('.history').getByText(text,{exact:true})
const linked=(p,n)=>friendRow(p).getByText(n+' 台设备',{exact:true})
const child=(p,name)=>friendDevices(p).filter({hasText:name})
const pinned=(p,name)=>child(p,name).locator('.peerName svg')
const noModal=p=>p.locator('dialog[open]').waitFor({state:'hidden'})
async function invite(p,kind){
  await p.locator('.top [aria-label="添加设备或好友"]').click()
  await action(p,kind).click()
  const token=await p.locator('dialog[open] code').textContent()
  await action(p,'关闭').click()
  return token
}
async function pair(a,b){
  const link=await invite(a,'生成好友码')
  await b.locator('.top [aria-label="添加设备或好友"]').click()
  await b.getByLabel('好友码',{exact:true}).fill(link)
  await action(b,'添加好友').click()
  await noModal(b)
  await ready(friendRow(b))
}
async function wide(p){
  await action(p,'外观').click()
  await action(p,'设备列表').click()
  await action(p,'关闭').click()
}
async function send(p,to,text){
  await input(p).fill(text)
  await action(p,'发送').click()
  await history(p,text).waitFor()
  await history(to,text).waitFor()
}
async function consent(p){
  await action(p,'更多操作').click()
  await action(p,'允许共享直连地址').click()
  await action(p,'允许').click()
  await noModal(p)
}
async function accountHistory(p,id,select,expected){
  const [res]=await Promise.all([
    p.waitForResponse(r=>{
      const url=new URL(r.url())
      return r.request().method()==='GET'&&url.pathname===(expected?'/v1/history/index':'/v1/messages')&&url.searchParams.get('peer')===id
    }),select()
  ])
  assert(res.ok())
  assert.equal((await res.json()).messages.length,expected?1:0,'Unexpected cross-device history')
  if(expected)await history(p,expected).waitFor()
  assert.equal(await p.locator('.history [data-mid]').count(),expected?1:0)
  assert.equal(await input(p).inputValue(),'','Draft copied from another device')
}
// Wait for the UI's regular device refresh triggered by a remote change.
// No explicit refresh click is allowed during this portion of the test.
async function sharedChoice(actor,observer,target,select){
  const [saved]=await Promise.all([
    actor.waitForResponse(r=>r.request().method()==='POST'&&new URL(r.url()).pathname==='/v1/friends/'+target.user_id+'/last-device'&&r.request().postDataJSON().device_id===target.id),
    observer.waitForResponse(async r=>{
      if(!isDeviceList(r))return false
      const {devices}=await r.json()
      return devices.some(d=>d.id===target.id&&d.friend_last===true)
    }),
    select()
  ])
  assert(saved.ok())
}
async function snapshot(p,local,expected,last,direct){
  const devices=await deviceList(p)
  assert(accountSync(devices))
  const self=devices.find(d=>d.name===local)
  assert(self&&self.status==='active')
  const friends=[]
  for(const d of devices){
    const friend=d.user_id!==self.user_id
    assert.equal(d.account_friend,friend,d.name+' account scope')
    if(!friend){assert(!d.friend_last);continue}
    assert.equal(d.status,'active')
    assert.equal(d.friend_last,d.name===last,d.name+' last device')
    assert.equal(d.direct_allowed,d.name===direct,d.name+' consent')
    assert.equal(d.direct_requested,d.name===direct,d.name+' direct request')
    friends.push(d)
  }
  assert.deepEqual(friends.map(d=>d.name).sort(),[...expected].sort())
  return Object.fromEntries(friends.map(d=>[d.name,d]))
}
async function attachment(from,to,expected){
  const name='行程核对.bin',data=Buffer.from('PaDesk local sync fixture · once')
  const [picker]=await Promise.all([from.waitForEvent('filechooser'),action(from,'添加文件').click()])
  await picker.setFiles({name,mimeType:'application/octet-stream',buffer:data})
  const [start]=await Promise.all([
    from.waitForResponse(r=>r.request().method()==='POST'&&
      (new URL(r.url()).pathname==='/v1/transfers'||new URL(r.url()).pathname==='/v1/messages'&&r.request().postDataJSON().offer_direct===true)),
    action(from,'发送').click()
  ])
  assert(start.ok())
  assert.equal(start.request().postDataJSON().to,expected)
  await from.locator('.history [data-mid] [data-file]').filter({hasText:name}).waitFor()
  await to.locator('.history .fileCard').filter({hasText:name}).click()
  const [download]=await Promise.all([to.waitForEvent('download'),to.getByRole('link',{name:'保存文件'}).click()])
  assert.deepEqual(await readFile(await download.path()),data)
  if(await to.locator('dialog[open]').count())await action(to,'关闭').click()
}
await fixture(async({open,root,code,password,events,errors})=>{
  const mirrored=(await (await fetch(root+'/v1/health')).json()).history_sync===1
  const [A1,A2,B1,B2]=await Promise.all([open(),open(1070,680),open(390,844,true),open(360,640,true)])
  const posts=part=>events.filter(([method,path])=>method==='POST'&&path.endsWith(part)).length
  await sign(A1,account,password,a1,code)
  await ready(A1.locator('.noPeers'))
  await wide(A1)
  const synced=accountSync(await deviceList(A1))
  await sign(A2,account,password,a2)
  await approveDevice(A1,A2,a2)
  await wide(A2)
  await sign(B1,other,password,b1,await invite(A1,'邀请新成员'))
  await ready(B1.locator('.noPeers'))
  assert.equal(await friendRow(A1).count()+await friendRow(A2).count(),0,'Membership must not create a contact')
  await pair(A1,B1)
  await ready(linked(A1,1))
  if(!synced){
    // A legacy service must still work without writing account preferences
    // or assuming that the other two devices inherited a private link.
    await ready(linked(B1,1))
    await sign(B2,other,password,b2)
    await approveDevice(B1,B2,b2)
    for(const [p,name] of [[A2,other],[B2,account]]){
      assert(!(await deviceList(p)).some(d=>d.username===name))
      assert.equal(await friendRow(p).count(),0)
    }
    await pair(A2,B2)
    await enterFriend(A2,b2)
    await enterFriend(B2,a2)
    await send(A2,B2,secondText)
    assert.equal(posts('/contacts/accept'),2)
    assert.equal(posts('/last-device'),0)
    console.log('PASS legacy service keeps per-device pairing and sends no unsupported account choice requests')
    return
  }
  await ready(linked(A2,1))
  await ready(linked(B1,2))
  await manageFriend(A1)
  await action(A1,'设置备注').click()
  await A1.getByLabel('备注名',{exact:true}).fill(alias)
  await action(A1,'保存').click()
  await noModal(A1)
  await ready(friendRow(A2).filter({hasText:alias}))
  assert(!(await friendRow(B1).textContent()).includes(alias))
  const first=(await snapshot(A2,a2,[b1]))[b1]
  assert.equal(first.alias,alias)
  await enterFriend(A1,b1)
  await chooseDevice(B1,a1)
  await send(A1,B1,firstText)
  await input(A1).fill(note)
  await accountHistory(A2,first.id,()=>enterFriend(A2,b1),mirrored&&firstText)
  await input(A2).fill(secondNote)
  await consent(A1)
  await consent(B1)
  await action(B1,'返回设备').click()
  await snapshot(A1,a1,[b1],b1,b1)
  await snapshot(A2,a2,[b1],b1)
  assert.equal(posts('/direct'),2)
  console.log('PASS pre-approved profiles and private alias sync, negotiated history scope, drafts and direct consent stay device-scoped')

  const unexpected=[]
  const auditPending=r=>{
    const p=new URL(r.url()).pathname
    if(p.startsWith('/v1/')&&!p.startsWith('/v1/auth/'))unexpected.push(p.split('/')[2])
  }
  B2.on('request',auditPending)
  await sign(B2,other,password,b2)
  await ready(B2.locator('.pendingPanel'))
  await ready(B1.locator('.peerList .pendingLabel'))
  await snapshot(A1,a1,[b1],b1,b1)
  assert.equal(await friendDevices(A1).count(),1)
  assert.deepEqual(unexpected,[])
  B2.off('request',auditPending)
  await A2.context().setOffline(true)
  try{
    await approveDevice(B1,B2,b2)
    await ready(linked(A1,2))
    await ready(linked(B2,2))
    assert.equal(posts('/contacts/accept'),1)
    await checkRoom(A1,b1)
    const before=await snapshot(A1,a1,[b1,b2],b1,b1)
    await snapshot(B2,b2,[a1,a2],a1)
    await accountHistory(B2,(await childId(B2,a1)),()=>chooseDevice(B2,a1),mirrored&&firstText)
    await chooseDevice(A1,b2)
    assert.equal(await input(A1).inputValue(),'')
    assert.equal(await action(A1,'远程桌面').count()+await action(B2,'远程桌面').count(),0)
    await send(A1,B2,secondText)
    await action(A1,'设备详情').click()
    await action(A1,'置顶会话').click()
    await noModal(A1)
    await pinned(A1,b2).waitFor()
    await snapshot(A1,a1,[b1,b2],b2,b1)
    assert.equal(before[b1].id,first.id)
  }finally{await A2.context().setOffline(false)}
  await ready(linked(A2,2))
  await ready(pinned(A2,b2))
  await checkRoom(A2,b1)
  assert.equal(await input(A2).inputValue(),secondNote)
  const both=await snapshot(A2,a2,[b1,b2],b2)
  await accountHistory(A2,both[b2].id,()=>enterFriend(A2,b2),mirrored&&secondText)
  assert.equal(await action(A2,'远程桌面').count(),0)
  console.log('PASS pending profile has no workspace or friend visibility, approval reaches both accounts, offline profile catches up, shared pin and last target do not switch an active chat')

  await sharedChoice(A2,A1,both[b1],()=>chooseDevice(A2,b1))
  await checkRoom(A1,b2)
  await enterFriend(A1,b1)
  assert.equal(await input(A1).inputValue(),note)
  await sharedChoice(A1,A2,both[b2],()=>chooseDevice(A1,b2))
  await checkRoom(A2,b1)
  assert.equal(await input(A2).inputValue(),secondNote)
  await enterFriend(A2,b2)
  await A2.reload()
  await sign(A2,account,password,a2)
  await ready(friendRow(A2).filter({hasText:alias}))
  await enterFriend(A2,b2)
  await ready(pinned(A2,b2))
  if(mirrored)await history(A2,secondText).waitFor()
  assert.equal(await history(A2,secondText).count(),mirrored?1:0)
  // While disconnected, the last intentional selection must not be replaced
  // with the previously cached server target and its unrelated draft.
  await A2.context().setOffline(true)
  try{
    await Promise.all([
      A2.waitForEvent('requestfailed',r=>r.method()==='POST'&&new URL(r.url()).pathname.endsWith('/last-device')),
      chooseDevice(A2,b1)
    ])
    await setExpanded(A2,false)
    await enterFriend(A2,b1)
    assert.equal(await input(A2).inputValue(),secondNote)
  }finally{await A2.context().setOffline(false)}
  await snapshot(A2,a2,[b1,b2],b2)
  await checkRoom(A2,b1)
  await enterFriend(A2,b2)
  assert.equal(await input(A2).inputValue(),'')
  console.log('PASS a failed offline choice stays local until the next successful sync, without changing the active room')
  await action(B2,'返回设备').click()
  await chooseDevice(B2,a2)
  await attachment(A2,B2,both[b2].id)
  if(mirrored)await A1.locator('.history [data-file]').waitFor()
  assert.equal(await A1.locator('.history [data-file]').count(),mirrored?1:0)
  assert.equal(posts('/direct'),2)
  await screenshot(A2,'friend-sync-desktop')
  await screenshot(B2,'friend-sync-mobile')
  console.log('PASS last target sync survives login, file delivery goes to its chosen device, account history follows advertised support')

  await checkRoom(A1,b2)
  await action(A1,'设备详情').click()
  await action(A1,'移除好友设备').click()
  await action(A1,'移除').click()
  await noModal(A1)
  await friendRow(B2).waitFor({state:'detached'})
  for(const p of [A1,A2]){
    await ready(linked(p,1))
    await room(p).waitFor({state:'detached'})
    await enterFriend(p,b1)
    assert.equal(await child(p,b2).count(),0)
  }
  await ready(linked(B1,2))
  await B2.reload()
  await sign(B2,other,password,b2)
  await ready(B2.locator('.peerList .peer[data-id]').filter({hasText:b1}))
  assert.equal(await friendRow(B2).count(),0)
  await snapshot(B2,b2,[])
  await pair(A2,B2)
  await ready(linked(A1,2))
  await ready(linked(A2,2))
  await ready(linked(B2,2))
  assert.equal(posts('/contacts/accept'),2)
  assert.equal(await child(A1,b2).getAttribute('data-id'),both[b2].id)
  await checkRoom(A1,b1)
  await checkRoom(A2,b1)
  await manageFriend(A2)
  await action(A2,'删除好友').click()
  await action(A2,'删除好友').click()
  await noModal(A2)
  for(const p of [A1,A2,B1,B2]){
    await friendRow(p).waitFor({state:'detached'})
    assert.equal(await friendDevices(p).count(),0)
    assert.equal(await room(p).count(),0)
    assert.equal(await p.locator('.history [data-mid]').count(),0)
  }
  await A1.reload()
  await sign(A1,account,password,a1)
  await ready(A1.locator('.peerList .peer[data-id]').filter({hasText:a2}))
  await snapshot(A1,a1,[])
  assert.equal(events.filter(([m,path])=>m==='DELETE'&&path.startsWith('/v1/friends/')).length,1)
  assert.deepEqual(errors,[])
  console.log('PASS account-wide device exclusion persists across login, pairing restores that device, deletion removes all links on all four profiles')
})
async function childId(p,name){
  await setExpanded(p,true)
  return child(p,name).getAttribute('data-id')
}
