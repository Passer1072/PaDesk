import {archiveFixture as fixture,sign,action} from './fixture.mjs'
import {randomBytes,createHash} from 'node:crypto'
import fs from 'node:fs/promises'
import assert from 'node:assert/strict'
const digest=b=>createHash('sha256').update(b).digest('hex')
await fixture(async({open,code,password,events,stub})=>{
  const a=await open(),b=await open(390,844,true)
  await sign(a,'direct-lab',password,'上传端',code)
  await a.locator('.noPeers').waitFor()
  await sign(b,'direct-lab',password,'下载端')
  await a.locator('.peerList .peer').first().click()
  await action(a,'批准设备').click()
  await b.locator('.workspace').waitFor()
  await action(a,'下载端').first().click()
  await action(b,'上传端').first().click()
  const count=(m,part)=>events.filter(([method,path])=>method===m&&path.includes(part)).length
  for(const fail of [false,true]){
    const name=(fail?'读源失败自动回档':'授权直传')+'.bin'
    const payload=randomBytes(4*4194304+317)
    const [chooser]=await Promise.all([a.waitForEvent('filechooser'),action(a,'添加文件').click()])
    await chooser.setFiles({name,mimeType:'application/octet-stream',buffer:payload})
    await action(a,'发送').click()
    const card=b.locator('.history .fileCard').filter({hasText:name})
    await card.waitFor({timeout:20000})
    await a.locator('.history [data-mid] [data-file]').filter({hasText:name}).waitFor()
    assert.equal(await a.locator('dialog[open]').count(),0)
    const before=[count('GET','/chunks/'),count('GET','/direct'),count('POST','/sessions')]
    stub.delay=340 // Leave time for ICE on slow CI machines while block zero comes from archive.
    stub.denyDirect=fail?3:0
    await card.click()
    const button=b.getByRole('link',{name:'保存文件'})
    await button.waitFor({timeout:25000})
    const counts={archive:count('GET','/chunks/')-before[0],sourceChecks:count('GET','/direct')-before[1],signals:count('POST','/sessions')-before[2]}
    const [download]=await Promise.all([b.waitForEvent('download'),button.click()])
    const bytes=await fs.readFile(await download.path())
    assert.equal(digest(bytes),digest(payload))
    await action(b,'关闭').click()
    console.log(fail?'revoked read':'direct path',counts)
    assert.ok(counts.signals>=2&&counts.archive>=1&&counts.archive<5)
    if(fail){
      assert.equal(stub.denyDirect,0)
      assert.equal(counts.sourceChecks,3)
      assert.equal(counts.archive,4)
    }else assert.equal(counts.sourceChecks,1+5-counts.archive)
    stub.delay=0
  }
  console.log('PASS browser-device ICE, per-piece live authority, interrupted direct path, byte-exact fallback')
})
