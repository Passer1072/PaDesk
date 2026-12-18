// Isolated account history. No browser storage, account or key from a live installation.
import assert from 'node:assert/strict'
import {randomUUID} from 'node:crypto'
import {readFile} from 'node:fs/promises'
import {action,fixture,screenshot,sign} from './fixture.mjs'
import {approveDevice,enterFriend,friendRow,invite,pair,ready} from './friend-navigation.mjs'

assert(!process.env.PADESK_QA_MODE,'History QA requires the disposable local core')
const owner='history-owner',friend='history-friend'
const desktop='书房电脑',mobile='出门手机',target='好友平板',other='客厅屏幕'
const secret=()=> '跨设备验证-'+randomUUID()
const editor=p=>p.locator('.composerText')
const messages=p=>p.locator('.history [data-mid]')
const bubble=(p,word)=>messages(p).filter({hasText:word})
const dismiss=p=>action(p,'关闭').click()
const dialog=p=>p.locator('dialog[open]')
const method=(r,path,verb='GET')=>new URL(r.url()).pathname==='/v1'+path&&r.request().method()===verb
async function send(p,text){
  await editor(p).fill(text)
  const [response]=await Promise.all([p.waitForResponse(r=>method(r,'/messages','POST')),action(p,'发送').click()])
  assert(response.ok(),'Text message must be accepted')
  await bubble(p,text).waitFor()
  assert.equal(await bubble(p,text).count(),1)
  return (await response.json()).id
}
async function cloud(p){
  const [response]=await Promise.all([p.waitForResponse(r=>method(r,'/drive')),action(p,'云盘').click()])
  assert(response.ok())
  await dialog(p).locator('.driveSummary .quota').waitFor()
  return response.json()
}
async function receive(p,name,bytes){
  await messages(p).locator('[data-file]').filter({hasText:name}).click()
  const [download]=await Promise.all([p.waitForEvent('download'),p.getByRole('link',{name:'保存文件'}).click()])
  assert.equal(download.suggestedFilename(),name)
  assert.deepEqual(await readFile(await download.path()),bytes)
  await dismiss(p)
}
async function attach(p,name,bytes){
  const [picker]=await Promise.all([p.waitForEvent('filechooser'),action(p,'添加文件').click()])
  await picker.setFiles({name,mimeType:'application/octet-stream',buffer:bytes})
  await action(p,'发送').click()
  await messages(p).locator('[data-file]').filter({hasText:name}).waitFor()
}
async function assertLayout(p,label){
  await p.evaluate(()=>new Promise(resolve=>requestAnimationFrame(()=>requestAnimationFrame(()=>resolve()))))
  const errors=await dialog(p).evaluate(dialog=>{
    const issues=[]
    const within=(a,b)=>a.left>=b.left-1&&a.right<=b.right+1&&a.top>=b.top-1&&a.bottom<=b.bottom+1
    const edge=dialog.getBoundingClientRect()
    const view={left:0,top:0,right:innerWidth,bottom:innerHeight}
    if(!within(edge,view))issues.push('sheet outside screen')
    for(const el of dialog.querySelectorAll('.sheetHead,.driveTabs,.driveSummary,.driveActions,.historyUsage,button')){
      const r=el.getBoundingClientRect()
      if(!r.height||el.closest('.driveList'))continue
      if(!within(r,edge)||el.scrollWidth>el.clientWidth+1)issues.push(el.getAttribute('aria-label')||el.className)
    }
    return issues
  })
  assert.deepEqual(errors,[],label)
  await screenshot(p,label)
}

