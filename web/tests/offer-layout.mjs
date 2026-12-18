import assert from 'node:assert/strict'
import {action,fixture,sign,screenshot} from './fixture.mjs'
import {invite,ready,pair,enterFriend} from './friend-navigation.mjs'

assert(!process.env.PADESK_QA_MODE)
const sizes=[[320,294],[360,294],[360,480],[390,844],[844,390],[1280,760]]
const layouts=['紧凑设备栏','设备列表','文件网格','底部快切']
const themes=['夜航','书房','画册','随行']
const resize=async(p,[width,height])=>{
  await p.setViewportSize({width,height})
  await p.evaluate(()=>new Promise(resolve=>requestAnimationFrame(()=>requestAnimationFrame(resolve))))
}
async function inspect(p,prefix,theme,targets){
  await resize(p,sizes.at(-1))
  await action(p,'外观').click()
  await action(p,themes[theme]).click()
  await action(p,layouts[theme]).click()
  await action(p,'关闭').click()
  for(const size of sizes){
    await resize(p,size)
    const issues=await p.evaluate(targets=>{
      const history=document.querySelector('.history')
      history.scrollTop=history.scrollHeight
      const issues=[]
      const box=history.getBoundingClientRect()
      const row=history.querySelector('.bubble.hasFile')
      const bounds=row.getBoundingClientRect()
      if(bounds.left<box.left-.5||bounds.right>box.right+.5||row.scrollWidth>row.clientWidth+1)issues.push('card width')
      const suffix=row.querySelector('.fileTitle bdi')
      if(!suffix||suffix.textContent!=='.zip'||suffix.getBoundingClientRect().right>bounds.right)issues.push('file type')
      for(const name of targets){
        const t=row.querySelector('[aria-label="'+name+'"]')
        if(!t){issues.push('missing '+name);continue}
        const r=t.getBoundingClientRect()
        if(r.left<box.left-1||r.top<box.top-1||r.right>box.right+1||r.bottom>box.bottom+1)issues.push('outside '+name)
        if(!t.contains(document.elementFromPoint(r.x+r.width/2,r.y+r.height/2)))issues.push('covered '+name)
        if(t.scrollWidth>t.clientWidth+1||t.scrollHeight>t.clientHeight+1)issues.push('clipped '+name)
      }
      return issues
    },targets)
    if(issues.length||theme===0||size[0]===1280||size[1]===480)
      await screenshot(p,'file-'+prefix+'-'+theme+'-'+size.join('x'))
    assert.deepEqual(issues,[],JSON.stringify({prefix,theme,size,issues}))
  }
}
await fixture(async({open,root,code,password,events})=>{
  if((await (await fetch(root+'/v1/health')).json()).transfer_offers!==1)return
  const a=await open(),b=await open(360,480,true)
  await sign(a,'linxia',password,'书房电脑',code)
  await ready(a.locator('.noPeers'))
  await sign(b,'xiaoyu',password,'随身手机',await invite(a,'邀请新成员'))
  await ready(b.locator('.noPeers'))
  await pair(a,b);await enterFriend(a,'随身手机');await enterFriend(b,'书房电脑')
  await Promise.all([a,b].map(p=>p.locator('.toast').waitFor({state:'hidden'})))
  const [chooser]=await Promise.all([a.waitForEvent('filechooser'),action(a,'添加文件').click()])
  await chooser.setFiles({name:'周末徒步 · 山间的第一场雪 · 原图与相机参数及路线图.zip',mimeType:'application/zip',buffer:Buffer.alloc(938000,109)})
  await action(a,'文件发送说明').click()
  await a.locator('.tooltip').filter({hasText:'彼此可见网络地址'}).waitFor()
  await a.keyboard.press('Escape')
  assert.equal(await a.locator('.tooltip').count(),0)
  await action(a,'发送').click()
  await action(b,'接收').waitFor()
  for(let i=0;i<themes.length;i++){
    await inspect(a,'sending',i,['立即发送','立即发送说明'])
    await inspect(b,'invite',i,['拒绝','接收','接收说明'])
  }
  assert(!events.some(([m,path])=>m==='POST'&&['/v1/sessions','/v1/transfers'].includes(path)||path.includes('/chunks/')))
  await action(b,'接收说明').focus()
  await b.keyboard.press('Enter')
  await b.locator('.tooltip').filter({hasText:'彼此可见网络地址'}).waitFor()
  await b.keyboard.press('Escape')
  await action(a,'立即发送').click()
  await action(b,'下载').waitFor()
  await inspect(b,'cloud',0,['下载'])
  assert(!events.some(([m,path])=>m==='GET'&&path.includes('/chunks/')||path.endsWith('/offer/accept')))
  console.log('PASS 4 themes × 6 viewports × sender and recipient, six cloud layouts, extension, buttons, hit tests, keyboard hints. No automatic transfer before consent.')
})
