// Run the real build configuration and API in memory. No backend or sockets.
import assert from 'node:assert/strict'
import {runInNewContext} from 'node:vm'
import {build} from 'vite'
import {configuredLAN} from '../scripts/lan.mjs'

const trusted='https://10.45.67.89:8743'
process.env.PADESK_LAN_ORIGINS=trusted
assert.deepEqual(configuredLAN(trusted+', '+trusted),[trusted])
for(const bad of [undefined,'','http://10.0.0.1:80','https://10.0.0.1','https://172.15.0.1:443',
  'https://172.32.0.1:443','https://example.invalid:443','https://203.0.113.1:8443',
  'https://10.0.0.*:443','https://10.0.0.1:65536','https://10.0.0.1:0','https://a@10.0.0.1:443',
  trusted+'/path',trusted+'?q=1',trusted+','])assert.throws(()=>configuredLAN(bad))

for(const mode of ['production','public-release','private-lan','rtc-lab']){
  const result=await build({mode,logLevel:'error',build:{
    write:false,emptyOutDir:false,minify:false,
    lib:{entry:'src/api.ts',formats:['iife'],name:'ApiLib'},
    rolldownOptions:{output:{codeSplitting:false}}
  }})
  const js=[result].flat().flatMap(b=>b.output).find(f=>f.isEntry).code
  assert.equal(js.includes(trusted),mode==='private-lan')
  for(const origin of ['http://localhost:1234','https://127.0.0.1:443',trusted,
    'http://10.45.67.89:8743','https://10.45.67.89:8744','https://10.45.67.88:8743',
    'https://localhost.example.invalid','https://app.example.invalid/?lan='+trusted]){
    const calls=[]
    const {Api}=runInNewContext(js+'\n;ApiLib',{
      location:new URL(origin),AbortController,Headers,setTimeout,clearTimeout,
      fetch:async path=>{calls.push(path);return {ok:true,json:async()=>({})}}
    })
    const api=new Api()
    const small='/transfers/0bc46ce2-3494-4ace-8fd6-7f11720491cf/fallback'
    for(const method of ['GET','PUT']){
      await assert.rejects(api.response(small,{method},()=>{}),/未授权/)
      await assert.rejects(api.response(small+'?index=0',{method},()=>{}),/未授权/)
    }
    assert.deepEqual(calls,[],'No device token, no calls to the small-file endpoint')
    await api.post('/transfers',{})
    const chunk='/transfers/abc/chunks/1'
    const put=path=>api.response(path,{method:'PUT',body:new Uint8Array(3)},()=>{})
    const allow=mode!=='rtc-lab'&&(origin.includes('://localhost:')||origin.includes('://127.0.0.1:')||
      origin===trusted&&mode==='private-lan')
    if(allow){
      await api.get(chunk)
      await put(chunk)
      assert.deepEqual(calls,['/v1/transfers','/v1'+chunk,'/v1'+chunk])
    }else{
      await assert.rejects(api.get(chunk),/WebRTC/)
      await assert.rejects(put(chunk),/WebRTC/)
      await assert.rejects(put('/transfers'),/WebRTC/)
      await assert.rejects(api.get('/transfers/abc/%63hunks/1'),/无效/)
      assert.deepEqual(calls,['/v1/transfers'])
    }
  }
  console.log('PASS',mode,'same-origin metadata, HTTP chunk policy and LAN isolation')
}
