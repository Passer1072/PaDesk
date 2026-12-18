// Native Desk to Chrome, both directions, only a fresh local fixture. No
// configured production URL, stored account or input injection is involved.
import {spawn} from 'node:child_process'
import {once} from 'node:events'
import {createInterface} from 'node:readline'
import {setTimeout as wait} from 'node:timers/promises'
import {randomBytes,createHash} from 'node:crypto'
import path from 'node:path'
import {fileURLToPath} from 'node:url'
import fs from 'node:fs/promises'
import assert from 'node:assert/strict'

const repo=path.resolve(path.dirname(fileURLToPath(import.meta.url)),'../..')
const build=path.join(repo,'build/desktop-network')
const helper=process.env.PADESK_TEST_NATIVE||path.join(build,'Release/network_browser.exe')
const archive=process.env.PACORE_TEST_BIN||path.join(build,'Release/pacore-isolated-large.exe')
const runtime=path.join(repo,'vendor/Qt/bin')
assert.equal(process.platform,'win32')
const release=process.argv.includes('--release')
const shell=release?path.join(repo,'web/dist/index.html'):path.join(build,'web-dist/index.html')
process.env.PADESK_QA_NATIVE_RELEASE=release?'1':'0'
for(const file of [helper,archive,shell])assert((await fs.stat(file)).isFile())
process.env.PADESK_QA_MODE='native'
process.env.PADESK_TEST_BROWSER='chrome'
process.env.PACORE_TEST_BIN=archive
delete process.env.PACORE_FIXTURE_PORT
const {fixture,out,sign,action}=await import('./fixture.mjs')
const {enterFriend}=await import('./friend-navigation.mjs')
assert.equal(path.resolve(out),path.join(build,'web-tests'))

const immediate=process.argv.includes('--immediate')
const hash=data=>createHash('sha256').update(data).digest('hex')
const block=4*1024*1024
const valid=id=>typeof id==='string'&&/^[0-9a-f-]{36}$/.test(id)
const basename=sample=>'fixture-'+sample+'.bin'
const size=sample=>sample==='small-win'?219000:sample==='small-web'?938000:block*(sample==='oneway'||sample.startsWith('revoked-')?2:4)+317

