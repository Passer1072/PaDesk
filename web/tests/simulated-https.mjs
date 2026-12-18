// A non-local, reserved HTTPS origin intercepted entirely in Playwright.
// Never open a connection to an outside origin or allow an ICE gathering.
import assert from 'node:assert/strict'

export async function unavailableFileChannel(p,root){
  assert(!process.env.PADESK_QA_MODE)
  assert.equal(process.env.PADESK_QA_BLOCK_SW,'1')
  assert.match(root,/^http:\/\/127\.0\.0\.1:\d+$/)
  const site='https://app.example.invalid'
  const context=p.context()
  const denied=[]
  await context.route('**/*',async route=>{
    const req=route.request(),url=new URL(req.url())
    if(url.origin!==site){denied.push(url.protocol);return route.abort()}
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
      denied.push('interrupted '+req.method())
      return route.abort().catch(()=>{})
    }
    await route.fulfill({response})
  })
  await p.addInitScript(()=>{
    window.attempts=0
    window.RTCPeerConnection=class {constructor(){window.attempts++;throw Error('模拟直连失败')}}
  })
  await p.goto(site)
  assert.equal(await p.evaluate(()=>location.origin),site)
  return async()=>{
    await p.goto('about:blank')
    await context.unrouteAll({behavior:'wait'})
    assert.deepEqual(denied,[],'unexpected request outside the simulated HTTPS origin')
  }
}
