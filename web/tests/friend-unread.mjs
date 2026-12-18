// Two generated accounts, three isolated browsers. Exercise real UI delivery,
// including the aggregate 99+ boundary, without changing stored message counts.
import assert from 'node:assert/strict'
import {action,fixture,screenshot,sign} from './fixture.mjs'
import {accountSync,approveDevice,chooseDevice,deviceList,enterFriend,expectFriend,friendDevices,friendRow,invite,manageFriend,pair,ready,setExpanded} from './friend-navigation.mjs'

assert(!process.env.PADESK_QA_MODE,'Unread tests require a disposable loopback fixture')
const host='书房电脑',user='zhou',phone='出行手机',tablet='随身平板'
const alias='小周',longName='小周 · 旅行摄影与毕业相册整理、校对和归档小组'
const label=(p,name)=>friendDevices(p).filter({hasText:name}).locator('.peerName .cut')
const close=p=>p.locator('dialog[open]').waitFor({state:'hidden'})
async function rename(p,value,count){
  await manageFriend(p)
  await action(p,'设置备注').click()
  await p.getByLabel('备注名',{exact:true}).fill(value)
  await action(p,'保存').click()
  await close(p)
  await expectFriend(p,value||user,count)
  for(const device of [phone,tablet])assert.equal(await label(p,device).textContent(),device)
}
async function send(p,start,end){
  const field=p.locator('.composerText')
  for(let i=start;i<=end;i++){
    await field.fill('相册第 '+i+' 页')
    const [response]=await Promise.all([
      p.waitForResponse(r=>r.request().method()==='POST'&&new URL(r.url()).pathname==='/v1/messages'),
      field.press('Control+Enter')
    ])
    assert(response.ok(),'Message rejected by the local fixture')
    await p.locator('.composer .send:not([data-busy])').waitFor()
  }
}
async function layout(p,theme,mode){
  await action(p,'外观').click()
  await action(p,theme).click()
  await action(p,mode).click()
  await action(p,'关闭').click()
}
async function checkBadge(p,shot,label=longName,total=100){
  await expectFriend(p,label,total)
  const row=friendRow(p)
  await row.click({trial:true})
  const issues=await row.evaluate(el=>{
    const find=q=>el.querySelector(q),rect=node=>node.getBoundingClientRect()
    const name=find('.peerName'),badge=find('.avatar .unread'),list=el.closest('.peerList')
    const ava=rect(find('.avatar')),r=rect(badge),text=rect(name)
    const range=document.createRange()
    range.selectNodeContents(badge)
    const isInside=(a,b)=>a.left>=b.left-1&&a.right<=b.right+1&&a.top>=b.top-1&&a.bottom<=b.bottom+1
    const overlap=(a,b)=>a.right>b.left&&a.left<b.right&&a.bottom>b.top&&a.top<b.bottom
    const problems=[],css=getComputedStyle(badge)
    const [red,green,blue]=(css.backgroundColor.match(/\d+/g)||[]).map(Number)
    if(!(red>=160&&red>green*1.8&&red>blue*1.8&&css.color==='rgb(255, 255, 255)'))problems.push('badge is not red with white text')
    if(r.left+r.width/2<=ava.left+ava.width/2||r.top+r.height/2>=ava.top+ava.height/2||!overlap(r,ava))problems.push('badge detached from top right of avatar')
    if(!isInside(r,rect(el))||!isInside(r,rect(list))||!isInside(rect(range),r))problems.push('badge or digits clipped')
    if(overlap(r,text)||overlap(r,rect(find('.dot')))||overlap(r,rect(el.closest('.friendHead').querySelector('.friendToggle'))))problems.push('overlapping badge')
    // Bounding rectangles intersect by design. Compare the circular portrait
    // head with the nearest point on the pill's axis, allowing one pixel.
    const circle=find('.avatar svg circle')
    if(circle){
      const head=rect(circle),x=head.left+head.width/2,y=head.top+head.height/2,radius=r.height/2
      const dx=Math.max(0,r.left+radius-x,x-r.right+radius)
      if(Math.hypot(dx,y-r.top-radius)<radius+head.width/2-1)problems.push('badge covers the avatar head')
    }
    if(text.width<24||text.height<10||!isInside(text,rect(el))||name.scrollWidth>name.clientWidth&&getComputedStyle(name).textOverflow!=='ellipsis')problems.push('friend name squeezed or cut')
    if(list.scrollWidth>list.clientWidth+1||document.documentElement.scrollWidth>innerWidth+1)problems.push('horizontal overflow')
    if(!el.contains(document.elementFromPoint(r.left+r.width/2,r.top+r.height/2)))problems.push('badge obscured or blocks chat click')
    return problems
  })
  await screenshot(p,shot)
  assert.deepEqual(issues,[],shot)
}
await fixture(async({open,password,code,events})=>{
  const p=await open(1180,760),a=await open(),b=await open()
  await sign(p,'album',password,host,code)
  await ready(p.locator('.noPeers'))
  await layout(p,'夜航','设备列表')
  await sign(a,user,password,phone,await invite(p,'邀请新成员'))
  await ready(a.locator('.noPeers'))
  await pair(p,a)
  await ready(friendRow(p))
  const synced=accountSync(await deviceList(p))
  await sign(b,user,password,tablet)
  await approveDevice(a,b,tablet)
  if(!synced)await pair(p,b)
  await ready(friendRow(p).getByText('2 台设备',{exact:true}))
  await enterFriend(a,host)
  await enterFriend(b,host)
  await expectFriend(p,user,0)
  await rename(p,alias,0)
  for(const name of [tablet,phone]){
    await chooseDevice(p,name)
    await expectFriend(p,alias,0)
  }
  await rename(p,'',0)
  await chooseDevice(p,tablet)
  await expectFriend(p,user,0)
  await p.setViewportSize({width:390,height:700})
  await action(p,'返回设备').click()
  await setExpanded(p,false)
  await p.setViewportSize({width:1180,height:760})
  assert.equal(await p.locator('.workspace.inRoom').count(),0)
  console.log('PASS personal note stays fixed across device changes; clearing it restores the username')

  await send(a,1,1)
  await expectFriend(p,user,1)
  await rename(p,alias,1)
  await p.setViewportSize({width:320,height:294})
  await checkBadge(p,'friend-badge-one',alias,1)
  await p.setViewportSize({width:1180,height:760})
  await layout(p,'夜航','紧凑设备栏')
  await checkBadge(p,'friend-badge-one-compact',alias,1)
  await layout(p,'夜航','设备列表')
  await rename(p,'',1)
  await setExpanded(p,false)
  await send(a,2,60)
  await expectFriend(p,user,60)
  await p.setViewportSize({width:320,height:294})
  await checkBadge(p,'friend-badge-two-digits',user,60)
  await p.setViewportSize({width:1180,height:760})
  await send(b,61,99)
  await expectFriend(p,user,99)
  await screenshot(p,'friend-unread-99')
  await send(b,100,100)
  await expectFriend(p,user,100)
  assert.equal(await friendRow(p).getAttribute('aria-expanded'),'false')
  assert.equal(events.filter(([m,u])=>m==='POST'&&u==='/v1/messages').length,100)
  assert.equal(events.filter(([m,u])=>m==='POST'&&u==='/v1/messages/read').length,0)
  await rename(p,alias,100)
  await screenshot(p,'friend-unread-100')
  assert.deepEqual((await friendDevices(p).locator('.unread').allTextContents()).sort(),['40','60'])
  await p.reload()
  await sign(p,'album',password,host)
  await ready(friendRow(p))
  await expectFriend(p,alias,100)
  await rename(p,longName,100)
  const search=p.locator('.peerSearch input')
  await search.fill(tablet)
  assert.equal(await friendDevices(p).count(),1)
  await expectFriend(p,longName,100)
  await search.fill('')
  console.log('PASS 60 + 39 → 99, 60 + 40 → 99+, exact accessible count, renaming, reload and search preserve all unread messages')

  for(const [theme,mode,width,height] of [
    ['夜航','设备列表',1180,760],['书房','设备列表',320,294],
    ['画册','设备列表',360,480],['随行','设备列表',390,844],
    ['夜航','紧凑设备栏',731,294]
  ]){
    await p.setViewportSize({width:1180,height:760})
    await layout(p,theme,mode)
    await setExpanded(p,false)
    await p.setViewportSize({width,height})
    await checkBadge(p,'friend-badge-'+width+'x'+height)
    await setExpanded(p,true)
    await checkBadge(p,'friend-badge-expanded-'+width+'x'+height)
  }
  await p.setViewportSize({width:1180,height:760})
  await layout(p,'夜航','设备列表')
  await rename(p,'',100)
  await setExpanded(p,false)
  const badge=await friendRow(p).locator('.avatar .unread').boundingBox()
  await p.mouse.click(badge.x+badge.width/2,badge.y+badge.height/2)
  await p.locator('.workspace.inRoom .roomHead .peerTitle strong').filter({hasText:tablet}).waitFor()
  assert.equal(await p.locator('dialog[open]').count(),0)
  assert.equal(await friendRow(p).locator('.peerName').textContent(),user)
  assert.equal(await friendDevices(p).filter({hasText:phone}).locator('.unread').textContent(),'60')
  console.log('PASS 4 palettes, compact and narrow layouts, badge click enters last device, other device unread intact')
})
