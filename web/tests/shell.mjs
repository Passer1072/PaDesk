// No live login. Ensure a complete, coherent static shell on the next visit.
import assert from 'node:assert/strict'
import {fixture,action,sign} from './fixture.mjs'
await fixture(async({open,events})=>{
  const p=await open(390,844,true)
  const initial=await p.evaluate(()=>({
    scripts:[...document.scripts].map(s=>s.src),resources:performance.getEntriesByType('resource')
      .filter(r=>r.initiatorType==='script').map(v=>new URL(v.name).pathname),
    ctrl:!!navigator.serviceWorker.controller
  }))
  assert.equal(initial.scripts.length,1)
  assert.match(initial.scripts[0],/\/assets\/index-\S+\.js$/)
  assert(!initial.resources.some(x=>/\/(?:keys|crypto|client)-/.test(x)))
  assert(!initial.ctrl,'do not replace the controller underneath a live page')
  const cached=await p.evaluate(async()=>{
    await Promise.race([navigator.serviceWorker.ready,new Promise((_,reject)=>setTimeout(()=>reject(Error('worker activation timed out')),18000))])
    const names=(await caches.keys()).filter(x=>x.startsWith('padesk-shell-'))
    if(names.length!==1)return []
    const bucket=await caches.open(names[0])
    return (await bucket.keys()).map(k=>new URL(k.url).pathname)
  })
  for(const n of ['index','client','keys','crypto'])assert.equal(cached.filter(u=>u.startsWith('/assets/'+n+'-')&&u.endsWith('.js')).length,1,n)
  assert.equal(cached.filter(u=>/^\/assets\/account-engine-.+\.wasm$/.test(u)).length,1)
  assert.equal(cached.filter(u=>/^\/assets\/account-worker-.+\.js$/.test(u)).length,1)
  assert(cached.includes('/index.html')&&cached.includes('/manifest.webmanifest'))
  assert(!cached.some(k=>k.includes('/v1/')))
  await p.reload({waitUntil:'domcontentloaded',timeout:25000})
  await p.locator('.authForm').waitFor()
  assert(await p.evaluate(()=>!!navigator.serviceWorker.controller))
  await p.context().setOffline(true)
  try{
    await p.reload({waitUntil:'domcontentloaded',timeout:25000})
    await action(p,'使用邀请码注册').click()
    await p.getByLabel('本机名称',{exact:true}).fill('仅验证离线界面')
    await action(p,'返回登录').click()
    assert.equal(await p.locator('.authForm').count(),1)
    assert.equal(events.length,0,'No credentials, API request or transfer may be cached')
  }finally{await p.context().setOffline(false)}
  console.log('PASS small login entry, deferred crypto, worker upgrade lifecycle, cached offline shell and no stored API responses',cached.length)
})

await fixture(async({open,events,stub,root,code,password})=>{
  const p=await open(360,294)
  await p.evaluate(()=>localStorage.setItem('test-sentinel','present'))
  stub.updateRequired=true
  await p.locator('[name=username]').fill('fresh-qa')
  await p.locator('[name=password]').fill(password)
  await action(p,'登录').click()
  const refresh=action(p,'更新网页')
  await refresh.waitFor({timeout:18000})
  assert.equal(await p.locator('[name=password]').inputValue(),'')
  assert.equal(await p.evaluate(()=>document.activeElement.getAttribute('aria-label')),'更新网页')
  assert.equal(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),true)
  assert(!events.some(([,u])=>/login|register|opaque/.test(u)))
  stub.updateRequired=false
  const nav=p.waitForRequest(r=>r.isNavigationRequest()&&r.url().startsWith(root+'/?v='))
  await refresh.click()
  const request=await nav
  assert.match(request.url().slice(root.length),/^\/\?v=\d+$/)
  await p.waitForLoadState('domcontentloaded')
  await action(p,'登录').waitFor()
  assert.equal(p.url(),root+'/')
  assert.equal(await p.evaluate(()=>localStorage.getItem('test-sentinel')),'present')
  await sign(p,'fresh-qa',password,'测试网页',code)
  await p.locator('.noPeers').waitFor()
  console.log('PASS compact update action, same-origin navigation, preserved storage and new login')
})
