// Ephemeral UI suite. Live and wired deployment checks have separate entry points.
import {spawn} from 'node:child_process'
import {fileURLToPath} from 'node:url'
import {performance} from 'node:perf_hooks'
import assert from 'node:assert/strict'
const here=fileURLToPath(new URL('../',import.meta.url))
const webkit=process.argv.includes('--webkit')
const video=process.argv.includes('--video')
assert(!webkit||!video,'The Windows WebKit harness has no WebRTC')
assert(!process.env.PADESK_QA_MODE,'Do not mix native/wired fixtures with this loopback run')
const suite=['shell','account-runtime','browser','help','layout','compact','history','transfer','quota','members','friends','friend-devices','friend-unread','friend-sync','friend-files']
suite.push('account-history','recovery','storage-history','history-gap','attachment-draft','friend-download','small-files','offers','offer-state','offer-layout','photo-message')
if(process.env.PACORE_TEST_LEGACY_BIN)suite.push('migration')
if(process.env.PACORE_TEST_LEGACY_BIN&&process.env.PADESK_TEST_LEGACY_WEB)suite.push('shell-upgrade')
if(process.env.PACORE_TEST_BEFORE_OFFERS)suite.push('offer-upgrade')
if(!webkit)suite.push('voice','direct','no-http-fallback')
if(video)suite.push('video')
const failed=[]
const kind=webkit?'WebKit':'Chromium'
console.log('START',kind,suite.join(' '))
for(const test of suite){
  const start=performance.now()
  const env={...process.env}
  if(webkit)env.PADESK_TEST_BROWSER='webkit'
  if(!webkit&&env.PADESK_TEST_BROWSER==='webkit')delete env.PADESK_TEST_BROWSER
  const result=await new Promise((resolve,reject)=>{
    const child=spawn(process.execPath,['tests/'+test+'.mjs'],{cwd:here,env,windowsHide:true,stdio:'inherit'})
    child.on('error',reject)
    child.on('exit',code=>resolve(code))
  })
  if(result!==0)failed.push(test)
  console.log(result===0?'OK':'FAIL',test,Math.round(performance.now()-start),'ms')
}
console.log('END',kind,'passed',suite.length-failed.length,'/',suite.length,'failed',failed)
if(failed.length)process.exitCode=1

