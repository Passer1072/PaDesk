import {action,fixture,out,sign,screenshot} from './fixture.mjs'
import {peer} from './synthetic.mjs'
import assert from 'node:assert/strict'
import {spawn} from 'node:child_process'
import path from 'node:path'
import {once} from 'node:events'
import {createInterface} from 'node:readline'
import {setTimeout as wait} from 'node:timers/promises'
const helper=path.resolve(process.env.PADESK_VIDEO_HELPER??path.join(out,'bridge/video_browser.exe'))
const runtime=path.resolve(process.env.PADESK_VIDEO_QT??path.join(out,process.env.PADESK_TEST_PUBLIC==='1'?'../../../vendor/Qt/bin':'../../vendor/Qt/bin'))
await fixture(async({open,root,code,password,errors})=>{
  const p=await open()
  await sign(p,'video-lab',password,'浏览器查看端',code)
  await p.locator('.noPeers').waitFor()
  const host=await peer(root,p,'video-lab',password)
  await p.locator('.peerList .peer').filter({hasText:host.device.name}).first().click()
  await action(p,'远程桌面').waitFor()
  const requested=process.argv.slice(2)
  for(const mode of (requested.length?requested:['reject','h264','fallback','jpeg'])){
    const start=performance.now()
    await action(p,'远程桌面').click()
    await action(p,'仅查看').click()
    const req=await host.nextSignal('request')
    assert.equal(req.control,false)
    assert.ok(req.formats.includes('jpeg-v1'))
    assert.equal(await p.locator('video.remoteVideo').count(),0)
    if(mode==='reject'){
      await host.signal(req.sid,'reject')
      await p.locator('.viewer').waitFor({state:'hidden'})
      console.log('PASS rejection before creation of any media stream')
      continue
    }
    if(mode!=='jpeg')assert.ok(req.formats.includes('h264-rtp-v1'),'Browser does not advertise H.264; cannot run this test')
    const format=mode==='jpeg'?'jpeg-v1':'h264-rtp-v1'
    const trickle=mode!=='fallback'
    assert.equal(req.trickle,true)
    await host.signal(req.sid,'accept',{format,control:false,...(trickle?{trickle:true}:{})})
    const offer=await host.nextSignal('offer',18000)
    assert.equal(offer.sid,req.sid)
    if(trickle)assert(!offer.sdp.includes('a=candidate:'))
    assert(!offer.sdp.includes('m=audio'))
    assert.equal(offer.sdp.includes('m=video'),mode!=='jpeg')
    if(mode!=='jpeg')assert(offer.sdp.includes('a=recvonly'))
    const args=mode==='h264'?[]:['--'+mode]
    const native=spawn(helper,args,{windowsHide:true,stdio:['pipe','pipe','pipe'],env:{...process.env,PATH:runtime+path.delimiter+process.env.PATH}})
    const done=once(native,'exit')
    const lines=createInterface({input:native.stdout})
    let received,final,media=0
    const answer=new Promise((resolve,reject)=>{
      lines.on('line',line=>{
        const m=JSON.parse(line)
        if(m.sdp)resolve(m.sdp)
        if(m.ready)received=m.format
        if(m.h264||m.jpeg)media=m
        if(m.exit!==undefined)final=m
      })
      native.on('exit',code=>reject(Error('No native SDP. Test adapter exited '+code)))
    })
    try{
      native.stdin.end(JSON.stringify({sdp:offer.sdp})+'\n')
      const sdp=await answer
      if(trickle){
        const stripped=[],candidates=[]
        let mid='',index=-1
        for(const line of sdp.split(/\r?\n/)){
          if(line.startsWith('m='))index++
          if(line.startsWith('a=mid:'))mid=line.slice(6)
          if(line.startsWith('a=candidate:')){
            // libdatachannel emits the BUNDLE candidates once.
            candidates.push({candidate:line.slice(2),sdpMid:mid||'0',sdpMLineIndex:Math.max(0,index)})
          }else if(line!=='a=end-of-candidates')stripped.push(line)
        }
        assert(candidates.length>0)
        const sendIce=async()=>host.signal(req.sid,'ice',{candidates,complete:true})
        if(mode==='jpeg')await sendIce()
        await host.signal(req.sid,'answer',{sdp:stripped.join('\r\n')})
        if(mode!=='jpeg'){await wait(70);await sendIce()}
        // Duplicates and invalid targets must not break the authenticated stream.
        await host.signal(req.sid,'ice',{candidates:[...candidates,{candidate:'bogus',sdpMid:'0'}],complete:true})
      }else await host.signal(req.sid,'answer',{sdp})
      await p.waitForFunction(()=>document.querySelector('canvas.screen')?.width>100&&document.querySelector('.videoState')?.hidden===true,null,{timeout:15000})
      const ms=Math.round(performance.now()-start)
      assert.equal(await action(p,'接管输入').count(),0)
      assert.equal(await action(p,'输入文字').count(),0)
      assert.equal(received,format)
      if(mode!=='jpeg')await p.waitForFunction(()=>document.querySelector('video.remoteVideo')?.videoWidth>0)
      assert.equal(await p.locator('.toast[data-scope=remote]').count(),0)
      await screenshot(p,'video-'+mode)
      await action(p,'画质').click()
      await p.locator('dialog[open]').getByText(mode==='jpeg'?/JPEG/:/H.264/).first().waitFor()
      await action(p,'关闭').click()
      await action(p,'返回聊天').click()
      await p.locator('.minimized').waitFor()
      await action(p,'返回桌面').click()
      await p.setViewportSize({width:360,height:294})
      await screenshot(p,'video-small-'+mode)
      const clipped=await p.locator('.videoTop').evaluate(b=>b.scrollWidth>b.clientWidth)
      assert(!clipped)
      if(mode==='fallback'){
        await p.locator('video.remoteVideo').waitFor({state:'detached',timeout:10000})
        await p.waitForFunction(()=>document.querySelector('canvas.screen')?.width>100&&!document.querySelector('canvas.screen')?.classList.contains('inputLayer'))
        await screenshot(p,'video-fallback-jpeg')
      }else await wait(2450)
      await action(p,'停止远程会话').click()
      await p.locator('.viewer').waitFor({state:'hidden'})
      await p.setViewportSize({width:1240,height:760})
      await Promise.race([done,wait(6000,'adapter timeout',{ref:false}).then(s=>{throw Error(s)})])
      assert.equal(native.exitCode,0)
      assert(final&&final.pongs>0)
      if(mode!=='jpeg')assert(final.h264>20)
      if(mode!=='h264')assert(final.jpeg>0)
      console.log('PASS',mode,'consent to picture ms',ms,'H.264',final.h264,'JPEG',final.jpeg,'pongs',final.pongs)
    }catch(e){
      console.log('Native status',received,media,final,'viewer state',await p.locator('.videoState,.toast').allTextContents())
      await screenshot(p,'video-failure')
      throw e
    }finally{
      if(native.exitCode===null){native.kill();await done}
    }
  }
  assert.deepEqual(errors,[])
})


