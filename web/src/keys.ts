import sodium from 'libsodium-wrappers-sumo'
import {sha256} from '@noble/hashes/sha2.js'
import {utf8, validId, type Body, type Device, type Message} from './types'

export const b64=(b:Uint8Array)=>sodium.to_base64(b,sodium.base64_variants.ORIGINAL)
export const raw=(s:string)=>sodium.from_base64(s,sodium.base64_variants.ORIGINAL)
export const digest=(b:Uint8Array)=>sodium.to_hex(sha256(b))
// Large immutable file pieces use the platform SHA-256 implementation.
// Keep tiny synchronous identity fingerprints off this asynchronous path.
export const localView=(bytes:Uint8Array)=>bytes.buffer instanceof ArrayBuffer
  ?new Uint8Array(bytes.buffer,bytes.byteOffset,bytes.byteLength):Uint8Array.from(bytes)
export async function pieceDigest(bytes:Uint8Array){
  const result=await crypto.subtle.digest('SHA-256',localView(bytes))
  return sodium.to_hex(new Uint8Array(result))
}
export const fingerprint=(pub:string)=>digest(raw(pub)).toUpperCase().match(/.{8}/g)!.join(' ')
const join=(a:Uint8Array,b:Uint8Array)=>{
  const all=new Uint8Array(a.length+b.length)
  all.set(a);all.set(b,a.length)
  return all
}
const read=(a:Uint8Array)=>JSON.parse(new TextDecoder('utf-8',{fatal:true}).decode(a))
const random=(size:number)=>sodium.randombytes_buf(size)

interface Wrapped {v:1; salt:string; iv:string; ciphertext:string}
async function passwordKey(password:string,salt:Uint8Array) {
  const material=await crypto.subtle.importKey('raw',utf8(password),'PBKDF2',false,['deriveKey'])
  return crypto.subtle.deriveKey({name:'PBKDF2',salt:Uint8Array.from(salt),iterations:600000,hash:'SHA-256'},material,
    {name:'AES-GCM',length:256},false,['encrypt','decrypt'])
}

