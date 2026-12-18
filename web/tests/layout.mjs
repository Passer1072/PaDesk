import assert from 'node:assert/strict'
import {fixture,action,screenshot,sign} from './fixture.mjs'
const sizes=[[360,480],[360,294],[320,294],[320,568],[344,350],[375,667],[390,844],[412,915],[480,336],[640,375],[710,410],[768,1024],[960,540],[1024,600],[1366,768],[1920,1080]]
async function geometry(p,selection,scrolled=false){
  await p.evaluate(()=>new Promise(r=>requestAnimationFrame(()=>requestAnimationFrame(r))))
  const problems=await p.locator('.cloudSheet[open]').evaluate((d,[checked,allowScroll])=>{
    const problem=[]
    const rect=n=>n.getBoundingClientRect()
    const isVisible=n=>rect(n).width>0&&rect(n).height>0&&getComputedStyle(n).visibility!=='hidden'
    const inside=(a,b)=>a.left+.6>=b.left&&a.top+.6>=b.top&&a.right-.6<=b.right&&a.bottom-.6<=b.bottom
    const collision=(a,b)=>Math.min(a.right,b.right)>Math.max(a.left,b.left)+.6&&Math.min(a.bottom,b.bottom)>Math.max(a.top,b.top)+.6
    const client={left:0,right:innerWidth,top:0,bottom:innerHeight}
    const item=d.querySelector('.driveRow'),list=d.querySelector('.driveList')
    if(!inside(rect(d),client))problem.push('dialog outside viewport')
    for(const row of d.querySelectorAll('.sheetHead,.sheetContent,.driveMarked,.driveActions,.driveTabs,.driveSummary,.driveRow')){
      if(!isVisible(row))continue
      if(row.scrollWidth>row.clientWidth+1)problem.push(row.className+' overflow '+(row.scrollWidth-row.clientWidth))
      const peers=Array.from(row.children).filter(isVisible)
      for(let i=0;i<peers.length;i++)for(let j=0;j<i;j++)if(collision(rect(peers[i]),rect(peers[j])))problem.push(row.className+' overlap '+peers[i].className+' '+peers[j].className)
    }
    for(const b of d.querySelectorAll('button')){
      if(!isVisible(b)||(b.closest('.driveRow')&&!collision(rect(b.closest('.driveRow')),rect(list))))continue
      const key=b.getAttribute('aria-label')
      if(!inside(rect(b),rect(d)))problem.push(key+' outside dialog')
      if(b.classList.contains('iconBtn')){
        const icon=b.querySelector('svg')
        if(!icon||!isVisible(icon)||!inside(rect(icon),rect(b))||rect(icon).width<15)problem.push(key+' missing or clipped icon')
      }
      if(!b.disabled){
        const r=rect(b),at=document.elementFromPoint(r.x+r.width/2,r.y+r.height/2)
        if(!b.contains(at))problem.push(key+' not clickable')
      }
    }
    if(!allowScroll&&(!inside(rect(item),rect(list))||!inside(rect(item),rect(d))))problem.push('first file clipped')
    if(allowScroll&&checked){
      const target=d.querySelector('.driveRow input:checked')?.closest('.driveRow')
      if(!target||!inside(rect(target),rect(list)))problem.push('selected file lost when resizing the viewport')
    }
    for(const child of list.querySelectorAll('.driveRow')){
      const r=rect(child)
      if(collision(r,rect(list))&&!inside(r,rect(list)))problem.push('last row clipped '+r.height+' available '+(rect(list).bottom-r.top))
    }
    const marked=d.querySelector('.driveMarked')
    if(isVisible(marked)!==checked)problem.push('action bar visibility')
    if(checked&&!inside(rect(marked),rect(d)))problem.push('selection footer clipped')
    return problem
  },[selection,scrolled])
  if(problems.length){
    await screenshot(p,'layout-failure')
    throw Error(JSON.stringify([p.viewportSize(),selection,problems]))
  }
}
await fixture(async({open,code,password,errors,stub,events})=>{
  const p=await open(390,844,true)
  await sign(p,'test-layout',password,'随身设备',code)
  await p.locator('.noPeers').waitFor()
  await action(p,'云盘').click()
  const [chooser]=await Promise.all([p.waitForEvent('filechooser'),action(p,'上传文件').click()])
  const names=['旅途的窗外.jpg','设计资料与日程安排-较长的文件名-1234567890.zip','越过地平线.wav','灯塔照片-高清画质.png','转接记录.txt']
  await chooser.setFiles(names.map((name,i)=>({name,mimeType:'application/octet-stream',buffer:Buffer.alloc(1024*(i+1),i+32)})))
  await action(p,'上传').click()
  await p.locator('.jobs .jobText').filter({hasText:/已归档/}).nth(4).waitFor()
  await action(p,'关闭').click()
  await action(p,'云盘').click()
  await action(p,'下载 '+names[1]).waitFor()
  for(const [width,height] of sizes){
    await p.setViewportSize({width,height})
    await geometry(p,false)
    if(width===360||width===390||width===1366)await screenshot(p,'drive-'+width+'x'+height)
    const first=p.locator('.driveRow input').first()
    await first.check()
    await geometry(p,true)
    assert(await p.locator('.driveActions [aria-label=一键清理]').isDisabled())
    assert(await p.locator('.driveActions [aria-label=其他清理范围]').isDisabled())
    if(width===360||width===320)await screenshot(p,'drive-marked-'+width+'x'+height)
    await action(p,'取消勾选').click()
    assert.equal(await first.isChecked(),false)
  }
  await p.setViewportSize({width:360,height:480})
  const finalRow=p.locator('.driveRow input').last()
  await finalRow.check()
  await geometry(p,true,true)
  for(const [width,height] of [[360,294],[320,294],[375,450],[649,543],[390,844],[360,294]]){
    await p.setViewportSize({width,height})
    await geometry(p,true,true)
  }
  await screenshot(p,'drive-selected-last-360x294')
  // Explicit keyboard navigation must release the selected row anchor.
  const topRow=p.locator('.driveRow input').first()
  await topRow.focus()
  await topRow.press('Home')
  await p.setViewportSize({width:320,height:294})
  await geometry(p,true)
  assert(await finalRow.isChecked())
  await action(p,'取消勾选').click()
  assert.equal(await finalRow.isChecked(),false)
  await p.setViewportSize({width:360,height:294})
  await action(p,'查找文件').click()
  const query=p.locator('dialog[open] input[type=search]:visible')
  await query.fill('转接记录')
  await p.locator('.driveRow:visible input').check()
  let resume
  stub.waitForPreview=new Promise(r=>{resume=r})
  const pending=p.waitForResponse(r=>r.url().endsWith('/drive/cleanup/preview'))
  await action(p,'删除所选').click()
  try{
    await p.waitForTimeout(100)
    await query.fill('较长')
    assert.equal(await p.locator('.driveRow input:checked').count(),0)
    assert.equal(await p.locator('.driveMarked:visible').count(),0)
  }finally{resume();delete stub.waitForPreview}
  assert((await pending).ok())
  await p.waitForTimeout(150)
  assert.equal(await p.locator('dialog.cloudSheet[open]').count(),1)
  assert.equal(events.filter(([,path])=>path.endsWith('/cleanup/confirm')).length,0)
  assert.equal(await p.locator('.driveRow:visible').count(),1)
  await p.locator('.driveRow:visible input').check()
  await action(p,'删除所选').click()
  await p.getByText(/^1 个文件.*2,048 字节/).waitFor()
  await action(p,'取消').click()
  await action(p,'其他清理范围').click()
  await action(p,'清理单独上传').click()
  await p.getByText(/^5 个文件/).waitFor()
  await action(p,'取消').click()
  await action(p,'下载 '+names[3]).waitFor()
  assert.deepEqual(errors,[])
  console.log('PASS hidden selection removed, stale cleanup preview discarded, exact byte count')
  console.log('PASS final row remains visible through six resizes and yields to keyboard navigation')
  console.log('PASS private drive '+sizes.length+' window sizes × normal + selected, all icons visible, geometry, hit testing, search, cancel cleanup')
})



