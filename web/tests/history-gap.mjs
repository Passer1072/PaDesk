import assert from 'node:assert/strict'
import {fixture,sign,action} from './fixture.mjs'
import {peer} from './synthetic.mjs'

await fixture(async({open,root,code,password})=>{
  const health=await (await fetch(root+'/v1/health')).json()
  if(!health.history_sync)return
  const p=await open(390,740,true),user='history-return'
  await sign(p,user,password,'移动端',code)
  await p.locator('.noPeers').waitFor()
  const other=await peer(root,p,user,password,'书房电脑',['chat','files'])
  const samples=Array.from({length:86},(_,i)=>'窗口补齐 '+String(i).padStart(3,'0'))
  const list=p.locator('.history'),rows=list.locator('[data-mid]')
  const ids=[(await other.send(samples[0])).id]
  await action(p,'书房电脑').first().click()
  await list.getByText(samples[0],{exact:true}).waitFor()
  await action(p,'返回设备').click()
  for(const text of samples.slice(1))ids.push((await other.send(text)).id)
  await action(p,'书房电脑').first().click()
  await list.getByText(samples.at(-1),{exact:true}).waitFor()
  for(let step=0;step<5;step++){
    const more=action(p,'加载更早消息')
    if(await more.isHidden())break
    const before=await rows.count()
    // Scrolling a long list into the click target already loads another
    // page. Wait for that transition rather than click the retired button.
    const scrolled=await list.evaluate(el=>{
      if(el.scrollHeight<=el.clientHeight+140||!el.scrollTop)return false
      el.scrollTop=0
      return true
    })
    if(!scrolled)await more.click()
    await p.waitForFunction(n=>document.querySelectorAll('.history [data-mid]').length>n||!document.querySelector('.history .moreHistory'),before)
  }
  const loaded=await rows.evaluateAll(rows=>rows.map(n=>n.dataset.mid))
  console.log('after conversation switch',loaded.length,'of',ids.length)
  assert.equal(loaded.length,ids.length)
  assert.deepEqual(loaded,ids)
  console.log('PASS history after inactive chat received more than two pages')
})
