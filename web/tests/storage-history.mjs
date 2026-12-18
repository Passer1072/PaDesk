import assert from 'node:assert/strict'
import {fixture,action,sign,screenshot} from './fixture.mjs'
import {enterFriend,friendRow,invite,pair,ready} from './friend-navigation.mjs'

assert(!process.env.PADESK_QA_MODE)
const rootUser='storage-owner',guest='storage-member'
const room='客厅主机',name='成员设备'
const rows=p=>p.locator('.history [data-mid]')
const message=(p,text)=>rows(p).filter({hasText:text})
const read=(p,text)=>message(p,text).locator('.receipt').filter({hasText:'已读'}).waitFor(sleep)
const close=p=>action(p,'关闭').click()
const dialog=p=>p.locator('dialog[open]')
const sleep={timeout:26000}
const path=(r,url)=>new URL(r.url()).pathname==='/v1'+url
async function send(p,text){
  await p.locator('.composerText').fill(text)
  const [response]=await Promise.all([p.waitForResponse(r=>path(r,'/messages')&&r.request().method()==='POST'),action(p,'发送').click()])
  assert(response.ok())
  await message(p,text).waitFor()
  return (await response.json()).id
}
async function usage(p){
  await action(p,'云盘').click()
  const [response]=await Promise.all([p.waitForResponse(r=>path(r,'/history/usage')),action(p,'聊天记录').click()])
  await action(p,'调整额度').waitFor()
  return response.json()
}
async function ask(p,n){
  await action(p,'调整额度').click()
  const field=p.getByLabel('聊天额度',{exact:true})
  if(n===undefined)return action(p,'恢复默认').click()
  await field.fill((n/1000000).toFixed(6))
  await field.press('Enter')
  await action(p,'确认修改').waitFor()
}
async function confirm(p){
  const [s]=await Promise.all([p.waitForResponse(r=>path(r,'/history/quota/confirm')),action(p,'确认修改').click()])
  await action(p,'调整额度').waitFor()
  return s
}
async function fit(p,label){
  await p.evaluate(()=>new Promise(done=>requestAnimationFrame(()=>requestAnimationFrame(done))))
  const issues=await dialog(p).evaluate(d=>{
    const failures=[]
    for(const el of [d,...d.querySelectorAll('.sheetHead,.sheetContent,.storageDetail,.storageBlock,.storageTabs,.storageTools,.recordFilters,.recordTools,.recordList,.recordRow,button,select,input')]){
      const r=el.getBoundingClientRect()
      if(!r.height||!r.width)continue
      const info=el.getAttribute('aria-label')||el.className
      if(r.left<-.5||r.right>innerWidth+.5)failures.push([info,'offscreen'])
      if(!el.matches('input,select')&&el.scrollWidth>el.clientWidth+1)failures.push([info,'overflow',el.scrollWidth,el.clientWidth])
      for(const svg of el.querySelectorAll(':scope > svg')){
        const s=svg.getBoundingClientRect()
        if(s.width&&(s.left<r.left-.5||s.right>r.right+.5||s.width<15))failures.push([info,'clipped icon'])
      }
    }
    return failures
  })
  await screenshot(p,label)
  assert.deepEqual(issues,[],label)
}
await fixture(async({root,open,code,password,events})=>{
  if(!(await (await fetch(root+'/v1/health')).json()).history_sync)return
  const A=await open(),B=await open()
  await sign(A,rootUser,password,room,code)
  await ready(A.locator('.noPeers'))
  await sign(B,guest,password,name,await invite(A,'邀请新成员'))
  await ready(B.locator('.noPeers'))
  await pair(A,B);await enterFriend(A,name);await enterFriend(B,room)
  const first=await send(A,'归档测试 01')
  await read(A,'归档测试 01')
  await message(A,'归档测试 01').filter({hasText:'云端已同步'}).waitFor(sleep)
  const start=await usage(A)
  assert.equal(start.chat_count,1)
  assert.equal(start.chat_default_bytes,666667)
  assert.equal(start.chat_bytes,start.used_bytes)
  await action(A,'调整额度').click()
  const field=A.getByLabel('聊天额度',{exact:true})
  assert.equal(await field.inputValue(),'0.666667')
  await field.fill('0.0000001')
  assert(await action(A,'下一步').isDisabled())
  await field.fill('2.000004')
  assert(await action(A,'下一步').isDisabled())
  await field.fill('0')
  await action(A,'下一步').click()
  await action(A,'确认修改').waitFor()
  assert.match(await dialog(A).innerText(),/1 条 ·/)
  await action(A,'取消').click()
  assert(!events.some(([,u])=>u==='/v1/history/quota/confirm'))
  await action(A,'返回云端存储').click()
  await ask(A,0)
  await send(B,'并发写入 00')
  await message(A,'并发写入 00').waitFor(sleep)
  assert.equal((await confirm(A)).status(),409)
  await close(A)
  await read(B,'并发写入 00')
  const fresh=await usage(A)
  assert.equal(fresh.chat_count,2)
  assert.equal(fresh.chat_quota_bytes,666667)
  await ask(A,start.chat_bytes)
  assert((await confirm(A)).ok())
  await close(A)
  for(let i=2;i<=3;i++){
    await send(A,'归档测试 0'+i)
    await read(A,'归档测试 0'+i)
    await message(A,'归档测试 0'+i).filter({hasText:'云端已同步'}).waitFor(sleep)
  }
  const small=await usage(A)
  assert.equal(small.chat_count,1)
  assert.equal(small.chat_bytes,start.chat_bytes)
  assert.equal(small.chat_quota_bytes,start.chat_bytes)
  assert.equal(small.available_bytes,small.quota_bytes-start.chat_bytes)
  await action(A,'管理云端记录').click()
  await dialog(A).locator('.recordRow').filter({hasText:'归档测试 03'}).waitFor()
  assert.equal(await dialog(A).locator('.recordRow').count(),1)
  await close(A)
  assert.equal(await rows(A).count(),4)
  await message(A,'归档测试 01').filter({hasText:'仅本机'}).waitFor(sleep)
  console.log('PASS exact byte cap, preview cancellation, stale snapshot conflict, old cloud rows rolled while local history stays intact')
  await usage(A)
  await ask(A,0)
  assert((await confirm(A)).ok())
  await dialog(A).getByText('云端同步已暂停',{exact:true}).waitFor()
  await close(A)
  await send(A,'额度为零仍可发送')
  await read(A,'额度为零仍可发送')
  await message(B,'额度为零仍可发送').waitFor(sleep)
  const zero=await usage(A)
  assert.equal(zero.chat_bytes,0)
  assert.equal(zero.chat_quota_bytes,0)
  assert.equal(zero.available_bytes,zero.quota_bytes)
  await ask(A)
  assert((await confirm(A)).ok())
  await close(A)
  await message(A,'额度为零仍可发送').filter({hasText:'云端已同步'}).waitFor(sleep)
  const after=await usage(A)
  assert.equal(after.chat_count,1)
  assert.equal(after.chat_custom,false)
  assert.equal(after.chat_quota_bytes,after.chat_default_bytes)
  await close(A)
  const remote=await usage(B)
  assert.equal(remote.chat_count,5)
  await close(B)
  console.log('PASS zero cap pauses cloud only; restore resumes pending record without resurrecting released records')
  const layouts=['紧凑设备栏','设备列表','文件网格','底部快切']
  for(const [i,style] of ['夜航','书房','画册','随行'].entries()){
    await A.setViewportSize({width:1180,height:780})
    await action(A,'外观').click()
    await action(A,style).click();await action(A,layouts[i]).click();await close(A)
    await usage(A)
    const dims=[[320,294],[360,480],[390,710],[844,390]][i]
    await A.setViewportSize({width:dims[0],height:dims[1]})
    await fit(A,'storage-'+i+'-cloud')
    await action(A,'本机存储').click()
    await action(A,'管理本机记录').waitFor()
    await fit(A,'storage-'+i+'-device')
    await action(A,'管理本机记录').click()
    const list=dialog(A).locator('.recordRow')
    await list.last().waitFor()
    await fit(A,'storage-'+i+'-list')
    await list.last().locator('input').check()
    await action(A,'筛选条件').click()
    await fit(A,'storage-'+i+'-selected')
    await A.getByLabel('按类型筛选').selectOption('image')
    assert.equal(await list.count(),0)
    assert(await action(A,'删除所选记录').isHidden())
    await close(A)
  }
  console.log('PASS local and cloud storage, filters, selection reset at 320/360/390/844 px across all palettes and layouts')
  await A.setViewportSize({width:1180,height:780})
  await A.locator('.composerText').fill('不可丢失的草稿')
  await usage(A)
  await action(A,'本机存储').click()
  await action(A,'管理本机记录').click()
  const entry=dialog(A).locator('[data-mid="'+first+'"] input')
  await entry.check()
  await action(A,'删除所选记录').click()
  await dialog(A).getByText(/没有云端副本 1 条/).waitFor()
  await action(A,'确认删除').click()
  await action(A,'管理本机记录').waitFor()
  await close(A)
  assert.equal(await message(A,'归档测试 01').count(),0)
  assert.equal(await rows(A).count(),4)
  assert.equal(await A.locator('.composerText').inputValue(),'不可丢失的草稿')
  assert.equal((await usage(A)).chat_count,1)
  await close(A)
  await A.reload()
  await sign(A,rootUser,password,room);await ready(friendRow(A))
  await A.context().setOffline(true)
  try{
    await enterFriend(A,name)
    await message(A,'归档测试 03').waitFor()
    assert.equal(await rows(A).count(),4)
    assert.equal(await A.locator('.composerText').inputValue(),'不可丢失的草稿')
  }finally{await A.context().setOffline(false)}
  console.log('PASS local-only loss warning, selected removal preserves cloud and drafts, offline unlocked browser reads encrypted history')
},{quota:2000003})
