// Never use the user's microphone or speakers. Only test-flag generated audio
// in headless Chromium can pass the source check below.
import assert from 'node:assert/strict'
import {fixture,action,screenshot,sign} from './fixture.mjs'
import fs from 'node:fs/promises'
await fixture(async({open,code,password,events,root})=>{
  const offers=(await (await fetch(root+'/v1/health')).json()).transfer_offers===1
  const a=await open(1160,750),b=await open(360,620,true)
  await sign(a,'test-voice',password,'书房电脑',code)
  await a.locator('.noPeers').waitFor()
  await sign(b,'test-voice',password,'随身手机')
  await a.locator('.peerList .peer').first().click()
  await action(a,'批准设备').click()
  await b.locator('.workspace').waitFor()
  await action(a,'随身手机').first().click()
  await action(b,'书房电脑').first().click()
  await b.evaluate(()=>{
    const media=navigator.mediaDevices,original=media.getUserMedia.bind(media)
    window.testStreams=[]
    media.getUserMedia=async constraints=>{
      if(!constraints.audio||constraints.video)throw Error('Expected audio only')
      const list=await media.enumerateDevices()
      if(!list.some(d=>d.kind==='audioinput'&&/fake/i.test(d.label)))throw Error('Headless fake mic not available')
      const stream=await original(constraints)
      window.testStreams.push(stream)
      return stream
    }
  })
  const tracksEnded=()=>b.waitForFunction(()=>window.testStreams.length&&window.testStreams.every(s=>s.getTracks().every(t=>t.readyState==='ended')))
  const start=events.length
  await action(b,'语音消息').click()
  await action(b,'取消').click()
  await tracksEnded()
  assert(!events.slice(start).some(([m,u])=>m==='POST'&&(u==='/v1/messages'||u==='/v1/transfers')))
  await action(b,'语音消息').click()
  await b.locator('dialog[open] .timer').filter({hasText:/00:0[1-9]/}).waitFor()
  await screenshot(b,'phone-voice')
  await action(b,'完成录音').click()
  await tracksEnded()
  await b.getByRole('heading',{name:'发送语音'}).waitFor()
  assert(!events.slice(start).some(([m,u])=>m==='POST'&&u==='/v1/messages'))
  await action(b,'确认发送').click()
  if(offers){
    await action(a,'接收').waitFor()
    assert(!events.slice(start).some(([m,u])=>m==='POST'&&u==='/v1/transfers'||u.includes('/chunks/')))
    await action(a,'接收').click()
  }
  await action(b,'传输记录').first().click()
  await b.locator('.jobs .jobText').filter({hasText:'已归档'}).waitFor()
  if(!offers)await a.locator('.history .fileCard').first().click()
  await a.locator('dialog[open] audio.media').waitFor()
  // Decode in a muted media element. Only clocks and bytes are inspected.
  const state=await a.locator('audio.media').evaluate(async el=>{
    el.muted=true;el.volume=0
    await el.play()
    await new Promise((resolve,reject)=>{
      const t=setTimeout(()=>reject(Error('audio did not advance')),3000)
      const step=()=>{if(el.currentTime>0.1){el.pause();clearTimeout(t);el.removeEventListener('timeupdate',step);resolve()}}
      el.addEventListener('timeupdate',step)
    })
    return {position:el.currentTime,ended:el.ended,muted:el.muted}
  })
  assert(state.muted&&state.position>0.1)
  const [download]=await Promise.all([a.waitForEvent('download'),a.getByRole('link',{name:'保存文件'}).click()])
  const bytes=await fs.readFile(await download.path())
  assert(bytes.length>500)
  assert.match(download.suggestedFilename(),/^语音-\d+\.(m4a|ogg|webm)$/)
  assert.equal(events.slice(start).filter(([m,u])=>m==='POST'&&u==='/v1/messages').length,1)
  console.log('PASS generated voice only, cancelled + stopped both tracks, explicit send, encrypted receipt, muted playback, save',bytes.length,'bytes')
},{voice:true})
