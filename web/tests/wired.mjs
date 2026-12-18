// Local-only development harness, run by the disposable Ubuntu/Docker lab.
import assert from 'node:assert/strict'
import {fixture,action,sign} from './fixture.mjs'
import {randomBytes,createHash} from 'node:crypto'
import fs from 'node:fs/promises'
import path from 'node:path'
const hash=b=>createHash('sha256').update(b).digest('hex')
assert.equal(process.env.PADESK_QA_MODE,'wired')
await fixture(async({open,code,password,events,errors,tmp,root})=>{
  const offers=(await (await fetch(root+'/v1/health')).json()).transfer_offers===1
  const a=await open(),b=await open(390,844,true)
  const idle=process.env.PADESK_QA_IDLE==='1'
  if(idle)await a.evaluate(()=>{
    window.idleAudit={time:[],pcs:0,access:0}
    const runtime=RTCRtpReceiver.getCapabilities.bind(RTCRtpReceiver)
    RTCRtpReceiver.getCapabilities=kind=>{
      const start=performance.now()
      try{return runtime(kind)}finally{window.idleAudit.time.push(Math.round(performance.now()-start))}
    }
    window.RTCPeerConnection=new Proxy(RTCPeerConnection,{construct(target,args){
      window.idleAudit.pcs++;return Reflect.construct(target,args)
    }})
    for(const k of ['getUserMedia','getDisplayMedia'])if(navigator.mediaDevices?.[k]){
      navigator.mediaDevices[k]=async()=>{window.idleAudit.access++;throw Error('No media in a file test')}
    }
  })
  await sign(a,'lab-user',password,'桌面测试',code)
  await a.locator('.noPeers').waitFor()
  if(idle){
    await action(a,'云盘').click()
    await a.locator('.cloudSheet').waitFor()
    await a.waitForTimeout(1850)
    assert.deepEqual(await a.evaluate(()=>window.idleAudit),{time:[],pcs:0,access:0})
    await action(a,'关闭').click()
    try{await a.waitForFunction(()=>window.idleAudit.time.length>0,undefined,{timeout:8500,polling:350})}
    catch(e){
      console.log('Waiting for input idle',await a.evaluate(()=>[document.hidden,document.activeElement.tagName,!!document.querySelector('dialog[open],.viewer'),window.idleAudit]))
      throw e
    }
    const audit=await a.evaluate(()=>window.idleAudit)
    assert.equal(audit.pcs,0);assert.equal(audit.access,0);assert.equal(audit.time.length,1)
    assert(!events.some(([m,p])=>p.endsWith('/rtc/offer')||m==='POST'&&p.endsWith('/sessions')))
    console.log('PASS idle-only capability lookup (ms)',audit.time,'no PeerConnection, requests for media or SDP')
  }
  await sign(b,'lab-user',password,'手机测试')
  await a.locator('.peerList .peer').first().click()
  await action(a,'批准设备').click()
  await b.locator('.workspace').waitFor()
  await action(a,'手机测试').first().click()
  await action(b,'桌面测试').first().click()
  const size=(Number(process.env.PADESK_QA_MIB)||12)*1024*1024+135
  const file=randomBytes(size)
  const name='有线直连测试.bin'
  const [input]=await Promise.all([a.waitForEvent('filechooser'),action(a,'添加文件').click()])
  const payload=path.join(tmp,name)
  await fs.writeFile(payload,file,{flag:'wx'})
  await input.setFiles(payload)
  await a.locator('.draftItem').waitFor()
  const observe=p=>p.evaluate(()=>{
    if(!PerformanceObserver.supportedEntryTypes.includes('longtask'))return
    const after=window.qaStart=performance.now()
    window.stalls=[];window.longFrames=[]
    if(PerformanceObserver.supportedEntryTypes.includes('long-animation-frame'))
      new PerformanceObserver(l=>{for(const e of l.getEntries()){
        if(e.startTime<after||e.duration<100)continue
        const s=e.scripts.sort((a,b)=>b.duration-a.duration)[0]
        window.longFrames.push([Math.round(e.startTime-after),Math.round(e.duration),s?.invokerType,s?.sourceFunctionName,
          s?.sourceURL?.split('/').at(-1)?.split('-')[0],s?.sourceCharPosition])
      }}).observe({type:'long-animation-frame'})
    new PerformanceObserver(l=>window.stalls.push(...l.getEntries().filter(e=>e.startTime>=after).map(e=>Math.round(e.duration)))).observe({type:'longtask'})
  })
  const delays=p=>p.evaluate(()=>[window.stalls?.length??-1,Math.max(0,...(window.stalls||[])),window.longFrames?.slice(0,3)])
  await observe(a)
  const start=performance.now()
  await action(a,'发送').click()
  const wait=async(p,selector)=>{
    try{
      const element=selector.or(p.locator('dialog[open] .errorText')).first()
      await element.waitFor({timeout:60000})
      if(await p.locator('dialog[open] .errorText').count())throw Error('did not complete')
    }catch{
      const reason=await p.locator('dialog[open] .errorText').first().textContent({timeout:1000}).catch(()=>'timeout')
      throw Error('WebRTC lab: '+reason.slice(0,120))
    }
  }
  await wait(a,a.locator('.history [data-mid] [data-file]').filter({hasText:name}))
  if(offers){
    const sender=a.locator('.history .bubble.hasFile').filter({hasText:name})
    await action(sender,'立即发送').click()
    await wait(a,sender.filter({hasText:'已归档'}))
    await wait(b,action(b,'下载'))
    assert(!events.some(([,url])=>url.endsWith('/offer/accept')))
  }
  const up=performance.now()-start,upStalls=await delays(a)
  if(process.env.PADESK_QA_PROFILE==='1')console.log('trace',await a.evaluate(()=>performance.getEntriesByType('mark')
    .filter(e=>e.name.startsWith('p:')).map((e,i,x)=>[e.name.split(':').at(-1),Math.round(e.startTime-window.qaStart),Math.round((x[i+1]?.startTime??e.startTime)-e.startTime)]).filter(v=>v[2]>=30).slice(0,28)))
  assert(events.some(([m,u])=>m==='POST'&&u==='/v1/rtc/offer'))
  await b.locator('.history .fileCard').filter({hasText:name}).waitFor()
  assert.equal(await a.locator('dialog[open]').count(),0)
  await action(a,'我的账号').click()
  await action(a,'退出登录').click()
  await action(a,'退出登录').click()
  await a.locator('.authForm').waitFor()
  await observe(b)
  const d0=performance.now()
  await b.locator('.history .fileCard').filter({hasText:name}).click()
  const save=b.getByRole('link',{name:'保存文件'})
  await wait(b,save)
  const down=performance.now()-d0,downStalls=await delays(b)
  const [download]=await Promise.all([b.waitForEvent('download'),save.click()])
  const bytes=await fs.readFile(await download.path())
  assert.equal(hash(file),hash(bytes))
  const exchanges=events.filter(([m,u])=>m==='POST'&&u==='/v1/rtc/offer')
  assert(exchanges.length>=2&&exchanges.length<=4)
  console.log('SDP + ICE requests',exchanges.length)
  assert.equal(events.filter(([,u])=>u.includes('/chunks/')).length,0)
  console.log('PASS WebRTC, isolated Ubuntu Docker, no HTTP file blocks, sender signout, SHA-256 verified')
  console.log('Encrypted bytes',size,idle?'after idle upload ms':'cold upload ms',Math.round(up),'download ms',Math.round(down),'MiB/s incl. encryption, IndexedDB, signaling and UI',...[up,down].map(ms=>(size/1048576*1000/ms).toFixed(2)))
  console.log('Long tasks (count, worst ms) upload',upStalls,'download',downStalls)
  assert.deepEqual(errors,[])
})







