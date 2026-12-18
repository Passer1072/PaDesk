import assert from 'node:assert/strict'
import fs from 'node:fs/promises'
import {archiveFixture as fixture,sign,action,screenshot} from './fixture.mjs'
import {ready,invite,pair,enterFriend,isDeviceList} from './friend-navigation.mjs'
import {unavailableFileChannel} from './simulated-https.mjs'

assert(!process.env.PADESK_QA_MODE)
process.env.PADESK_QA_BLOCK_SW='1'
const native=process.env.PADESK_TEST_BROWSER!=='webkit'
const close=p=>action(p,'关闭').click()
async function allow(p){
  await action(p,'更多操作').click()
  await action(p,'允许共享直连地址').click()
  await action(p,'允许').click()
  await p.locator('dialog[open]').waitFor({state:'hidden'})
}
await fixture(async({open,code,password,root,events})=>{
  const a=await open(),b=await open(360,480,true)
  const finish=await unavailableFileChannel(b,root,native)
  await sign(a,'sender-owner',password,'书房电脑',code)
  await ready(a.locator('.noPeers'))
  await sign(b,'recipient-member',password,'好友手机',await invite(a,'邀请新成员'))
  await ready(b.locator('.noPeers'))
  await pair(a,b)
  await enterFriend(a,'好友手机')
  await enterFriend(b,'书房电脑')
  const count=(method,part)=>events.filter(([m,p])=>m===method&&p.includes(part)).length
  const saved=b.getByRole('link',{name:'保存文件'})
  const retry=action(b,'继续传输')
  for(const [name,size] of [['小截图.png',219000],['周报.zip',938000]]){
    const [pick]=await Promise.all([a.waitForEvent('filechooser'),action(a,'添加文件').click()])
    const payload=Buffer.alloc(size,0x31)
    await pick.setFiles({name,mimeType:'application/octet-stream',buffer:payload})
    await action(a,'发送').click()
    const card=b.locator('.history .fileCard').filter({hasText:name})
    await card.waitFor({timeout:26000})
    await a.locator('.history [data-mid] [data-file]').filter({hasText:name}).waitFor()
    const sessions=count('POST','/sessions'),checks=count('GET','/direct')
    await card.click()
    if(size===219000){
      await retry.waitFor()
      assert.equal(count('POST','/sessions'),sessions,'no ICE with an unapproved friend')
      await screenshot(b,'friend-download-unavailable')
      await close(b)
      await allow(a)
      await card.click()
      await retry.waitFor()
      assert.equal(count('POST','/sessions'),sessions,'no ICE with one-sided approval')
      await close(b)
      await Promise.all([a.waitForResponse(async r=>isDeviceList(r)&&(await r.json()).devices.some(d=>d.direct_allowed&&d.name==='好友手机')),allow(b)])
      await action(b,'返回设备').click()
      await action(b,'传输记录').first().click()
      await retry.click()
    }
    const preview=b.locator('.jobs .job').filter({hasText:name}).getByRole('button',{name:'查看与保存'})
    await saved.or(retry).or(preview).first().waitFor({timeout:18000})
    if(await preview.isVisible())await preview.click()
    const line=await b.locator('dialog[open]').innerText()
    console.log('size, signals, checks, state',size,count('POST','/sessions')-sessions,count('GET','/direct')-checks,line)
    await screenshot(b,'friend-download-'+size)
    assert.equal(count('GET','/chunks/'),0,'file download must not fall back to HTTPS')
    if(!native){
      await retry.waitFor()
      break
    }
    assert(await saved.isVisible(),'approved peers must be able to retry the original single-block card')
    assert.equal(count('GET','/direct')-checks,2,'recheck transfer authorization per block')
    const [download]=await Promise.all([b.waitForEvent('download'),saved.click()])
    assert.deepEqual(await fs.readFile(await download.path()),payload)
    await close(b)
    if(size===219000)await enterFriend(b,'书房电脑')
  }
  await finish()
  console.log('PASS friend download under blocked public archive, two-party consent, no HTTPS file traffic')
})