await fixture(async({open,root,tmp,code,password,events,errors,stub})=>{
  assert(/^http:\/\/127\.0\.0\.1:\d+$/.test(root))
  assert.equal(path.dirname(tmp),out)
  const env={SystemRoot:process.env.SystemRoot,WINDIR:process.env.WINDIR,PATH:runtime+path.delimiter+process.env.PATH,
    TEMP:tmp,TMP:tmp,QT_QPA_PLATFORM:'offscreen',QT_QUICK_BACKEND:'software'}
  const native=spawn(helper,[],{env,cwd:tmp,windowsHide:true,stdio:['pipe','pipe','ignore']})
  const done=once(native,'exit').then(([code])=>code)
  const replies=createInterface({input:native.stdout})[Symbol.asyncIterator]()
  native.stdin.on('error',()=>{})
  async function command(op,extra={}){
    native.stdin.write(JSON.stringify({op,...extra})+'\n')
    const msg=await Promise.race([replies.next(),wait(40000,null,{ref:false})])
    if(!msg||msg.done)throw Error('Native adapter stopped at '+op)
    const data=JSON.parse(msg.value)
    if(!data.ok)throw Error('Native adapter rejected '+op+' at '+String(data.failed))
    return data
  }
  let stage='launch'
  try{
    const p=await open()
    await p.context().route('**/*',route=>{
      const u=new URL(route.request().url())
      if(u.origin===root||u.protocol==='blob:'||u.protocol==='data:')return route.continue()
      errors.push('outside-fixture-request')
      return route.abort()
    })
    const invites=await command('init',{root,code})
    stage='register'
    await sign(p,'browser_lab',password,'WebFixture',invites.member)
    await p.locator('.noPeers').waitFor()
    await p.locator('.top [aria-label=添加设备或好友]').click()
    await p.getByLabel('好友码',{exact:true}).fill(invites.contact)
    await action(p,'添加好友').click()
    await enterFriend(p,'NativeFixture')
    const ids=await command('bind')
    assert(valid(ids.device)&&valid(ids.peer)&&ids.device!==ids.peer)
    assert.equal(await action(p,'远程桌面').count(),0)
    const modern=(await (await fetch(root+'/v1/health')).json()).transfer_offers===1
    assert.equal(!!ids.offers,modern,'Mismatched invitation discovery on the two clients')
    if(!modern)assert.equal((await command('ask')).allowed,false)

    const directResults=[]
    function audit(sample,before,{tid,mid},mode,nativeBytes){
      assert(valid(tid)&&valid(mid),'Missing transfer or message ID')
      const network=events.slice(before)
      const signal=network.filter(([m,u])=>m==='POST'&&u==='/v1/sessions')
      const get=network.filter(([m,u])=>m==='GET'&&u.startsWith('/v1/transfers/'+tid+'/chunks/'))
      const check=network.filter(([m,u])=>m==='GET'&&u==='/v1/transfers/'+tid+'/direct')
      const count=Math.ceil(size(sample)/block)
      const indices=new Set(get.map(([,u])=>Number(u.split('/').at(-1))))
      assert.equal(indices.size,get.length,'Unexpected repeated archive GET')
      if(!modern&&(count>1||mode==='none'))assert(indices.has(0),'Archive first block was not requested')
      let direct=size(sample)
      for(const i of indices){
        assert(Number.isSafeInteger(i)&&i>=0&&i<count)
        direct-=Math.min(block,size(sample)-i*block)
      }
      for(const [,,query] of check){
        const q=new URLSearchParams(query)
        const receiver=nativeBytes===undefined?ids.peer:ids.device
        assert(q.get('message')===mid&&q.get('peer')===receiver,'Unbound per-piece grant')
      }
      const stats={sample,archiveDelayMs:stub.delay,total:size(sample),direct,archive:get.length,checks:check.length,signals:signal.length}
      console.log(JSON.stringify(stats))
      assert(!network.some(([,u])=>u.includes('/rtc/offer')),'Unexpected archive RTC tunnel')
      if(nativeBytes!==undefined)assert.equal(nativeBytes,direct,'Native direct-byte counter disagrees')
      if(modern){
        assert.equal(direct,size(sample))
        assert.equal(get.length,0,'A newly accepted direct invitation must include block zero')
        for(const action of ['accept','received','cloud']){
          assert.equal(network.filter(([m,u])=>m==='POST'&&u==='/v1/transfers/'+tid+'/offer/'+action).length,1,action)
        }
        assert.equal(network.filter(([m,u])=>m==='PUT'&&u.startsWith('/v1/transfers/'+tid+'/chunks/')).length,count)
      }
      if(mode==='none'){
        assert.equal(direct,0)
        assert.equal(signal.length,0,'Unexpected ICE signaling without bilateral consent')
        assert.equal(check.length,0)
      }else{
        assert(signal.length>=2,'Missing encrypted device signals')
        // In the unthrottled comparison the archive can finish all requested
        // blocks before DTLS/DCEP completes. Keep this observable; never call
        // an archive-only result a successful direct transfer.
        if(mode==='direct')directResults.push(direct)
        if(!immediate)assert(direct>=Math.min(block,size(sample)),'No full block traveled directly')
        if(mode==='interrupt'){
          assert.equal(stub.denyDirect,0)
          assert.equal(check.length,3)
          assert.equal(direct,block)
        }else if(direct>0)assert.equal(check.length,1+count-get.length,'Every direct read needs a fresh grant')
        else assert(check.length<=1,'Unexpected reads on the archive-only path')
      }
    }
    const stageNative=async sample=>{
      stage=sample+'-archive'
      const sent=await command('send',{sample})
      const card=p.locator('.history .fileCard').filter({hasText:basename(sample)})
      await card.waitFor({timeout:16000})
      return {sent,card}
    }
    const sendNative=async(sample,mode,staged)=>{
      const {sent,card}=staged??await stageNative(sample)
      const before=events.length
      stub.delay=modern||mode==='none'||immediate?0:400
      stub.denyDirect=mode==='interrupt'?3:0
      stage=sample+'-download'
      await card.click()
      const button=p.getByRole('link',{name:'保存文件'})
      await button.waitFor({timeout:25000})
      const [download]=await Promise.all([p.waitForEvent('download'),button.click()])
      const bytes=await fs.readFile(await download.path())
      await download.delete()
      assert.equal(bytes.length,size(sample))
      assert(hash(bytes)===sent.hash,'Browser output differs from native source')
      await action(p,'关闭').click()
      if(modern)assert.equal((await command('hosted',{sample})).delivered,true)
      audit(sample,before,sent,mode)
      stub.delay=0
    }
    const stageBrowser=async sample=>{
      stage=sample+'-archive'
      const payload=randomBytes(size(sample))
      const [chooser]=await Promise.all([p.waitForEvent('filechooser'),action(p,'添加文件').click()])
      await chooser.setFiles({name:basename(sample),mimeType:'application/octet-stream',buffer:payload})
      await action(p,'发送').click()
      const sent=await command('wait-file',{sample})
      await p.locator('.history [data-mid] [data-file]').filter({hasText:basename(sample)}).waitFor()
      assert.equal(await p.locator('dialog[open]').count(),0)
      return {sent,digest:hash(payload)}
    }
    const sendBrowser=async(sample,mode,staged)=>{
      const {sent,digest}=staged??await stageBrowser(sample)
      stage=sample+'-download'
      const before=events.length
      stub.delay=modern||mode==='none'||immediate?0:400
      const received=await command('receive',{sample})
      assert(received.hash===digest,'Native output differs from browser source')
      if(modern)await p.locator('.history .fileCard').filter({hasText:basename(sample)})
        .filter({hasText:'对方已接收 · 已归档'}).waitFor({timeout:25000})
      audit(sample,before,sent,mode,received.directBytes)
      stub.delay=0
    }
    if(modern){
      for(const sample of ['small-win','small-web','win','web']){
        const before=events.length
        const windows=sample.endsWith('win')
        const staged=windows?await stageNative(sample):await stageBrowser(sample)
        const pending=events.slice(before)
        assert.equal(pending.filter(([m,u])=>m==='POST'&&u==='/v1/messages').length,1)
        assert.equal(pending.filter(([m,u])=>m==='POST'&&['/v1/transfers','/v1/sessions'].includes(u)||u.includes('/chunks/')).length,0,
          'Invitation caused ICE, file reservation or download before explicit consent')
        if(windows)await sendNative(sample,'direct',staged)
        else await sendBrowser(sample,'direct',staged)
        assert.equal(events.slice(before).filter(([m,u])=>m==='POST'&&u==='/v1/messages').length,1)
      }
      assert.equal(events.filter(([m,u])=>m==='POST'&&u.startsWith('/v1/contacts/')&&u.endsWith('/direct')).length,0)
      await command('exit')
      assert.equal(await Promise.race([done,wait(6000,-1,{ref:false})]),0)
      console.log('PASS native Desk and Chrome, explicit invitations, bidirectional first to last block, separate encrypted archive, no permanent grant')
      return
    }
    await sendNative('oneway','none')
    const beforeConsentWin=await stageNative('small-win')
    const beforeConsentWeb=await stageBrowser('small-web')
    stage='consent'
    await action(p,'更多操作').click()
    await action(p,'允许共享直连地址').click()
    await action(p,'允许').click()
    await p.locator('dialog[open]').waitFor({state:'hidden'})
    assert.equal((await command('approved')).allowed,true)
    await sendNative('small-win','small',beforeConsentWin)
    await sendBrowser('small-web','small',beforeConsentWeb)
    await sendNative('win','direct')
    await sendBrowser('web','direct')
    if(!immediate)await sendNative('interrupted','interrupt')
    // Keep real, authorized snapshots on *both* sides before withdrawing.
    // Neither previously staged attachment may subsequently use its old grant.
    const previousWin=await stageNative('revoked-win')
    const previousWeb=await stageBrowser('revoked-web')
    stage='revoke'
    await action(p,'更多操作').click()
    await action(p,'撤销直连许可').click()
    await p.locator('dialog[open] .actions button').last().click()
    await p.locator('dialog[open]').waitFor({state:'hidden'})
    assert.equal((await command('revoked')).allowed,false)
    await sendNative('revoked-win','none',previousWin)
    await sendBrowser('revoked-web','none',previousWeb)
    assert.equal(events.filter(([m,u])=>m==='POST'&&u.startsWith('/v1/contacts/')&&u.endsWith('/direct')).length,3)
    assert.equal(errors.length,0)
    await command('exit')
    assert.equal(await Promise.race([done,wait(6000,-1,{ref:false})]),0)
    assert.equal(directResults.length,2)
    if(immediate)console.log('OBSERVE no injected delay, direct full-block hits',directResults.filter(n=>n>=block).length,'of 2, both files verified')
    else console.log('PASS Windows Desk and Chrome, bilateral direct delivery, private per-block grants, interrupted fallback')
    console.log('PASS separate accounts, one-sided consent, revocation of two staged attachments')
  }catch(e){
    console.log('Stage',stage,'sessions',events.filter(([m,u])=>m==='POST'&&u==='/v1/sessions').length)
    throw e
  }finally{
    native.stdin.end()
    if(native.exitCode===null){native.kill();await done}
  }
})


