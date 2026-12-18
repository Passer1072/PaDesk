// A non-local, reserved HTTPS origin intercepted entirely in Playwright.
// No external requests or ICE servers. Peer mode uses local host candidates
// only, with a failed archive offer to exercise a real device data channel.
import assert from 'node:assert/strict'

export async function unavailableFileChannel(p,root,peer=false,small=false,simulate={}){
  assert(!process.env.PADESK_QA_MODE)
  assert.equal(process.env.PADESK_QA_BLOCK_SW,'1')
  assert.match(root,/^http:\/\/127\.0\.0\.1:\d+$/)
  const site='https://app.example.invalid'
  const context=p.context()
  const denied=[]
  let closing=false
  await context.route('**/*',async route=>{
    const req=route.request(),url=new URL(req.url())
    if(url.origin!==site){denied.push(url.protocol);return route.abort()}
    // Windows WebKit reports local object-URL preview loads to this router.
    // Keep these in the browser, never forward the embedded URL to a host.
    if(url.protocol==='blob:')return route.continue()
    if(url.protocol!=='https:'){denied.push(url.protocol);return route.abort()}
    if(peer&&url.pathname==='/v1/rtc/offer'){
      simulate.offers=(simulate.offers??0)+1
      return route.fulfill({status:simulate.offerStatus??503,json:{error:'unavailable',message:'测试归档通道不可用'}})
    }
    if(url.pathname==='/v1/events')url.searchParams.set('wait_ms','100')
    const headers=await req.allHeaders()
    delete headers.host
    delete headers['content-length']
    if(headers.origin)headers.origin=root
    if(headers.referer)headers.referer=root+'/'
    const response=await context.request.fetch(root+url.pathname+url.search,{
      method:req.method(),headers,data:req.postDataBuffer()??undefined,maxRedirects:0
    }).catch(()=>null)
    if(!response){
      // Closing a test on failure cancels outstanding long polls. Do not
      // replace the original assertion with a second asynchronous error.
      if(!closing||req.method()!=='GET'||url.pathname!=='/v1/events')denied.push('interrupted '+req.method()+' '+url.pathname.split('/')[2])
      return route.abort().catch(()=>{})
    }
    if(!small&&/^\/v1\/auth\/(me|login|register|opaque\/finish)$/.test(url.pathname)&&response.ok()){
      const data=await response.json()
      if(data.user)delete data.user.small_file_bytes
      return route.fulfill({response,json:data})
    }
    if(simulate.resume&&url.pathname==='/v1/transfers'&&req.method()==='POST'&&response.ok()){
      const body=await response.json()
      if(body.chunks===2){
        simulate.resume=false
        return route.fulfill({response,json:{...body,received:[0]}})
      }
    }
    if(simulate.hold&&url.pathname.endsWith('/fallback')&&req.method()==='GET'&&response.ok())await simulate.hold
    if(simulate.corrupt&&url.pathname.endsWith('/fallback')&&req.method()==='GET'&&response.ok()){
      simulate.corrupt=false
      return route.fulfill({response,headers:{...response.headers(),'x-chunk-sha256':'0'.repeat(64)}})
    }
    await route.fulfill({response})
  })
  await p.addInitScript(allowPeer=>{
    window.attempts=0
    if(allowPeer&&typeof window.RTCPeerConnection==='function'){
      window.RTCPeerConnection=class extends window.RTCPeerConnection {
        constructor(options){super({...options,iceServers:[]});window.attempts++}
      }
      return
    }
    window.RTCPeerConnection=class {constructor(){window.attempts++;throw Error('模拟直连失败')}}
  },peer)
  await p.goto(site)
  assert.equal(await p.evaluate(()=>location.origin),site)
  return async()=>{
    closing=true
    await p.goto('about:blank')
    await context.unrouteAll({behavior:'wait'})
    assert.deepEqual(denied,[],'unexpected request outside the simulated HTTPS origin')
  }
}
