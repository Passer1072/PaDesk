// Keep Argon2 off the UI thread. Each worker has its own private WASM
// memory, is used for one step only, and is terminated even on errors.
interface AccountStep {
  state:string
  request:Record<string,string>
  proof:Record<string,string>
  key:string
  old_key?:string
}
export async function accountRun(input:Record<string,unknown>):Promise<AccountStep>{
  const worker=new Worker(new URL('./account-worker.ts',import.meta.url),{type:'module'})
  let timer=0
  try{
    return await new Promise<AccountStep>((resolve,reject)=>{
      const fail=()=>reject(Error('账号验证失败，请检查登录信息与客户端版本'))
      timer=window.setTimeout(fail,60000)
      worker.onerror=worker.onmessageerror=fail
      worker.onmessage=e=>{
        const result=e.data
        if(result && (input.op==='begin'?result.request && typeof result.state==='string':result.proof && typeof result.key==='string'))resolve(result)
        else fail()
      }
      worker.postMessage(input)
    })
  }finally{clearTimeout(timer);worker.terminate()}
}
