import assert from 'node:assert/strict'
import {action} from './fixture.mjs'

export const friendRow=p=>p.locator('.peerList .friend')
export const friendDevices=p=>p.locator('.peerList .friendDevice[data-id]')
export const friendTitle=p=>p.locator('.workspace.inRoom .roomHead .peerTitle strong')
// The friend label and sum belong to the account. The room title is per device.
export async function expectFriend(p,name,total){
  const row=friendRow(p)
  await row.waitFor()
  const badges=row.locator('.unread')
  if(total===0)await badges.waitFor({state:'detached'})
  else{
    const text=total>99?'99+':String(total)
    await row.locator('.avatar .unread').filter({hasText:total>99?/^99\+$/:new RegExp('^'+total+'$')}).waitFor()
    assert.deepEqual(await badges.allTextContents(),[text],'Expected one unread count on the friend avatar')
  }
  assert.equal(await row.locator('.peerName').textContent(),name,'Friend name changed with the active device')
  assert.equal(await row.getAttribute('aria-label'),name)
  assert.equal(await row.getAttribute('aria-description'),total?total+' 条未读消息':null)
}
// Windows WebKit can finish authentication before its first device sync. Give
// that one network-bound transition time, without loosening UI click timeouts.
export const ready=locator=>locator.waitFor(process.env.PADESK_TEST_BROWSER==='webkit'?{timeout:35000}:{})
export const isDeviceList=r=>r.request().method()==='GET'&&new URL(r.url()).pathname==='/v1/devices'&&r.ok()
export async function invite(p,kind){
  await p.locator('.top [aria-label="添加设备或好友"]').click()
  await action(p,kind).click()
  const code=await p.locator('dialog[open] code').textContent()
  await action(p,'关闭').click()
  return code
}
export async function pair(p,other){
  const code=await invite(p,'生成好友码')
  await other.locator('.top [aria-label="添加设备或好友"]').click()
  await other.getByLabel('好友码',{exact:true}).fill(code)
  await action(other,'添加好友').click()
  await other.locator('dialog[open]').waitFor({state:'hidden'})
  await ready(friendRow(other))
}
export async function deviceList(p){
  const [response]=await Promise.all([p.waitForResponse(isDeviceList),action(p,'刷新设备').click()])
  const {devices}=await response.json()
  assert(Array.isArray(devices)&&devices.length>0)
  return devices
}
export function accountSync(devices){
  const supported=devices.some(d=>Object.hasOwn(d,'account_friend'))
  for(const d of devices){
    if(supported){
      assert.equal(typeof d.account_friend,'boolean')
      assert.equal(typeof d.friend_last,'boolean')
    }else assert(!Object.hasOwn(d,'friend_last'),'Incomplete friend sync response')
  }
  return supported
}
export async function approveDevice(trusted,pending,name){
  await ready(pending.locator('.pendingPanel'))
  assert.equal(await pending.locator('.workspace,.peerList,.composerText').count(),0)
  const row=trusted.locator('.peerList .peer[data-id]:has(.pendingLabel)').filter({hasText:name})
  await ready(row)
  const id=await row.getAttribute('data-id')
  assert(id)
  await row.click()
  const fingerprint=await pending.locator('.pendingPanel .fingerprint').textContent()
  assert(fingerprint&&fingerprint===await trusted.locator('dialog[open] .fingerprint').textContent(),'Pending device mismatch')
  const [response]=await Promise.all([
    trusted.waitForResponse(r=>r.request().method()==='POST'&&new URL(r.url()).pathname==='/v1/devices/'+id+'/approve'),
    action(trusted,'批准设备').click()
  ])
  assert(response.ok())
  await ready(pending.locator('.workspace'))
  await ready(pending.locator('.peerList .peer[data-id]').first())
  await trusted.locator('dialog[open]').waitFor({state:'hidden'})
  return id
}
export async function checkRoom(p,name){
  assert.equal(await p.locator('dialog[open]').count(),0,'Selecting a friend must not open a device chooser')
  await friendTitle(p).waitFor()
  if(name)assert((await friendTitle(p).textContent()).includes(name),'Expected chat with '+name)
  await p.locator('.workspace.inRoom .composerText').waitFor()
  assert.equal(await friendRow(p).getAttribute('aria-expanded'),'true')
}
export async function enterFriend(p,name){
  await ready(friendRow(p))
  await friendRow(p).click()
  await checkRoom(p,name)
}
export async function setExpanded(p,open){
  const main=friendRow(p)
  const old=await main.getAttribute('aria-expanded')
  assert(['true','false'].includes(old),'Missing friend expansion state')
  if(old===String(open))return
  const active=await friendTitle(p).allTextContents()
  await p.locator('.peerList .friendToggle').click()
  assert.equal(await main.getAttribute('aria-expanded'),String(open))
  assert.deepEqual(await friendTitle(p).allTextContents(),active,'Toggling devices changed the chat')
  assert.equal(await p.locator('dialog[open]').count(),0)
}
export async function chooseDevice(p,name){
  await setExpanded(p,true)
  await friendDevices(p).filter({hasText:name}).click()
  await checkRoom(p,name)
}
export async function manageFriend(p){
  await setExpanded(p,true)
  await p.locator('.peerList .friendManage').click()
  await action(p,'设置备注').waitFor()
}
