// Both generations are local release files. All identities are created in this test.
import assert from 'node:assert/strict'
import {fixture,sign} from './fixture.mjs'

const upgradeFrom=process.env.PACORE_TEST_LEGACY_BIN, oldShell=process.env.PADESK_TEST_LEGACY_WEB
assert(upgradeFrom&&oldShell&&!process.env.PADESK_QA_MODE)
const account='upgradeqa',device='网页验收'
const entry=p=>p.locator('script[type=module]').getAttribute('src')
await fixture(async({open,root,upgrade,events,code,password})=>{
  const p=await open()
  const old=await entry(p)
  await p.evaluate(()=>navigator.serviceWorker.ready.then(()=>true))
  await sign(p,account,password,device,code)
  await p.locator('.noPeers').waitFor()
  // An older page stays open during deployment. It prevents activation of
  // the new worker, just as another desktop tab or an installed PWA can.
  await p.reload()
  await p.locator('form.authForm').waitFor()
  assert(await p.evaluate(()=>!!navigator.serviceWorker.controller))
  const hold=await p.context().newPage()
  await hold.goto(root)
  await hold.locator('form.authForm').waitFor()
  await p.evaluate(()=>{
    const id=Object.keys(localStorage).find(x=>/^padesk\.1\.[a-f0-9]{64}$/i.test(x))
    if(!id)throw Error('missing test identity')
    sessionStorage.setItem('retained-test-record',localStorage.getItem(id))
  })
  await hold.evaluate(()=>{
    window.oldWorker=navigator.serviceWorker.controller
    document.querySelector('[name=username]').value='form-in-another-tab'
  })
  await upgrade()
  events.length=0
  await p.reload()
  await p.locator('form.authForm').waitFor()
  assert.equal(await entry(p),old)
  await p.locator('[name=username]').fill(account)
  await p.locator('[name=password]').fill(password)
  const reply=p.waitForResponse(r=>new URL(r.url()).pathname==='/v1/auth/login')
  await p.locator('.submit').click()
  assert.equal((await reply).status(),426)
  await p.getByText('请更新 PaDesk 后重新登录',{exact:true}).waitFor()
  console.log('PASS reproduced 426 on the previous shell with a second tab open')
  events.length=0
  await p.goto(root+'/?v=0.2.8')
  await p.locator('form.authForm').waitFor()
  assert.notEqual(await entry(p),old)
  assert.equal(await p.getByLabel('本机名称',{exact:true}).inputValue(),device)
  await sign(p,account,password,device)
  await p.locator('.noPeers').waitFor()
  assert(events.some(([,u])=>u==='/v1/auth/opaque/finish'))
  assert(!events.some(([,u])=>u==='/v1/auth/login'||u==='/v1/messages'))
  assert(await p.evaluate(()=>Object.values(localStorage).includes(sessionStorage.getItem('retained-test-record'))))
  console.log('PASS same origin refresh, same device record, OPAQUE login, no legacy retry or message')
  // The new worker must activate even with a legacy window, without
  // navigating it or discarding drafts. An ordinary reload must then use
  // the current HTML. The already signed-in page stays signed in.
  await hold.evaluate(async()=>{await (await navigator.serviceWorker.getRegistration()).update()})
  await hold.waitForFunction(()=>navigator.serviceWorker.controller&&navigator.serviceWorker.controller!==window.oldWorker)
  assert.equal(await entry(hold),old)
  assert.equal(await hold.locator('[name=username]').inputValue(),'form-in-another-tab')
  await hold.reload()
  await hold.locator('.authForm').waitFor()
  assert.equal(await entry(hold),await entry(p))
  assert.equal(p.url(),root+'/')
  assert(await p.locator('.noPeers').isVisible())
  assert(!events.some(([,u])=>u==='/v1/auth/logout'))
  console.log('PASS worker activated with two tabs, inactive form retained, normal refresh loaded new shell, no sign-out')
  await hold.close()
},{upgradeFrom,oldShell})
