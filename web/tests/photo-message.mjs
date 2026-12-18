// Two synthetic accounts on loopback. Only the generated invitation and
// encrypted message may arrive before the recipient taps the card.
import assert from 'node:assert/strict'
import fs from 'node:fs/promises'
import {transformWithOxc} from 'vite'
import {action,fixture,sign,screenshot} from './fixture.mjs'
import {invite,ready,pair,enterFriend} from './friend-navigation.mjs'

assert(!process.env.PADESK_QA_MODE)
const timeout={timeout:23000}
// Exercise the same pure validation functions as the production browser bundle.
const {code:policy}=await transformWithOxc(await fs.readFile(new URL('../src/photos.ts',import.meta.url),'utf8'),'photos.ts')
const {safeThumb,inspectPhoto}=await import('data:text/javascript;base64,'+Buffer.from(policy).toString('base64'))
const checkBounds=async jpeg=>{
  const encoded=jpeg.toString('base64')
  assert.equal(safeThumb(encoded),encoded)
  const sof=jpeg.indexOf(Buffer.from([255,192]))
  assert(sof>=0)
  const large=Buffer.from(jpeg)
  large.writeUInt16BE(385,sof+5)
  const bad=[null,5,'','https://example.invalid/picture.jpg','javascript:foo',[],{},encoded+'\n',
    encoded.substring(0,encoded.length-4),large.toString('base64'),'€'.repeat(8000),'A'.repeat(21852),
    Buffer.from('<svg/>').toString('base64'),Buffer.concat([jpeg.subarray(0,-2),Buffer.alloc(16385-jpeg.length),jpeg.subarray(-2)]).toString('base64')]
  for(const input of bad)assert.equal(safeThumb(input),undefined)
  large.writeUInt16BE(16384,sof+5);large.writeUInt16BE(16384,sof+7)
  assert.equal(await inspectPhoto(new Blob([large])),undefined)
  assert.equal(await inspectPhoto(new Blob(['<svg/>'],{type:'image/jpeg'})),undefined)
  assert.equal(await inspectPhoto({size:32*1024*1024+1,slice(){throw Error('unexpected read')}}),undefined)
}
const card=(p,name)=>p.locator('.history .fileCard').filter({hasText:name})
const uploaded=async(p,name,buffer)=>{
  const [chooser]=await Promise.all([p.waitForEvent('filechooser'),action(p,'添加文件').click()])
  await chooser.setFiles({name,mimeType:'image/jpeg',buffer})
  await action(p,'发送').click()
}
const close=async p=>{await action(p,'关闭').click();await p.locator('dialog[open]').waitFor({state:'hidden'})}
const inspect=async(p,width,height)=>{
  await p.setViewportSize({width,height})
  await p.evaluate(()=>new Promise(resolve=>requestAnimationFrame(()=>requestAnimationFrame(resolve))))
  const issues=await p.evaluate(()=>{
    const issues=[],dlg=document.querySelector('dialog[open]'),area=dlg||document.querySelector('.history')
    const bounds=area.getBoundingClientRect()
    const targets=dlg?['.sheetHead [aria-label="关闭"]','.photoTools a','.photoTools .iconBtn']:['.offerActions [aria-label="接收"]','.offerActions [aria-label="拒绝"]']
    if(!dlg)area.scrollTop=area.scrollHeight
    for(const selector of targets){
      const node=area.querySelector(selector)
      if(!node){issues.push('missing '+selector);continue}
      const r=node.getBoundingClientRect()
      if(r.left<bounds.left-1||r.right>bounds.right+1||r.top<bounds.top-1||r.bottom>bounds.bottom+1||
        !node.contains(document.elementFromPoint(r.x+r.width/2,r.y+r.height/2)))issues.push('covered '+selector)
    }
    for(const item of area.querySelectorAll('.fileCard,.photoTools,.sheetHead,.offerActions')){
      if(item.scrollWidth>item.clientWidth+1)issues.push('overflow '+item.className)
    }
    return issues
  })
  await screenshot(p,'photo-'+(await p.locator('dialog[open]').count()?'viewer-':'card-')+width+'x'+height)
  assert.deepEqual(issues,[],width+'×'+height+' '+issues.join(', '))
}
await fixture(async({open,root,code,password,events})=>{
  if((await (await fetch(root+'/v1/health')).json()).transfer_offers!==1)return
  const a=await open(1280,760),b=await open(390,844,true)
  const art=await a.evaluate(async()=>{
    const image=new Image()
    image.src='/harbor.svg';await image.decode()
    const canvas=document.createElement('canvas')
    canvas.width=1440;canvas.height=960
    const ctx=canvas.getContext('2d')
    ctx.fillStyle='#11243a';ctx.fillRect(0,0,1440,960)
    ctx.drawImage(image,0,-380,1440,1800)
    return canvas.toDataURL('image/jpeg',0.94).split(',')[1]
  })
  const original=Buffer.from(art,'base64'),marker=Buffer.from('local-camera-data')
  const data=Buffer.concat([original.subarray(0,2),Buffer.from([255,254,0,marker.length+2]),marker,original.subarray(2)])
  const name='入夜前的海湾 · 原片.jpg'
  const bodies=[]
  a.on('request',r=>{if(r.method()==='POST'&&new URL(r.url()).pathname==='/v1/messages')bodies.push(r.postData())})
  await sign(a,'studio',password,'书房电脑',code)
  await ready(a.locator('.noPeers'))
  await sign(b,'xiaoyu',password,'随身手机',await invite(a,'邀请新成员'))
  await ready(b.locator('.noPeers'))
  await pair(a,b);await enterFriend(a,'随身手机');await enterFriend(b,'书房电脑')
  await Promise.all([a,b].map(p=>p.locator('.toast').waitFor({state:'hidden'})))
  events.length=0
  const transfers=()=>events.filter(([m,path])=>path.includes('/chunks/')||path.endsWith('/fallback')||path.endsWith('/offer/accept')||
    m==='POST'&&(path==='/v1/sessions'||path==='/v1/transfers')).length
  await uploaded(a,name,data)
  const incoming=card(b,name),sent=card(a,name)
  for(const item of [sent,incoming]){
    await item.locator('img.inlinePhoto').waitFor(timeout)
    const t=await item.locator('img').evaluate(async img=>{
      await img.decode()
      return [img.src,img.naturalWidth,img.naturalHeight]
    })
    assert.match(t[0],/^data:image\/jpeg;base64,/)
    assert(t[1]>0&&t[2]>0&&Math.max(t[1],t[2])<=384)
    const jpeg=Buffer.from(t[0].split(',')[1],'base64')
    assert(jpeg.length<=16384&&!jpeg.includes(marker)&&!jpeg.equals(original))
    await checkBounds(jpeg)
    assert.equal(bodies.length,1)
    assert(!bodies[0].includes(name)&&!bodies[0].includes(t[0].split(',')[1]))
  }
  assert.equal(await b.locator('.history .meta [aria-label="消息选项"]').count(),0)
  for(const [w,h] of [[320,294],[360,480],[390,844]])await inspect(b,w,h)
  await screenshot(a,'photo-sent-desktop')
  await sent.click({button:'right'})
  await action(a,'查看大图').waitFor()
  await close(a)
  await sent.click()
  await a.locator('.photoSheet canvas').waitFor()
  await a.keyboard.press('Escape')
  await a.locator('dialog[open]').waitFor({state:'hidden'})
  await incoming.focus()
  await b.keyboard.press('Shift+F10')
  await action(b,'接收原件').waitFor()
  await close(b)
  await incoming.dispatchEvent('pointerdown',{pointerType:'touch',pointerId:9,isPrimary:true,button:0,clientX:20,clientY:100})
  await action(b,'接收原件').waitFor()
  await incoming.dispatchEvent('click')
  await close(b)
  assert.equal(transfers(),0,'long press, keyboard and sender preview must not transfer bytes')
  await incoming.tap()
  await b.locator('.photoSheet canvas').waitFor(timeout)
  const save=b.getByRole('link',{name:'保存文件'})
  const [download]=await Promise.all([b.waitForEvent('download'),save.click()])
  assert.deepEqual(await fs.readFile(await download.path()),data)
  await close(b)
  assert.equal(events.filter(([m,path])=>m==='POST'&&path.endsWith('/offer/accept')).length,1)
  const before=events.filter(([m,path])=>m==='GET'&&(path.includes('/chunks/')||path.endsWith('/fallback'))).length
  await incoming.tap()
  await b.locator('.photoSheet canvas').waitFor()
  await action(b,'放大图片').click()
  await b.locator('.photoViewport.zoomed').waitFor()
  await action(b,'适应窗口').click()
  for(const [w,h] of [[320,294],[360,480],[844,390],[1280,760],[390,844]])await inspect(b,w,h)
  await close(b)
  assert.equal(events.filter(([m,path])=>m==='GET'&&(path.includes('/chunks/')||path.endsWith('/fallback'))).length,before)
  const invalid='无法显示的旧图.jpg'
  await uploaded(a,invalid,Buffer.from('<svg>not an image</svg>'))
  await card(b,invalid).waitFor(timeout)
  assert.equal(await card(b,invalid).locator('img').count(),0)
  await card(b,invalid).tap()
  await b.getByRole('link',{name:'保存文件'}).waitFor(timeout)
  assert.equal(await b.locator('dialog[open] img,dialog[open] iframe').count(),0)
  await close(b)
  console.log('PASS encrypted bounded JPEG, no original before tap, owner preview, keyboard/right-click/hold, verified bytes, direct reopening, zoom, invalid fallback and eight responsive layouts')
})
