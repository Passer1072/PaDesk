import {fixture,sign,screenshot,action} from './fixture.mjs'
import {peer} from './synthetic.mjs'
import {setTimeout as delay} from 'node:timers/promises'
import assert from 'node:assert/strict'
await fixture(async({open,root,code,password,events,stub})=>{
  const p=await open(390,740,true)
  const modern=(await (await fetch(root+'/v1/health')).json()).history_sync===1
  const user='history-qa'
  await sign(p,user,password,'移动端',code)
  await p.locator('.noPeers').waitFor()
  const other=await peer(root,p,user,password,'书房电脑',['chat','files'])
  const samples=Array.from({length:113},(_,i)=>'测试第 '+String(i+1).padStart(3,'0')+' 条'+(i%8===0?' · 这条消息比较长，验证中英文换行时是否仍然能保留正确的像素锚点。':''))
  const sent=[]
  for(const msg of samples)sent.push(await other.send(msg))
  await p.reload()
  events.length=0
  await sign(p,user,password,'移动端')
  const name=action(p,'书房电脑').first()
  await name.waitFor()
  const pages=()=>{
    const all=events.filter(([m,u])=>m==='GET'&&u===(modern?'/v1/history/index':'/v1/messages')).map(([,,q])=>new URLSearchParams(q))
    // A backfill event can refresh the status of an existing window. Paging
    // must still request distinct, exclusively-bounded 40-row ranges.
    return modern?all.filter((q,i)=>all.findIndex(row=>row.get('before')===q.get('before'))===i):all
  }
  assert.equal(pages().length,0,'no eager conversation history')
  await name.click()
  const list=p.locator('.history'),messages=list.locator('[data-mid]')
  await list.getByText(samples.at(-1),{exact:true}).waitFor()
  assert.equal(await messages.count(),40)
  assert.equal(pages().length,1)
  assert.equal(pages()[0].get('limit'),'40')
  assert.equal(pages()[0].get('before'),'0')
  await delay(450)
  const read=events.filter(([m,u])=>m==='POST'&&u==='/v1/messages/read')
  assert(read.length>=1&&read.length<=2)
  const first=await other.api('/messages/'+sent[73].id+(modern?'?history=1':''))
  const end=await other.api('/messages/'+sent.at(-1).id+(modern?'?history=1':''))
  assert.equal(first.read_at,null,'an offscreen message must remain unread')
  assert(end.read_at>0)
  console.log('PASS no eager history; exactly one 40-row page. Visible messages only, batch read receipts')
  const scroll=async(count)=>{
    const seen=await list.evaluate(el=>{
      el.scrollTop=109
      const top=el.getBoundingClientRect().top
      const row=[...el.querySelectorAll('[data-mid]')].find(n=>n.getBoundingClientRect().bottom>top)
      return {id:row.dataset.mid,offset:row.getBoundingClientRect().top-top}
    })
    await p.waitForFunction(expected=>document.querySelectorAll('.history [data-mid]').length===expected,count)
    const after=await list.evaluate((el,id)=>el.querySelector('[data-mid="'+id+'"]').getBoundingClientRect().top-el.getBoundingClientRect().top,seen.id)
    const drift=Math.abs(seen.offset-after)
    assert(drift<=1,'oldest visible row moved '+drift+'px')
    return drift
  }
  const drift1=await scroll(80),drift2=await scroll(113)
  assert.equal(pages().length,3)
  assert.equal(pages()[1].get('before'),String(sent[73].seq))
  assert.equal(pages()[2].get('before'),String(sent[33].seq))
  const ids=await messages.evaluateAll(l=>l.map(n=>n.dataset.mid))
  assert.deepEqual(ids,sent.map(m=>m.id))
  console.log('PASS 40+40+33, no duplicates, top anchor drift in CSS px',drift1,drift2)
  await action(p,'搜索会话').click()
  await p.getByRole('searchbox',{name:'搜索会话'}).fill('第 006')
  await list.getByText(samples[5],{exact:true}).waitFor()
  assert.equal(await messages.count(),1)
  await action(p,'取消搜索').click()
  const link='https://example.com/test?q=1'
  const visible='测试 '+link+' <img src=x onerror=alert(1)>'
  await list.evaluate(el=>{el.scrollTop=el.scrollHeight})
  const newest=await other.send(visible)
  await list.getByText(visible,{exact:true}).first().waitFor().catch(async()=>await list.locator('a').first().waitFor())
  const anchor=list.locator('a').first()
  assert.equal(await anchor.getAttribute('href'),link)
  assert((await anchor.getAttribute('rel')).includes('noopener'))
  assert.equal(await list.locator('img').count(),0)
  await list.locator('[data-mid="'+newest.id+'"] button').click()
  await action(p,'引用').click()
  await p.locator('.composerText').fill('不能丢失这段草稿')
  await other.api('/messages/'+newest.id+'/retract',{})
  await list.getByText('消息已撤回',{exact:true}).first().waitFor()
  await action(p,'发送').click()
  assert.equal(await p.locator('.composerText').inputValue(),'不能丢失这段草稿')
  await action(p,'取消引用').click()
  const sends=()=>events.filter(([method,path])=>method==='POST'&&path==='/v1/messages').length
  const start=sends()
  const pending=list.locator('.mine.outbox')
  for(const attempt of ['发送','重试']){
    let resume
    stub.waitForMessage=new Promise(r=>{resume=r})
    stub.failMessage=attempt==='发送'
    try{
      await action(p,attempt).click()
      await pending.getByText('发送中…',{exact:true}).waitFor()
      assert.equal(await pending.locator('button').count(),0)
      assert.equal(await pending.getByText('不能丢失这段草稿',{exact:true}).count(),1)
    }finally{resume();delete stub.waitForMessage}
    if(attempt==='发送'){
      await action(p,'重试').waitFor()
      assert(await action(p,'丢弃').isVisible())
    }
  }
  const outgoing=list.locator('.mine[data-mid]').filter({hasText:'不能丢失这段草稿'})
  await outgoing.waitFor()
  assert.equal(await pending.count(),0)
  assert.equal(await outgoing.count(),1)
  assert.equal(sends(),start+2)
  console.log('PASS in-flight actions hidden, failed POST preserved, one confirmed delivery after retry')
  await outgoing.getByRole('button',{name:'消息选项'}).click()
  await action(p,'撤回').click()
  await action(p,'取消').click()
  await outgoing.getByRole('button',{name:'消息选项'}).click()
  await action(p,'撤回').click()
  await action(p,'撤回').click()
  await list.locator('.mine .notice').waitFor()
  await action(p,'更多操作').click()
  await action(p,'置顶会话').click()
  await action(p,'更多操作').click()
  await action(p,'取消置顶').click()
  await screenshot(p,'history')
  console.log('PASS search, URL, plain text handling, invalidated quote keeps draft, recall and pin')
})