export class Identity {
  readonly publicKey:string
  private cacheKey:Uint8Array
  private alive=true
  private constructor(private storeName:string,private record:string,private sk:Uint8Array){
    this.publicKey=b64(sodium.crypto_scalarmult_base(sk))
    this.cacheKey=sodium.crypto_generichash(32,utf8('PaDesk web v1 local storage'),sk)
  }
  static async unlock(user:string,password:string) {
    if(!isSecureContext || !crypto.subtle)throw Error('需使用 HTTPS 安全连接')
    await sodium.ready
    const name='padesk.1.'+digest(utf8(user))
    const committed=localStorage.getItem(name)
    const existing=committed||localStorage.getItem(name+'.pending')
    if(existing){
      try{
        const record:Wrapped=JSON.parse(existing)
        if(record.v!==1)throw Error()
        const key=await passwordKey(password,raw(record.salt))
        const secret=await crypto.subtle.decrypt({name:'AES-GCM',iv:Uint8Array.from(raw(record.iv)),additionalData:utf8(name)},key,Uint8Array.from(raw(record.ciphertext)))
        if(secret.byteLength!==32)throw Error()
        return new Identity(name,existing,new Uint8Array(secret))
      }catch{
        if(committed)throw Error('无法解锁这台设备的密钥，请核对密码。原密钥已保留。')
        // An interrupted, unconfirmed registration must not lock out a valid login.
      }
    }
    const salt=random(16),iv=random(12),key=await passwordKey(password,salt)
    const sk=sodium.crypto_box_keypair().privateKey
    const cipher=await crypto.subtle.encrypt({name:'AES-GCM',iv:Uint8Array.from(iv),additionalData:utf8(name)},key,Uint8Array.from(sk))
    const record=JSON.stringify({v:1,salt:b64(salt),iv:b64(iv),ciphertext:b64(new Uint8Array(cipher))})
    // Check storage before starting an enrollment that cannot be rolled back.
    localStorage.setItem(name+'.probe',record)
    localStorage.removeItem(name+'.probe')
    return new Identity(name,record,sk)
  }
  stage(){
    if(localStorage.getItem(this.storeName))return
    const key=this.storeName+'.pending'
    const current=localStorage.getItem(key)
    if(current&&current!==this.record)throw Error('此设备有未确认的注册，请先使用原密码登录')
    localStorage.setItem(key,this.record)
  }
  unstage(){
    const key=this.storeName+'.pending'
    if(localStorage.getItem(key)===this.record)localStorage.removeItem(key)
  }
  commit(){
    const old=localStorage.getItem(this.storeName)
    if(old && old!==this.record)throw Error('另一标签页已登录，请刷新后重试')
    localStorage.setItem(this.storeName,this.record)
    this.unstage()
  }
  proof(box:string) {
    this.check()
    const plain=sodium.crypto_box_seal_open(raw(box),raw(this.publicKey),this.sk)
    if(plain.length!==32)throw Error('无法确认 PaCore 设备验证请求')
    const out=b64(plain)
    sodium.memzero(plain)
    return out
  }
  private check(){if(!this.alive)throw Error('本机已锁定')}
  pin(peer:Device){
    this.check()
    if(!validId(peer.id) || raw(peer.public_key).length!==32 || peer.status!=='active')throw Error('设备身份未经确认')
    const storageKey=this.storeName+'.peer.'+peer.id
    const old=localStorage.getItem(storageKey)
    if(!old)localStorage.setItem(storageKey,b64(this.localSeal(storageKey,{key:peer.public_key,user:peer.user_id})))
    else{
      const previous=this.localOpen<{key:string;user:string}>(storageKey,raw(old))
      if(previous.key!==peer.public_key || previous.user!==peer.user_id)throw Error('对端密钥已变更，已停止连接。请在可信设备上核实身份。')
    }
    return raw(peer.public_key)
  }
  localSeal(scope:string,value:unknown){
    this.check()
    const nonce=random(24)
    return join(nonce,sodium.crypto_aead_xchacha20poly1305_ietf_encrypt(utf8(JSON.stringify(value)),utf8(scope),null,nonce,this.cacheKey))
  }
  localOpen<T>(scope:string,data:Uint8Array):T{
    this.check()
    return read(sodium.crypto_aead_xchacha20poly1305_ietf_decrypt(null,data.subarray(24),utf8(scope),data.subarray(0,24),this.cacheKey))
  }
  seal(peer:Device,value:unknown){
    const nonce=random(24)
    return b64(join(nonce,sodium.crypto_box_easy(utf8(JSON.stringify(value)),nonce,this.pin(peer),this.sk)))
  }
  open<T>(peer:Device,body:string):T{
    const box=raw(body)
    return read(sodium.crypto_box_open_easy(box.subarray(24),box.subarray(0,24),this.pin(peer),this.sk))
  }
  message(peer:Device,me:string,m:Message){
    if(m.retracted)return
    const d=this.open<Body>(peer,m.body)
    if(!validId(m.id)||d.v!==1||d.id!==m.id||d.from!==m.from||d.to!==m.to||
      !(d.from===me&&d.to===peer.id||d.to===me&&d.from===peer.id)||
      !['text','file','folder','image','video','voice'].includes(d.kind)||
      typeof d.text!=='string'||(d.quote!==undefined&&typeof d.quote!=='string')||
      (d.reply_to!==undefined&&!validId(d.reply_to))||
      (d.kind==='text'?!!m.transfer_id||!!d.attachment:!validId(m.transfer_id)||d.attachment?.id!==m.transfer_id))
      throw Error('消息校验未通过')
    return d
  }
  destroy(){
    if(this.alive){sodium.memzero(this.sk);sodium.memzero(this.cacheKey)}
    this.alive=false
  }
}

export function chunkEncode(id:string,index:number,key:string,plain:Uint8Array){
  const nonce=random(24)
  return join(nonce,sodium.crypto_aead_xchacha20poly1305_ietf_encrypt(plain,utf8(id+':'+index),null,nonce,raw(key)))
}
export function chunkDecode(id:string,index:number,key:string,box:Uint8Array){
  try{return sodium.crypto_aead_xchacha20poly1305_ietf_decrypt(null,box.subarray(24),utf8(id+':'+index),box.subarray(0,24),raw(key))}
  catch{throw Error('分块认证失败，已停止保存')}
}



