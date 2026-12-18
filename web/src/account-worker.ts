import binary from './account-engine.wasm?url'

interface Engine {
  memory:WebAssembly.Memory
  padesk_allocate():number
  padesk_release(p:number):void
  padesk_account_run(input:number,count:number,output:number,cap:number):number
}

self.onmessage=async event=>{
  let api:Engine|undefined
  let ptr=0
  const input=new TextEncoder().encode(JSON.stringify(event.data))
  try{
    if(!input.length||input.length>16384||!self.isSecureContext)throw Error()
    const wasm=await fetch(binary,{credentials:'omit',mode:'same-origin',redirect:'error'})
    if(!wasm.ok)throw Error()
    const {instance}=await WebAssembly.instantiate(await wasm.arrayBuffer(),{env:{
      padesk_random:(p:number,n:number)=>{
        if(!api||n<=0||n>65536)return -1
        self.crypto.getRandomValues(new Uint8Array(api.memory.buffer,p,n))
        return 0
      }
    }})
    api=instance.exports as unknown as Engine
    ptr=api.padesk_allocate()
    new Uint8Array(api.memory.buffer,ptr,input.length).set(input)
    const length=api.padesk_account_run(ptr,input.length,ptr+16384,16384)
    if(length<1||length>16384)throw Error()
    const output=new Uint8Array(api.memory.buffer,ptr+16384,length)
    self.postMessage(JSON.parse(new TextDecoder('utf-8',{fatal:true}).decode(output)))
  }catch{self.postMessage(null)}
  finally{input.fill(0);if(ptr)api?.padesk_release(ptr)}
}
