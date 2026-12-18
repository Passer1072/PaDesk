// Isolated iPhone-size web app check. Playwright does not install a Safari
// Home Screen app or simulate the OS's app-specific Keychain/storage policy.
import assert from 'node:assert/strict'
import {fixture,action,sign} from './fixture.mjs'

assert(!process.env.PADESK_QA_MODE, 'Local, temporary PaCore only')
await fixture(async({open,root,events,code,password})=>{
  const phone=await open(390,844,true)
  const install=await phone.evaluate(async()=>{
    const meta=name=>document.querySelector('meta[name="'+name+'"]')?.content
    const href=rel=>document.querySelector('link[rel="'+rel+'"]')?.href
    const manifest=await fetch(href('manifest'))
    const props=await manifest.json()
    const png=async url=>{
      const img=new Image()
      img.src=url
      if(new URL(img.src).origin!==location.origin)throw new Error('Non-local icon')
      await img.decode()
      return [img.naturalWidth,img.naturalHeight].join('x')
    }
    const icons=props.icons.filter(i=>i.type==='image/png')
    return {props,mime:manifest.headers.get('Content-Type'),capable:meta('apple-mobile-web-app-capable'),
      name:meta('apple-mobile-web-app-title'),touch:await png(href('apple-touch-icon')),
      declared:icons.map(i=>i.sizes),observed:await Promise.all(icons.map(i=>png(i.src)))}
  })
  assert.equal(install.capable,'yes')
  assert.equal(install.name,'PaDesk')
  assert.equal(install.touch,'180x180')
  assert.match(install.mime,/application\/manifest\+json/)
  assert.equal(install.props.display,'standalone')
  assert.equal(install.props.short_name,install.name)
  assert.deepEqual(install.declared,['192x192','512x512'])
  assert.deepEqual(install.observed,install.declared)
  for(const k of ['id','start_url','scope'])assert.equal(install.props[k],'/')
  for(const [width,height] of [[320,568],[375,667],[667,375],[390,844],[844,390],[430,932]]){
    await phone.setViewportSize({width,height})
    const report=await phone.evaluate(async()=>{
      await new Promise(r=>requestAnimationFrame(()=>requestAnimationFrame(r)))
      const recovery=document.getElementById('auth-本机原密码')
      const hidden=!!recovery&&!recovery.getClientRects().length&&!recovery.required&&!recovery.value
      return {over:document.documentElement.scrollWidth-innerWidth,hidden,fields:[...document.querySelectorAll('form input:not(#auth-本机原密码), form button.submit')].map(el=>{
        const rect=el.getBoundingClientRect()
        return rect.left>=0&&rect.right<=innerWidth+1&&rect.width>100&&rect.height>=30
      })}
    })
    assert(report.hidden&&report.over<=1 && report.fields.length===4 && report.fields.every(Boolean), JSON.stringify({width,height,report}))
  }
  assert.equal(events.length,0)
  console.log('PASS Apple touch icon, manifest, six portrait and landscape login sizes')
  // Reopen at the manifest start URL using the same origin's persistent state.
  // A separate private window must not silently inherit this approval.
  const owner=await open()
  await sign(owner,'iphone-test',password,'测试电脑',code)
  await owner.locator('.noPeers').waitFor()
  await sign(phone,'iphone-test',password,'测试 iPhone')
  await phone.locator('.pendingPanel').waitFor()
  await owner.locator('.peerList .peer').first().click()
  const fingerprint=await phone.locator('.fingerprint').textContent()
  assert.equal(fingerprint,await owner.locator('.fingerprint').textContent())
  await action(owner,'批准设备').click()
  await phone.locator('.workspace').waitFor()
  await action(owner,'测试 iPhone').first().click()
  await owner.locator('.composerText').waitFor()
  const context=phone.context()
  await phone.close()
  const fresh=await context.newPage()
  fresh.setDefaultTimeout(20000)
  await fresh.goto(new URL(install.props.start_url,root).href)
  await fresh.locator('.authForm').waitFor()
  assert.equal(await fresh.locator('[name="password"]').inputValue(),'')
  await sign(fresh,'iphone-test',password,'测试 iPhone')
  await fresh.locator('.workspace').waitFor()
  await action(fresh,'测试电脑').first().click()
  await fresh.locator('.composerText').fill('手机重新打开后发送')
  await action(fresh,'发送').click()
  await owner.locator('.history').getByText('手机重新打开后发送',{exact:true}).first().waitFor()
  const separate=await open(375,667,true)
  await sign(separate,'iphone-test',password,'测试 iPhone')
  await separate.locator('.pendingPanel').waitFor()
  assert.notEqual(fingerprint,await separate.locator('.fingerprint').textContent())
  console.log('PASS reopen, no stored password in form, device approval preserved, message received, independent context requires approval')
})
