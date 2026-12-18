// A synthetic approved peer used only by local browser integration tests.
// Works exclusively against the on-demand disposable 127.0.0.1 fixture.
import sodium from 'libsodium-wrappers-sumo'
import {randomUUID,randomFillSync} from 'node:crypto'
import {readFile} from 'node:fs/promises'
import assert from 'node:assert/strict'
import {action} from './fixture.mjs'
await sodium.ready
const b64=buf=>Buffer.from(buf).toString('base64')
const raw=str=>Buffer.from(str,'base64')
// The test-only native-shaped peer uses the same generated client engine as
// the UI. It receives no browser secret or session, and never logs the packets.
async function step(data){
  const wasm=await readFile(new URL('../src/account-engine.wasm',import.meta.url))
  const {instance}=await WebAssembly.instantiate(wasm,{env:{padesk_random:(p,n)=>{
    randomFillSync(new Uint8Array(instance.exports.memory.buffer,p,n))
    return 0
  }}})
  const a=instance.exports,p=a.padesk_allocate()
  const input=Buffer.from(JSON.stringify(data))
  try{
    assert(input.length<16384)
    new Uint8Array(a.memory.buffer,p,input.length).set(input)
    const n=a.padesk_account_run(p,input.length,p+16384,16384)
    assert(n>0&&n<=16384)
    return JSON.parse(new TextDecoder().decode(new Uint8Array(a.memory.buffer,p+16384,n)))
  }finally{input.fill(0);a.padesk_release(p)}
}
export async function peer(root,viewer,username,password,name='Windows 测试窗',caps=['chat','files','remote-host-v1']){
  assert(/^http:\/\/127\.0\.0\.1:\d+$/.test(root))
  const keys=sodium.crypto_box_keypair()
  async function request(path,body,bearer,method,expected=200){
    const headers={'Content-Type':'application/json'}
    if(bearer)headers.Authorization='Bearer '+bearer
    const r=await fetch(root+'/v1'+path,{headers,redirect:'error',method:method??(body?'POST':'GET'),body:body?JSON.stringify(body):undefined})
    if(r.status!==expected)throw Error(path.split('/')[1]+' returned '+r.status)
    return r.json()
  }
  const public_key=b64(keys.publicKey)
  const c=await request('/auth/challenge',{public_key})
  const proof=b64(sodium.crypto_box_seal_open(raw(c.box),keys.publicKey,keys.privateKey))
  const common={username,name,public_key,platform:'windows',proof,challenge_id:c.id}
  let auth
  if(c.opaque===1){
    const {legacy_salt}=await request('/auth/opaque/options',{username})
    const start=await step({op:'begin',mode:'login',password,legacy_salt})
    const {id,reply}=await request('/auth/opaque/start',{...common,mode:'login',request:start.request})
    const end=await step({op:'finish',state:start.state,password,reply})
    auth=await request('/auth/opaque/finish',{id,proof:end.proof})
  }else auth=await request('/auth/login',{...common,password})
  const {device,token}=auth
  assert.equal(device.status,'pending')
  assert.match(device.id,/^[0-9a-f-]{36}$/)
  await viewer.locator('.peerList .peer[data-id="'+device.id+'"]:has(.pendingLabel)').click()
  const [approved]=await Promise.all([
    viewer.waitForResponse(r=>r.request().method()==='POST'&&new URL(r.url()).pathname==='/v1/devices/'+device.id+'/approve'),
    action(viewer,'批准设备').click()
  ])
  assert(approved.ok())
  const api=(path,data,method,expected)=>request(path,data,token,method,expected)
  await api('/devices/heartbeat',{capabilities:caps})
  const partner=(await api('/devices')).devices.find(d=>d.user_id===device.user_id&&d.platform==='web'&&d.status==='active')
  assert(partner)
  const pub=raw(partner.public_key)
  const seal=packet=>{
    const nonce=sodium.randombytes_buf(24)
    const plain=Buffer.from(JSON.stringify(packet))
    return b64(Buffer.concat([nonce,sodium.crypto_box_easy(plain,nonce,pub,keys.privateKey)]))
  }
  const open=packet=>{
    const body=raw(packet)
    return JSON.parse(Buffer.from(sodium.crypto_box_open_easy(body.subarray(24),body.subarray(0,24),pub,keys.privateKey)).toString('utf8'))
  }
  async function send(text){
    const id=randomUUID(),to=partner.id
    const body=seal({v:1,id,text,from:device.id,to,kind:'text'})
    return api('/messages',{to,body,id})
  }
  async function signal(sid,t,params={}){
    const id=randomUUID(),to=partner.id,kind='remote'
    const payload=seal({id,v:1,from:device.id,to,kind,t,sid,at:Math.floor(Date.now()/1000),...params})
    await api('/sessions',{id,to,kind,payload})
  }
  let cursor=0,inbox=[]
  async function nextSignal(type,ms=13000){
    const end=Date.now()+ms
    while(Date.now()<end){
      if(!inbox.length){
        const page=await api('/events?after='+cursor+'&wait_ms=1000&limit=50&inline=1')
        cursor=page.cursor
        inbox=page.events.filter(e=>e.type==='signal')
      }
      const e=inbox.shift()
      if(!e)continue
      const s=e.signal||await api('/sessions/'+e.id)
      const msg=open(s.payload)
      assert.equal(msg.from,partner.id);assert.equal(msg.to,device.id)
      assert.equal(s.id,msg.id);assert.equal(s.kind,msg.kind)
      if(msg.t===type)return msg
      if(msg.t==='end'&&type!=='request')throw Error('Session closed before '+type)
    }
    throw Error('Timeout waiting for '+type)
  }
  await viewer.locator('button[aria-label=刷新设备]').first().evaluate(b=>b.click())
  return {api,partner,device,signal,send,nextSignal,open,seal}
}


