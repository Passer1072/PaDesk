// This suite uses an ephemeral loopback core and synthetic peer. Never connect
// to an existing endpoint or accept a real remote desktop session.
import assert from 'node:assert/strict'
import {fixture,action,sign,screenshot} from './fixture.mjs'
import {peer} from './synthetic.mjs'

assert.notEqual(process.env.PADESK_QA_MODE,'wired','Compact layout checks require the isolated fixture')
const sizes=[[320,294],[360,294],[360,480],[390,844],[640,320],[731,294],[1060,390]]
const settle=p=>p.evaluate(()=>new Promise(resolve=>requestAnimationFrame(()=>requestAnimationFrame(resolve))))
async function resize(p,[width,height]){
  await p.setViewportSize({width,height})
  await settle(p)
}
async function verify(p,selectors){
  await settle(p)
  const errors=await p.evaluate(selectors=>{
    const failures=[]
    for(const selector of selectors){
      const nodes=[...document.querySelectorAll(selector)].filter(n=>n.offsetWidth&&n.offsetHeight)
      if(!nodes.length)failures.push(selector+' missing')
      for(const n of nodes){
        const r=n.getBoundingClientRect()
        if(r.left<-.5||r.right>innerWidth+.5||r.top<-.5||r.bottom>innerHeight+.5)failures.push(selector+' outside viewport')
        if(n.scrollWidth>n.clientWidth+1&&!n.matches('input,textarea'))failures.push(selector+' overflows horizontally')
        if(!n.matches('button,input,textarea'))continue
        const target=document.elementFromPoint(r.left+r.width/2,r.top+r.height/2)
        if(!n.contains(target))failures.push((n.ariaLabel||selector)+' obscured')
        const svg=n.querySelector(':scope>svg')?.getBoundingClientRect()
        if(svg&&(svg.width<15||svg.height<15||svg.left<r.left-.5||svg.right>r.right+.5||
           svg.top<r.top-.5||svg.bottom>r.bottom+.5))failures.push((n.ariaLabel||selector)+' clipped icon')
      }
    }
    return failures
  },selectors)
  assert.deepEqual(errors,[],JSON.stringify([p.viewportSize(),errors]))
}
await fixture(async({open,root,code,password,errors})=>{
  const p=await open(390,844,true)
  const username='w'.repeat(32),name='书房电脑 · Windows 11 · 远程桌面与会话文件测试设备'
  await sign(p,username,password,'测试端',code)
  await p.locator('.noPeers').waitFor()
  const host=await peer(root,p,username,password,name)
  const card=p.locator('.peerList .peer').filter({hasText:name}).first()
  await card.click()
  const rtc=await p.evaluate(()=>typeof RTCPeerConnection==='function')
  if(rtc)await action(p,'远程桌面').waitFor()
  else{
    assert.equal(process.env.PADESK_TEST_BROWSER,'webkit','Expected WebRTC in Chromium')
    assert.equal(await action(p,'远程桌面').count(),0)
  }
  await resize(p,sizes[0])
  await action(p,'设备详情').click()
  await verify(p,['dialog[open] .sheetContent','.identity','.identity .row'])
  await action(p,'关闭').click()
  await p.locator('.toast').filter({hasText:'已批准设备'}).waitFor({state:'hidden'})
  for(let i=0;i<6;i++)await host.send('会话定位 '+i)
  await p.locator('.history').getByText('会话定位 5',{exact:true}).waitFor()

  const [chooser]=await Promise.all([p.waitForEvent('filechooser'),action(p,'添加文件').click()])
  await chooser.setFiles([0,1,2,3].map(i=>({name:'出行照片长文件名-'+i+'.bin',mimeType:'application/octet-stream',buffer:Buffer.alloc(4096,i)})))
  await action(p,'发送').click()
  if((await (await fetch(root+'/v1/health')).json()).transfer_offers===1){
    await p.locator('.history .fileCard').nth(3).waitFor()
    for(let i=0;i<4;i++){
      const item=p.locator('.history .hasFile').nth(i)
      await action(item,'立即发送').click()
      await action(item,'下载').waitFor()
    }
  }
  await action(p,'传输记录').first().click()
  await p.locator('.jobText').filter({hasText:'已归档'}).nth(3).waitFor()
  for(const size of sizes.slice(0,3)){
    await resize(p,size)
    await verify(p,['.sheetContent','.jobs','.segmented button'])
    assert.ok(await p.locator('.jobs').evaluate(list=>{
      const area=list.getBoundingClientRect()
      return [...list.children].every(job=>{
        const r=job.getBoundingClientRect()
        return r.top>=area.bottom-.6||r.bottom<=area.top+.6||(r.top>=area.top-.6&&r.bottom<=area.bottom+.6)
      })
    }),'partially visible transfer at '+size)
    await screenshot(p,'compact-transfers-'+size.join('x'))
  }
  await p.locator('dialog[open] .segmented').getByRole('button',{name:'云盘'}).click()
  await p.locator('.driveRow .check').first().check()
  for(const size of sizes.slice(0,3)){
    await resize(p,size)
    await verify(p,['.cloudSheet .sheetHead button','.driveMarked button','.driveTabs button'])
    assert.equal(await p.locator('.cloudSheet').evaluate(d=>getComputedStyle(d,'::backdrop').backdropFilter),'none')
  }
  await action(p,'取消勾选').click()
  await action(p,'关闭').click()
  await p.locator('.history .fileCard').nth(3).waitFor()

  // Search while composing. Both Escape and the visible close action preserve
  // the draft, and choosing a reply restores focus to the composer.
  await p.keyboard.press('Control+f')
  const filter=p.locator('.room>.searchbar input')
  await filter.fill('会话定位 5')
  await p.locator('.history .letter').getByRole('button',{name:'消息选项'}).click()
  await action(p,'引用').click()
  const editor=p.locator('.composerText')
  assert.ok(await filter.isHidden())
  assert.ok(await editor.evaluate(n=>document.activeElement===n))
  const draft='第一行\n第二行\n第三行\n第四行'
  await editor.fill(draft)
  await p.keyboard.press('Control+f')
  for(const size of sizes){
    await resize(p,size)
    await verify(p,['.room>.searchbar button','.room>.searchbar input','.tools button','.quoteArea button','.composerText','.send'])
    assert.ok(await p.locator('.history').evaluate(el=>el.clientHeight>=62),'history collapsed at '+size)
    assert.equal(await editor.inputValue(),draft)
    if(size[1]===294)await screenshot(p,'compact-reply-'+size.join('x'))
  }
  await p.keyboard.press('Escape')
  assert.ok(await filter.isHidden())
  assert.ok(await editor.evaluate(n=>document.activeElement===n))
  await p.keyboard.press('Escape')
  assert.ok(await p.locator('.quoteArea').isHidden())
  assert.equal(await editor.inputValue(),draft)
  await editor.fill('')
  await action(p,'搜索会话').click()
  await action(p,'取消搜索').click()
  assert.ok(await filter.isHidden())

  if(!rtc){
    assert.deepEqual(errors,[])
    console.log('PASS compact controls, identity, transfers, selection and draft at '+sizes.length+' sizes. Windows WebKit has no WebRTC, remote actions correctly absent.')
    return
  }
  // Collapse while waiting for approval. The synthetic peer never sends
  // approval, SDP or media. Exercise the same toolbar as an active session.
  await resize(p,sizes[0])
  await action(p,'远程桌面').click()
  await action(p,'仅查看').click()
  assert.equal((await host.nextSignal('request')).control,false)
  await action(p,'返回聊天').click()
  for(const size of sizes){
    await resize(p,size)
    await p.locator('.history').evaluate(el=>{el.scrollTop=0})
    await action(p,'跳至最新').waitFor()
    await verify(p,['.tools button','.tools .minimized button','.send','.roomHead button'])
    await action(p,'跳至最新').click()
    await settle(p)
    // Locate and hit-test in one frame. Incoming read receipts may replace
    // the history nodes between a locator lookup and a separate evaluation.
    const hit=await p.evaluate(()=>{
      const card=[...document.querySelectorAll('.history .fileCard')].at(-1)
      const area=card.parentElement.querySelector('[aria-label="下载"]')??card
      const r=area.querySelector(':scope>svg').getBoundingClientRect()
      const target=document.elementFromPoint(r.left+r.width/2,r.top+r.height/2)
      return area.contains(target)?'ok':[target?.className,r.toJSON(),card.closest('.history').getBoundingClientRect().toJSON()]
    })
    if(hit!=='ok')await screenshot(p,'compact-target-'+size.join('x'))
    assert.equal(hit,'ok','remote toolbar blocks the download action at '+size+' '+JSON.stringify(hit))
    if(size[0]===320||size[0]===360)await screenshot(p,'compact-session-'+size.join('x'))
  }
  await resize(p,sizes[0])
  await action(p,'返回设备').click()
  await verify(p,['.workspace>.minimized button','.top button'])
  assert.ok(await card.evaluate(n=>n.getBoundingClientRect().bottom<=n.parentElement.getBoundingClientRect().bottom+.5),
    'returning to devices clipped the active peer')
  await screenshot(p,'compact-devices-320x294')
  await card.click()
  await verify(p,['.tools .minimized button'])
  await action(p,'返回桌面').click()
  await verify(p,['.videoTop button'])
  await action(p,'停止远程会话').click()
  await p.locator('.viewer').waitFor({state:'hidden'})
  assert.deepEqual(errors,[])
  console.log('PASS compact toolbar, identity, transfers, drive selection, draft, keyboard and pending-session return at '+sizes.length+' sizes')
})

