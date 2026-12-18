// Generated archive only, real PaCore accounting and real browser storage.
import assert from 'node:assert/strict'
import {archiveFixture as fixture,action,screenshot,sign} from './fixture.mjs'
const doc=(name,n)=>({name,mimeType:'application/octet-stream',buffer:Buffer.alloc(n,42)})
const independent=doc('保留的原件.bin',12*1024)
const large=doc('窗外的春天.bin',5*1024*1024)
const choose=async(p,button,file)=>{
  const [picker]=await Promise.all([p.waitForEvent('filechooser'),action(p,button).click()])
  await picker.setFiles(file)
}
const close=async p=>action(p,'关闭').click()
const through=async(p,button)=>{
  await action(p,button).click()
  if(button==='发送')await action(p,'传输记录').first().click()
  await p.locator('.jobs .job').first().filter({hasText:/已归档/}).waitFor()
  await close(p)
}
const pieces=p=>p.evaluate(async()=>{
  const open=indexedDB.open('PaDesk-v1')
  const db=await new Promise((resolve,reject)=>{open.onsuccess=()=>resolve(open.result);open.onerror=()=>reject(open.error)})
  const rq=db.transaction('archive').objectStore('archive').getAllKeys()
  const keys=await new Promise((resolve,reject)=>{rq.onsuccess=()=>resolve(rq.result);rq.onerror=()=>reject(rq.error)})
  db.close()
  return keys.filter(k=>k.includes(':piece:')).length
})
await fixture(async({open,code,password,events})=>{
  const a=await open(1100,750),b=await open(390,844,true)
  await sign(a,'test-limit',password,'主设备',code)
  await a.locator('.noPeers').waitFor()
  await sign(b,'test-limit',password,'手机')
  await a.locator('.peerList .peer').first().click()
  await action(a,'批准设备').click()
  await b.locator('.workspace').waitFor()
  await action(a,'手机').first().click()
  const [opening]=await Promise.all([a.waitForResponse(r=>new URL(r.url()).pathname==='/v1/drive'),action(a,'云盘').click()])
  const page=await opening.json()
  if(page.history_sync){
    assert.equal(page.file_quota_bytes,page.quota_bytes-Math.floor(page.quota_bytes/3))
    large.buffer=Buffer.alloc(page.file_quota_bytes-independent.buffer.length,42)
  }
  await choose(a,'上传文件',independent)
  await through(a,'上传')
  await choose(a,'添加文件',doc('旧会话.bin',1024*1024))
  await through(a,'发送')
  const start=events.length
  await choose(a,'添加文件',large)
  await action(a,'发送').click()
  await a.getByRole('heading',{name:'云盘空间不足'}).waitFor()
  assert.match(await a.locator('dialog[open] .warning').innerText(),/需要.*云盘可用/)
  assert(events.slice(start).some(([method,path,q])=>method==='GET'&&path==='/v1/drive'&&q.includes('limit=1')))
  assert(!events.slice(start).some(([method,path])=>method==='POST'&&path==='/v1/transfers'||method==='PUT'))
  assert.equal(await pieces(a),0)
  await action(a,'管理云盘').click()
  await action(a,'下载 '+independent.name).waitFor()
  await action(a,'一键清理').click()
  await a.getByText('永久删除聊天附件',{exact:true}).waitFor()
  await a.getByText(/^1 个文件/).waitFor()
  await action(a,'取消').click()
  await action(a,'下载 '+independent.name).waitFor()
  assert.equal(await a.locator('.driveRow').count(),2)
  assert(!events.some(([,path])=>path.endsWith('/cleanup/confirm')))
  await action(a,'一键清理').click()
  await action(a,'确认永久删除').click()
  await action(a,'下载 '+independent.name).waitFor()
  assert.equal(await a.locator('.driveRow').count(),1)
  await close(a)
  await action(a,'传输记录').first().click()
  await through(a,'继续传输')
  await action(a,'云盘').click()
  await action(a,'下载 '+large.name).waitFor()
  await a.getByText('已满，请清理',{exact:true}).waitFor()
  assert(await action(a,'上传文件').isDisabled())
  assert(await action(a,'上传文件夹').isDisabled())
  assert.equal(await a.locator('.driveRow').count(),2)
  assert.equal(await pieces(a),0)
  for(const height of [480,294]){
    await a.setViewportSize({width:360,height})
    await a.waitForTimeout(250)
    const geometry=await a.locator('dialog[open]').evaluate(d=>{
      const list=d.querySelector('.driveList').getBoundingClientRect(),one=d.querySelector('.driveRow').getBoundingClientRect()
      const summary=d.querySelector('.driveSummary').getBoundingClientRect()
      const clean=d.querySelector('button[aria-label="一键清理"]'),button=clean.getBoundingClientRect()
      return [one.top>=list.top-.5,one.bottom<=list.bottom+.5,one.bottom<=innerHeight,summary.top>=0,
        list.top>=summary.bottom,clean.contains(document.elementFromPoint(button.x+button.width/2,button.y+button.height/2))]
    })
    await screenshot(a,'drive-full-360x'+height)
    if(!geometry.every(Boolean)){
      console.log(await a.locator('dialog[open]').evaluate(d=>{
        const el=d.querySelector('button[aria-label="一键清理"]'),r=el.getBoundingClientRect()
        return [innerWidth,innerHeight,visualViewport.width,visualViewport.height,visualViewport.scale,
          r.toJSON(),document.elementsFromPoint(r.x+r.width/2,r.y+r.height/2).map(el=>el.tagName+'.'+el.className)]
      }))
    }
    assert(geometry.every(Boolean),height+' '+JSON.stringify(geometry))
  }
  await a.setViewportSize({width:1100,height:750})
  await close(a)
  await choose(a,'添加文件',doc('最后一个字节.bin',1))
  await action(a,'发送').click()
  await a.getByRole('heading',{name:'云盘空间不足'}).waitFor()
  await action(a,'管理云盘').click()
  await action(a,'下载 '+large.name).waitFor()
  assert.equal(await a.locator('.driveRow').count(),2)
  assert.equal(events.filter(([,path])=>path.endsWith('/cleanup/confirm')).length,1)
  console.log('PASS quota preflight without encryption, cleanup cancel + confirm, original kept, retry, exact fill, 1-byte overflow, two compact sizes')
},{quota:independent.buffer.length+large.buffer.length})

