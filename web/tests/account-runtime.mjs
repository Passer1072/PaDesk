// Run the bundled Worker/WASM with a one-use synthetic challenge. A malformed
// reply must stop the exchange before finish and cannot opt into old auth.
import assert from 'node:assert/strict'
import {randomUUID} from 'node:crypto'
import {action,fixture} from './fixture.mjs'

assert(!process.env.PADESK_QA_MODE)
await fixture(async({open,code,password})=>{
  const p=await open(390,730)
  let malformed=false,requests=0,wrongPath=false,unexpected=false
  await p.route('**/v1/auth/**',async route=>{
    const req=route.request(),path=new URL(req.url()).pathname
    if(path==='/v1/auth/challenge'){
      const result=await route.fetch()
      const {box,id}=await result.json()
      return route.fulfill({json:malformed?{id,box}:{id,box,opaque:1,required:true}})
    }
    if(path==='/v1/auth/opaque/start'){
      const text=req.postData(),data=req.postDataJSON()
      if(text.includes(password)||Object.keys(data).some(k=>['password','key','state','new_password'].includes(k))||
        data.mode!=='register'||typeof data.request.registration!=='string'||!data.proof)unexpected=true
      requests++
      return route.fulfill({json:{id:randomUUID(),reply:{}}})
    }
    wrongPath=true
    return route.fulfill({status:400,json:{error:'invalid_request'}})
  })
  await action(p,'使用邀请码注册').click()
  const field=p.locator('.authForm')
  await field.locator('[name="username"]').fill('runtime-qa')
  await field.locator('[name="password"]').fill(password)
  await field.getByLabel('邀请码',{exact:true}).fill(code)
  await field.locator('.submit').click()
  await field.locator('.errorText').filter({hasText:'账号验证失败'}).waitFor({timeout:24000})
  assert.equal(requests,1)
  assert(!wrongPath&&!unexpected)
  malformed=true
  await field.locator('.submit').click()
  await field.locator('.errorText').filter({hasText:'协议不匹配'}).waitFor()
  assert.equal(requests,1)
  assert(!wrongPath&&!unexpected)
  assert.equal(await p.locator('.workspace').count(),0)
  console.log('PASS bundled OPAQUE Worker starts under deployment CSP, rejects invalid response and subsequent downgrade')
})
