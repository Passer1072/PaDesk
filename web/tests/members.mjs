import assert from 'node:assert/strict'
import {fixture,sign,action,screenshot} from './fixture.mjs'
import {peer} from './synthetic.mjs'

const geometry=async(p,name)=>{
  await p.evaluate(()=>new Promise(resolve=>requestAnimationFrame(()=>requestAnimationFrame(resolve))))
  const problems=await p.locator('dialog[open]').evaluate(d=>{
    const failures=[]
    for(const n of [d,...d.querySelectorAll('.sheetContent,.sheetHead,button,.memberAmount,.quotaLine,.quotaRange,.quotaTarget,.memberMeta,input')]){
      if(!n.offsetHeight)continue
      const r=n.getBoundingClientRect()
      const key=n.getAttribute('aria-label')||n.className
      if(r.left<-.6||r.right>innerWidth+.6||r.top<-.6||r.bottom>innerHeight+.6)failures.push([key,'outside'])
      if(!n.matches('input')&&n.scrollWidth>n.clientWidth+1)failures.push([key,'overflow'])
      if(n.matches('input,button')&&!n.contains(document.elementFromPoint(r.x+r.width/2,r.y+r.height/2)))failures.push([key,'blocked'])
      if(n.matches('button'))for(const svg of n.querySelectorAll('svg')){
        const s=svg.getBoundingClientRect()
        if(s.width&&(s.left<r.left||s.right>r.right||s.width<15))failures.push([key,'icon clipped'])
      }
    }
    return failures
  })
  await screenshot(p,name)
  assert.deepEqual(problems,[],JSON.stringify([name,problems]))
}
await fixture(async({open,root,code,password,events})=>{
  const a=await open(390,844,true),b=await open(390,844,true)
  const friend='m'.repeat(32)
  await sign(a,'test-admin',password,'平板',code)
  await a.locator('.noPeers').waitFor()
  const other=await peer(root,a,'test-admin',password,'书房电脑',['chat','files'])
  await a.locator('.top [aria-label=添加设备或好友]').click()
  await action(a,'邀请新成员').click()
  const invite=await a.locator('dialog[open] code').textContent()
  await action(a,'关闭').click()
  await sign(b,friend,password,'朋友手机',invite)
  await b.locator('.noPeers').waitFor()
  await action(b,'我的账号').click()
  assert.equal(await action(b,'成员容量').count(),0)
  await action(b,'关闭').click()
  await action(b,'云盘').click()
  await b.getByText('云端用量',{exact:true}).waitFor()
  const adjust=action(a,'调整 @'+friend)
  const input=a.getByLabel('新容量',{exact:true})
  const changes=()=>events.filter(([m,u])=>m==='POST'&&u.endsWith('/quota')).length
  await action(a,'我的账号').click()
  await action(a,'成员容量').click()
  await adjust.waitFor()
  const user=(await other.api('/admin/users')).users.find(r=>r.username===friend)
  assert(user)
  for(const [width,height] of [[390,844],[360,480],[360,294],[320,294]]){
    const suffix=width+'x'+height
    await a.setViewportSize({width,height})
    await geometry(a,'quota-members-'+suffix)
    await adjust.click()
    assert.equal(await input.inputValue(),'0.01')
    await input.fill('0.010000001')
    await action(a,'MB').click()
    assert.equal(await input.inputValue(),'10.000001')
    await action(a,'GB').click()
    assert.equal(await input.inputValue(),'0.010000001')
    await input.evaluate(n=>n.blur())
    await geometry(a,'quota-edit-'+suffix)
    await action(a,'下一步').click()
    await a.getByText('10.000001 MB',{exact:true}).waitFor()
    await geometry(a,'quota-review-'+suffix)
    await action(a,'取消').click()
    await action(a,'返回').click()
    await adjust.waitFor()
  }
  assert.equal(changes(),0)
  await a.setViewportSize({width:360,height:480})
  await adjust.click()
  for(const bad of ['0.020000001','-1','0.0000000001','1e-3','999999999999999999999']){
    await input.fill(bad)
    assert(await action(a,'下一步').isDisabled(),bad)
  }
  await input.fill('0')
  await action(a,'下一步').click()
  await action(a,'确认保存').click()
  await adjust.getByText('0 B',{exact:true}).waitFor()
  await b.getByText('未分配容量',{exact:true}).waitFor()
  assert(await action(b,'上传文件').isDisabled())
  await adjust.click()
  await action(a,'恢复默认').click()
  await action(a,'确认保存').click()
  await adjust.getByText('10 MB',{exact:true}).waitFor()
  await b.getByText('云端用量',{exact:true}).waitFor()
  assert(await action(b,'上传文件').isEnabled())
  await adjust.click()
  await input.fill('0.010000001')
  await action(a,'下一步').click()
  await other.api('/admin/users/'+user.id+'/quota',{quota_bytes:12000000,expected_quota_bytes:10000000})
  await action(a,'确认保存').click()
  await a.locator('.membersSheet .errorText').filter({hasText:'已变化'}).waitFor()
  await adjust.getByText('12 MB',{exact:true}).waitFor()
  assert.equal(changes(),4)
  assert(!events.some(([,u])=>u.includes('/cleanup/')))
  console.log('PASS capacity owner-only, four layouts, byte precision, no-op cancel, zero + restore synchronized, stale edit rejected')
})
