import assert from 'node:assert/strict'
import {randomBytes,createHash} from 'node:crypto'
import fs from 'node:fs/promises'
import {action,fixture,sign} from './fixture.mjs'
import {invite,pair,ready,enterFriend} from './friend-navigation.mjs'

const archive=process.env.PACORE_TEST_BEFORE_OFFERS
assert(archive&&!process.env.PADESK_QA_MODE)
const digest=b=>createHash('sha256').update(b).digest('hex')
const wait={timeout:28000}
await fixture(async({open,root,code,password,events,stub,upgrade})=>{
  const old=await (await fetch(root+'/v1/health')).json()
  assert(old.opaque===1&&old.history_sync===1&&!old.transfer_offers)
  const a=await open(),b=await open()
  await sign(a,'legacy-pack',password,'原发送设备',code)
  await ready(a.locator('.noPeers'))
  await sign(b,'legacy-desk',password,'原目标设备',await invite(a,'邀请新成员'))
  await ready(b.locator('.noPeers'));await pair(a,b);await enterFriend(a,'原目标设备')
  const name='旧版保留任务.bin',data=randomBytes(4194304+2025)
  const [chooser]=await Promise.all([a.waitForEvent('filechooser'),action(a,'添加文件').click()])
  await chooser.setFiles({name,mimeType:'application/octet-stream',buffer:data})
  stub.failChunk=2
  const [reserved]=await Promise.all([
    a.waitForResponse(r=>r.request().method()==='POST'&&new URL(r.url()).pathname==='/v1/transfers'),
    action(a,'发送').click()
  ])
  const tid=reserved.request().postDataJSON().id
  assert(tid&&reserved.ok())
  await action(a,'重试发送').waitFor(wait)
  assert.equal(events.filter(([m,url])=>m==='PUT'&&url.endsWith('/chunks/0')).length,1)
  await Promise.all([a.reload(),b.reload()])
  await upgrade()
  assert.equal((await (await fetch(root+'/v1/health')).json()).transfer_offers,1)
  const boundary=events.length
  await sign(a,'legacy-pack',password,'原发送设备');await enterFriend(a,'原目标设备')
  await action(a,'重试发送').waitFor(wait)
  await sign(b,'legacy-desk',password,'原目标设备');await enterFriend(b,'原发送设备')
  await a.waitForTimeout(10600)
  assert.equal(await b.locator('.fileCard').count(),0)
  assert.equal(events.slice(boundary).filter(([m,url])=>m==='PUT'||m==='POST'&&
    (url.includes('/offer/')||url==='/v1/messages'||url==='/v1/transfers'||url.endsWith('/commit'))).length,0,
    'Neither a restored queue nor a timer may publish an old transfer')
  const [posted]=await Promise.all([
    a.waitForResponse(r=>r.request().method()==='POST'&&new URL(r.url()).pathname==='/v1/messages'),
    action(a,'重试发送').click()
  ])
  const sent=posted.request().postDataJSON()
  assert(posted.ok())
  assert.equal(sent.transfer_id,tid)
  assert.equal(sent.offer_size,undefined)
  assert.equal(sent.offer_direct,undefined)
  const target=b.locator('.history .fileCard').filter({hasText:name})
  await target.waitFor(wait)
  assert.equal(events.filter(([m,url])=>m==='PUT'&&url.endsWith('/chunks/0')).length,1)
  assert.equal(events.filter(([m,url])=>m==='GET'&&url.includes('/chunks/')).length,0)
  assert.equal(events.filter(([m,url])=>m==='POST'&&url==='/v1/messages').length,1)
  await target.click()
  const [download]=await Promise.all([b.waitForEvent('download'),b.getByRole('link',{name:'保存文件'}).click(wait)])
  assert.equal(digest(await fs.readFile(await download.path())),digest(data))
  assert(!events.some(([m,url])=>m==='POST'&&url.includes('/offer/')))
  console.log('PASS real pre-offer upgrade, paused upload intact after timer and login, no conversion, explicit manual continuation with the same ID and no duplicate first block')
},{upgradeFrom:archive})
