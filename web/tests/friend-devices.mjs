// One disposable PaCore, three isolated browser profiles, two independent links.
import assert from 'node:assert/strict'
import {action,fixture,screenshot,sign} from './fixture.mjs'
import {accountSync,approveDevice,checkRoom,chooseDevice,deviceList,enterFriend,expectFriend,friendDevices,friendRow,friendTitle,invite,manageFriend,pair,ready,setExpanded} from './friend-navigation.mjs'

assert(!process.env.PADESK_QA_MODE,'Friend navigation requires the isolated loopback fixture')
const owner='qa-host',member='qa-travel'
const host='书房电脑',phone='出行手机',laptop='工作笔记本 · 设计评审与长设备名称布局检查',alias='小周 · 项目合作与旅行照片分享'
const first='只发给手机',second='只发给笔记本',reply='来自手机的新消息'
const phoneDraft='留在手机会话的草稿',laptopDraft='留在笔记本会话的草稿'
const tab=p=>p.locator('.peerList .friendToggle')
const manage=p=>p.locator('.peerList .friendManage')
const composer=p=>p.locator('.composerText')
const message=(p,text)=>p.locator('.history').getByText(text,{exact:true})
const settle=p=>p.evaluate(()=>new Promise(resolve=>requestAnimationFrame(()=>requestAnimationFrame(resolve))))
async function resize(p,width,height){
  await p.setViewportSize({width,height})
  await settle(p)
}
async function layout(p,compact){
  await action(p,'外观').click()
  await action(p,'夜航').click()
  await action(p,compact?'紧凑设备栏':'设备列表').click()
  await action(p,'关闭').click()
  await settle(p)
  const attrs=await p.evaluate(()=>[document.documentElement.dataset.theme,document.documentElement.dataset.layout])
  assert.deepEqual(attrs,['0',compact?'0':'1'])
}
async function send(p,to,text){
  await composer(p).fill(text)
  await action(p,'发送').click()
  await message(to,text).waitFor()
  await message(p,text).waitFor()
}
async function back(p){
  await action(p,'返回设备').click()
  await friendRow(p).waitFor()
  assert.equal(await friendRow(p).getAttribute('aria-expanded'),'true','Back collapsed the friend group')
  assert.equal(await p.locator('.workspace.inRoom').count(),0)
}
async function reachable(p,control){
  // Online/read updates can replace the whole list while WebKit waits for the
  // previous element to settle. A trial click re-resolves it, and exercises
  // the same visibility and hit testing as a user click without changing rooms.
  await control.click({trial:true})
  await settle(p)
  const problem=await control.evaluate(el=>{
    const r=el.getBoundingClientRect(),list=el.closest('.peerList')
    const inside=(a,b)=>a.left>=b.left-1&&a.right<=b.right+1&&a.top>=b.top-1&&a.bottom<=b.bottom+1
    if(!inside(r,{top:0,left:0,right:innerWidth,bottom:innerHeight})||!inside(r,list.getBoundingClientRect()))return 'outside visible list'
    if(list.scrollWidth>list.clientWidth+1||document.documentElement.scrollWidth>innerWidth+1)return 'horizontal overflow'
    if(r.width<24||r.height<24)return 'click target below 24px'
    if(!el.contains(document.elementFromPoint(r.left+r.width/2,r.top+r.height/2)))return 'center obscured'
    const glyph=el.querySelector('svg')
    if(glyph&&!inside(glyph.getBoundingClientRect(),r))return 'clipped icon'
    if(el.disabled)return 'disabled'
    return ''
  })
  if(problem)await screenshot(p,'friend-devices-failure')
  assert(!problem,JSON.stringify([p.viewportSize(),await control.getAttribute('class'),problem]))
}
async function inspect(p,count,shot){
  await reachable(p,tab(p))
  await setExpanded(p,false)
  assert.equal(await friendDevices(p).first().isVisible(),false)
  assert.equal(await manage(p).isVisible(),false)
  await reachable(p,friendRow(p))
  await setExpanded(p,true)
  assert.equal(await friendDevices(p).count(),count)
  const controls=await tab(p).getAttribute('aria-controls')
  assert(controls&&controls===await friendRow(p).getAttribute('aria-controls'))
  assert.equal(await p.locator('.peerList .friendDevices').getAttribute('id'),controls)
  await settle(p)
  await screenshot(p,shot)
  // Check the initial position before trial clicks can scroll the list.
  const firstFullyVisible=await friendDevices(p).first().evaluate(el=>{
    const clip=el.closest('.peerList').getBoundingClientRect(),row=el.getBoundingClientRect()
    return row.height>=24&&row.top>=clip.top-1&&row.bottom<=clip.bottom+1
  })
  assert(firstFullyVisible,'Expanding the group hides its first device in '+shot)
  for(const element of [friendRow(p),tab(p),...await friendDevices(p).all(),manage(p)])await reachable(p,element)
}
await fixture(async({open,root,code,password,events,errors})=>{
  const archive=(await (await fetch(root+'/v1/health')).json()).history_sync===1
  const a=await open(1280,760),b=await open(320,640,true),c=await open(390,844,true)
  const targets=[]
  a.on('request',r=>{
    if(r.method()==='POST'&&new URL(r.url()).pathname==='/v1/messages')targets.push(r.postDataJSON().to)
  })
  await sign(a,owner,password,host,code)
  await ready(a.locator('.noPeers'))
  await layout(a,false)
  await sign(b,member,password,phone,await invite(a,'邀请新成员'))
  await ready(b.locator('.noPeers'))
  await pair(a,b)
  // Leave the owner's selection untouched until both paired devices have
  // sent something. The member can already enter a one-device conversation.
  const linked=count=>friendRow(a).getByText(count+' 台设备',{exact:true})
  await ready(linked(1))
  const synced=accountSync(await deviceList(a))
  await friendRow(b).tap()
  await checkRoom(b,host)
  await back(b)
  await inspect(b,1,'friend-single-touch-320')
  console.log('PASS single device opens its chat directly on tap, with no chooser')

  await sign(c,member,password,laptop)
  await ready(c.locator('.pendingPanel'))
  assert(await linked(1).isVisible())
  assert(!(await deviceList(a)).some(d=>d.name===laptop),'A pending device leaked to a friend')
  await approveDevice(b,c,laptop)
  if(synced)await ready(friendRow(c))
  else{
    assert.equal(await friendRow(c).count(),0,'Legacy device links must remain explicit')
    await pair(a,c)
  }
  await ready(linked(2))
  await expectFriend(a,member,0)
  assert.equal(events.filter(([m,path])=>m==='POST'&&path==='/v1/contacts/accept').length,synced?1:2)
  assert.equal(await friendRow(a).count(),1)
  await enterFriend(b,host)
  await enterFriend(c,host)
  const earlier='手机先发来消息',latest='笔记本随后发来消息'
  for(const [p,text,count] of [[b,earlier,1],[c,latest,2]]){
    await composer(p).fill(text)
    await action(p,'发送').click()
    await expectFriend(a,member,count)
    assert.equal(await friendRow(a).getAttribute('aria-expanded'),'false')
  }
  assert.equal(await a.locator('.workspace.inRoom').count(),0)
  await screenshot(a,'friend-unread-collapsed')
  await setExpanded(a,true)
  await expectFriend(a,member,2)
  assert.deepEqual(await friendDevices(a).locator('.unread').allTextContents(),['1','1'])
  await setExpanded(a,false)
  await enterFriend(a,laptop)
  await message(a,latest).waitFor()
  assert.equal(await message(a,earlier).count(),0)
  await expectFriend(a,member,1)
  assert.deepEqual(await friendDevices(a).filter({hasText:phone}).locator('.unread').allTextContents(),['1'])
  assert.equal(await friendDevices(a).filter({hasText:laptop}).locator('.unread').count(),0)
  await screenshot(a,'friend-unread-one-left')
  const id=async name=>friendDevices(a).filter({hasText:name}).getAttribute('data-id')
  const pID=await id(phone),lID=await id(laptop)
  assert(pID&&lID&&pID!==lID)
  const search=a.locator('.peerSearch input')
  await search.fill(laptop)
  assert.equal(await friendDevices(a).count(),1)
  await expectFriend(a,member,1)
  await search.fill(phone)
  await enterFriend(a,phone)
  assert.equal(await friendDevices(a).count(),1)
  assert.equal(await id(phone),pID)
  await message(a,earlier).waitFor()
  assert.equal(await message(a,latest).count(),0)
  await search.fill('')
  await expectFriend(a,member,0)
  assert.equal(await friendDevices(a).locator('.unread').count(),0)
  await screenshot(a,'friend-unread-clear')
  console.log('PASS 2 → 1 → 0 unread across devices, same account label when collapsed, expanded, filtered or selected')
  console.log('PASS no prior selection uses the latest message, search excludes the remembered but hidden device')
  await send(a,b,first)
  await composer(a).fill(phoneDraft)
  await chooseDevice(a,laptop)
  assert.equal(await composer(a).inputValue(),'')
  await send(a,c,second)
  assert.deepEqual(targets,[pID,lID],'Message targets must match the selected devices')
  if(archive){
    await message(b,second).waitFor()
    await message(c,first).waitFor()
  }
  assert.equal(await message(b,second).count(),archive?1:0)
  assert.equal(await message(c,first).count(),archive?1:0)
  assert.equal(await message(a,first).count(),0)
  await composer(a).fill(laptopDraft)
  await chooseDevice(a,phone)
  assert.equal(await composer(a).inputValue(),phoneDraft)
  await chooseDevice(a,laptop)
  assert.equal(await composer(a).inputValue(),laptopDraft)
  assert.equal(await a.locator('.peerList .friendDevice[aria-current="true"]').getAttribute('data-id'),lID)
  console.log('PASS independent approvals, grouped devices, separate drafts and message targets',synced?'account sync':'legacy links')

  await layout(a,true)
  await inspect(a,2,'friend-devices-compact')
  await resize(a,731,294)
  await inspect(a,2,'friend-devices-compact-short')
  await resize(a,1280,760)
  await layout(a,false)
  await inspect(a,2,'friend-devices-wide')
  await tab(a).press('Enter')
  assert.equal(await friendRow(a).getAttribute('aria-expanded'),'false')
  assert(await tab(a).evaluate(el=>document.activeElement===el),'Toggle lost keyboard focus')
  await friendRow(a).press('Enter')
  await checkRoom(a,laptop)
  assert.equal(await composer(a).inputValue(),laptopDraft)
  await friendRow(a).click({button:'right'})
  await action(a,'设置备注').waitFor()
  await action(a,'关闭').click()
  await resize(a,731,390)
  await inspect(a,2,'friend-devices-731')
  await checkRoom(a,laptop)
  await resize(a,320,640)
  await back(a)
  await composer(b).fill(reply)
  await action(b,'发送').click()
  await message(b,reply).waitFor()
  await friendDevices(a).filter({hasText:phone}).locator('.unread').waitFor()
  await expectFriend(a,member,1)
  for(const [width,height] of [[320,294],[360,350],[360,351],[360,440],[360,441],[360,480],[390,844],[730,390]]){
    await resize(a,width,height)
    await inspect(a,2,'friend-devices-'+width+'x'+height)
    await setExpanded(a,false)
    await enterFriend(a,laptop)
    assert.equal(await composer(a).inputValue(),laptopDraft)
    assert.equal(await message(a,reply).count(),0,'A new message must not change the selected device')
    await back(a)
    await expectFriend(a,member,1)
    if(width===320)await screenshot(a,'friend-devices-320-back')
  }
  await chooseDevice(a,phone)
  await message(a,reply).waitFor()
  await back(a)
  await expectFriend(a,member,0)
  await enterFriend(a,phone)
  assert.equal(await composer(a).inputValue(),phoneDraft)
  await back(a)
  await chooseDevice(a,laptop)
  console.log('PASS compact night, wide and narrow controls reachable, selection survives competing unread messages and back')

  const restore=async()=>{
    await a.reload()
    await sign(a,owner,password,host)
    await enterFriend(a,laptop)
    assert.equal(await id(laptop),lID)
    assert.equal(await composer(a).inputValue(),laptopDraft)
    await message(a,second).waitFor()
    assert.equal(await message(a,first).count(),0)
  }
  await restore()
  await resize(a,1280,760)
  await manageFriend(a)
  await action(a,'设置备注').click()
  await a.getByLabel('备注名',{exact:true}).fill(alias)
  await action(a,'保存').click()
  await a.locator('dialog[open]').waitFor({state:'hidden'})
  await friendRow(a).filter({hasText:alias}).waitFor()
  await enterFriend(a,laptop)
  await restore()
  assert((await friendTitle(a).textContent()).includes(alias))
  await expectFriend(a,alias,0)
  assert.equal(await friendRow(b).filter({hasText:alias}).count(),0)
  await screenshot(a,'friend-devices-restored')
  assert.deepEqual(targets,[pID,lID])
  console.log('PASS last target and draft survive reload, private alias and a second reload without reposting')

  await action(a,'设备详情').click()
  await action(a,'管理好友').click()
  await action(a,'删除好友').click()
  await action(a,'取消').click()
  await checkRoom(a,laptop)
  assert.equal(await friendDevices(a).count(),2)
  assert.equal(events.filter(([method,path])=>method==='DELETE'&&path.startsWith('/v1/friends/')).length,0)
  // Synced contacts exclude the targeted device for the whole acting account.
  // On legacy servers either endpoint can remove a single symmetric link.
  const remover=synced?a:c
  await action(remover,'设备详情').click()
  await action(remover,'移除好友设备').click()
  await action(remover,'移除').click()
  await remover.locator('dialog[open]').waitFor({state:'hidden'})
  await friendRow(c).waitFor({state:'detached'})
  await a.locator('.workspace.inRoom').waitFor({state:'detached'})
  await ready(linked(1))
  await enterFriend(a,phone)
  assert.equal(await friendDevices(a).count(),1)
  assert.equal(await id(phone),pID)
  assert.equal(await composer(a).inputValue(),phoneDraft)
  await message(a,first).waitFor()
  assert.equal(await message(a,second).count(),0)
  await screenshot(a,'friend-after-unpair')
  await layout(a,true)
  await screenshot(a,'friend-single-compact')
  // Restore this device so that deleting the contact still exercises two links.
  await pair(a,c)
  await enterFriend(c,host)
  await ready(friendDevices(a).nth(1))
  assert.equal(await id(laptop),lID)
  await checkRoom(a,phone)
  assert.deepEqual(targets,[pID,lID])
  console.log('PASS unpairing the remembered device closes its chat, surviving device opens, re-pairing preserves selection')
  await resize(a,320,480)
  await back(a)
  await manageFriend(a)
  await action(a,'删除好友').click()
  await action(a,'删除好友').click()
  for(const p of [a,b,c]){
    await friendRow(p).waitFor({state:'detached'})
    assert.equal(await friendDevices(p).count(),0)
    assert.equal(await p.locator('.workspace.inRoom').count(),0)
    assert.equal(await p.locator('.history [data-mid]').count(),0)
  }
  assert.equal(events.filter(([method,path])=>method==='DELETE'&&path.startsWith('/v1/friends/')).length,1)
  assert.deepEqual(errors,[])
  console.log('PASS management through details and inline controls, cancel, delete once, all three browser profiles clear linked rooms')
})
