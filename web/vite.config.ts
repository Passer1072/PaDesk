import {defineConfig, loadEnv} from 'vite'
import {configuredLAN} from './scripts/lan.mjs'

// Keep the large WASM runtime in its own content-addressed asset. UI-only
// changes should not require replacing or re-parsing it on the login screen.
export default defineConfig(({mode})=>{
  const privateBuild=mode==='private-lan'
  const lan=privateBuild?configuredLAN(loadEnv(mode,process.cwd(),'PADESK_LAN_ORIGINS').PADESK_LAN_ORIGINS):[]
  const outDir=privateBuild?'../build/web-lan/dist':mode==='public-release'?'../build/web-public/dist':'dist'
  return {
    // Public builds ignore all private env files, even on the maintainer's PC.
    envDir:false,
    define:{__PADESK_LAN_ORIGINS__:JSON.stringify(lan)},
    build:{
      outDir,
      emptyOutDir:true,
      rolldownOptions:{
        output:{
          codeSplitting:{
            groups:[{name:'crypto',test:/[\\/]node_modules[\\/]libsodium-sumo[\\/]/}]
          }
        }
      }
    }
  }
})