async function storage(p,local=false){
  await action(p,'我的账号').click()
  await action(p,'存储管理').click()
  if(!local)await action(p,'云端存储').click()
  await dialog(p).locator('.storageTotal').waitFor()
}
async function uploadBackup(p,bytes){
  const [file]=await Promise.all([p.waitForEvent('filechooser'),action(p,'导入备份').click()])
  await file.setFiles({name:'qa.padesk-backup',mimeType:'application/octet-stream',buffer:bytes})
}
const timeout={timeout:25000}
await fixture(async({open,root,code,password,events,errors})=>{
  const health=await (await fetch(root+'/v1/health')).json()
  if(!health.history_sync){console.log('Legacy core without account history');return}
  const [A,B,C]=await Promise.all([open(1180,790),open(1100,760),open(950,710)])
  const first=secret(),second=secret(),draft=secret(),file='共享-'+randomUUID().slice(0,8)+'.bin'
  const bytes=Buffer.from('payload byte check '+randomUUID())
  let leak=false
  for(const p of [A,B,C]){
    p.on('request',r=>{
      const path=new URL(r.url()).pathname
      if(path!=='/v1/messages'&&!path.startsWith('/v1/history/'))return
      const body=r.postData()??''
      if([first,second,draft,file].some(value=>body.includes(value)))leak=true
    })
    if(process.env.PADESK_DEBUG_LOCAL==='1'){
      p.on('response',r=>{if(r.status()>=400)console.log('HTTP',r.status(),new URL(r.url()).pathname.replace(/[a-f0-9-]{30,}/g,'*'))})
      p.on('pageerror',e=>console.log('Page error',e.name))
    }
  }
  await sign(A,owner,password,desktop,code);await ready(A.locator('.noPeers'))
  await sign(B,friend,password,target,await invite(A,'邀请新成员'));await ready(B.locator('.noPeers'))
  await pair(A,B);await enterFriend(A,target);await enterFriend(B,desktop)
  const id=await send(A,first)
  await bubble(B,first).waitFor(timeout)
  await bubble(A,first).filter({hasText:'已读'}).waitFor(timeout)
  await bubble(A,first).filter({hasText:'云端已同步'}).waitFor(timeout)
  await send(B,second)
  await bubble(A,second).waitFor(timeout)
  await editor(A).fill(draft)
  const before=events.length
  await sign(C,owner,password,mobile)
  await approveDevice(A,C,mobile)
  await ready(friendRow(C))
  await enterFriend(C,target)
  await bubble(C,first).waitFor(timeout)
  await bubble(C,second).waitFor(timeout)
  assert.equal(await messages(C).count(),2)
  assert.equal(await editor(C).inputValue(),'')
  assert.equal(await messages(C).first().getAttribute('data-mid'),id)
  assert.equal(await editor(A).inputValue(),draft)
  assert(!leak)
  assert(events.slice(before).some(([method,path])=>method==='POST'&&path==='/v1/history/fetch'))
  await C.reload();await sign(C,owner,password,mobile);await ready(friendRow(C))
  const cache=events.length
  await enterFriend(C,target)
  await bubble(C,second).waitFor()
  await C.waitForTimeout(300)
  assert(!events.slice(cache).some(([method,path])=>method==='POST'&&path==='/v1/history/fetch'),'Body fetched twice')
  const local=await C.evaluate(async secret=>{
    const db=await new Promise((resolve,reject)=>{const op=indexedDB.open('PaDesk-history-v1');op.onsuccess=()=>resolve(op.result);op.onerror=reject})
    const rows=await new Promise((resolve,reject)=>{const req=db.transaction('rows').objectStore('rows').getAll();req.onsuccess=()=>resolve(req.result);req.onerror=reject})
    db.close()
    return [rows.length,rows.some(r=>new TextDecoder().decode(r.cipher).includes(secret)||JSON.stringify(r).includes(secret))]
  },first)
  assert.deepEqual(local,[2,false])
  console.log('PASS account projection, two directions, shared read state, drafts isolated, ciphertext cache, differential fetch')
  await editor(A).fill('')
  const fileMark=events.length
  await attach(A,file,bytes)
  await messages(C).locator('[data-file]').filter({hasText:file}).waitFor(timeout)
  if(health.transfer_offers===1){
    assert.equal(await action(C,'立即发送').count(),0)
    assert.equal(await action(C,'接收').count(),0)
    await action(A,'立即发送').click()
    await action(C,'下载').waitFor(timeout)
    const network=events.slice(fileMark)
    assert.equal(network.filter(([m,path])=>m==='POST'&&path==='/v1/transfers').length,1)
    assert.equal(network.filter(([m,path])=>m==='GET'&&path.includes('/chunks/')||path.endsWith('/offer/accept')).length,0)
    console.log('PASS projected invitation is read-only; the archive event never starts another upload or downloads a copy')
  }
  await receive(C,file,bytes)
  assert(!leak)
  const size=await cloud(C)
  assert.equal(size.chat_count,3)
  assert(size.chat_bytes>0)
  assert.equal(size.used_bytes,size.chat_bytes+bytes.length)
  assert.equal(size.file_used_bytes,bytes.length)
  assert.equal(size.chat_quota_bytes,Math.min(Math.floor(size.quota_bytes/3),500000000))
  await action(C,'聊天记录').click()
  await action(C,'管理云端记录').waitFor()
  await screenshot(C,'storage-cloud')
  await action(C,'本机存储').click()
  await action(C,'管理本机记录').waitFor()
  await screenshot(C,'storage-local')
  console.log('PASS byte-identical mirrored download and separate file + history billing')
  await C.evaluate(()=>Object.defineProperty(window,'showSaveFilePicker',{value:undefined,configurable:true}))
  const [download]=await Promise.all([C.waitForEvent('download'),action(C,'导出备份').click()])
  assert(download.suggestedFilename().endsWith('.padesk-backup'))
  const backup=await readFile(await download.path())
  const lines=backup.toString().trimEnd().split('\n')
  assert.equal(lines.length,5)
  assert.equal(JSON.parse(lines[0]).kind,'padesk-backup')
  for(const value of [first,second,file,draft,password])assert(!backup.includes(value))
  await action(C,'导入备份').waitFor()
  await uploadBackup(C,Buffer.from(lines.slice(0,-1).join('\n')))
  await dialog(C).getByText(/备份损坏/).waitFor()
  assert.equal(await action(C,'确认导入').count(),0)
  await action(C,'返回本机存储').click()
  await uploadBackup(C,Buffer.from([lines[0],lines[2],lines[1],lines[3],lines[4]].join('\n')))
  await dialog(C).getByText(/备份损坏/).waitFor()
  await action(C,'返回本机存储').click()
  await uploadBackup(C,backup)
  await action(C,'确认导入').click()
  await C.getByText('已合并 0 条记录',{exact:true}).waitFor()
  await dismiss(C)
  await storage(B,true)
  await uploadBackup(B,backup)
  await dialog(B).getByText(/当前账号导出的备份/).waitFor()
  await dismiss(B)
  console.log('PASS encrypted backup, truncated and reordered lines rejected before merge, deduplication and account isolation')
  await cloud(C)
  for(const [width,height] of [[360,480],[360,294],[320,294],[390,690]]){
    await C.setViewportSize({width,height})
    await assertLayout(C,'history-drive-'+width+'x'+height)
  }
  await C.setViewportSize({width:950,height:710})
  await action(C,'聊天记录').click()
  await action(C,'管理云端记录').click()
  await dialog(C).locator('[data-mid="'+id+'"] input').check()
  await action(C,'删除所选记录').click()
  await dialog(C).getByText(/1 条 ·/).waitFor()
  await action(C,'取消').click()
  assert(!events.some(([m,u])=>m==='POST'&&u==='/v1/history/cleanup/confirm'))
  await dialog(C).locator('[data-mid="'+id+'"] input').check()
  await action(C,'删除所选记录').click()
  await action(C,'永久删除').click()
  await C.getByText('云端记录已清理',{exact:true}).waitFor()
  await dismiss(C)
  await bubble(C,first).waitFor()
  await bubble(A,first).waitFor()
  const reduced=await cloud(C)
  assert.equal(reduced.chat_count,2)
  assert.equal(reduced.file_used_bytes,bytes.length)
  await dismiss(C)
  assert.equal((await cloud(B)).chat_count,3)
  await dismiss(B)
  await C.reload();await sign(C,owner,password,mobile);await ready(friendRow(C))
  await enterFriend(C,target)
  await bubble(C,first).filter({hasText:'仅本机'}).waitFor(timeout)
  console.log('PASS cloud selection preview, cancellation, release, local copy on re-login, independent remote user and file')
  const D=await open(1050,620)
  await sign(D,owner,password,other)
  await approveDevice(C,D,other)
  await ready(friendRow(D))
  const begin=events.length
  await enterFriend(D,target)
  await bubble(D,second).waitFor(timeout)
  if(process.env.PADESK_TEST_BROWSER!=='webkit'){
    await bubble(D,first).waitFor(timeout)
    assert(events.slice(begin).some(([m,u])=>m==='POST'&&u==='/v1/sessions'))
    assert(events.slice(begin).some(([m,u])=>m==='GET'&&u.startsWith('/v1/history/peer/')))
    assert.equal((await cloud(D)).chat_count,2)
    await dismiss(D)
    console.log('PASS approved sibling restored a released row over real WebRTC without re-upload')
  }else{
    await D.locator('.history .notice').filter({hasText:'本机暂无此条记录'}).waitFor()
    await storage(D,true);await uploadBackup(D,backup)
    await action(D,'确认导入').click()
    await D.getByText('已合并 1 条记录',{exact:true}).waitFor()
    await dismiss(D)
    await bubble(D,first).waitFor()
    console.log('PASS WebKit restored released row only from verified encrypted backup')
  }
  assert.equal(await messages(D).count(),3)
  assert(!leak)
  assert.deepEqual(errors,[])
})
