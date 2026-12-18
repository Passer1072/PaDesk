import {execFileSync} from 'node:child_process'
import {copyFileSync} from 'node:fs'
import {fileURLToPath} from 'node:url'
import {resolve,dirname} from 'node:path'
const dir=dirname(fileURLToPath(import.meta.url))
const target=process.env.CARGO_TARGET_DIR?resolve(process.env.CARGO_TARGET_DIR):resolve(dir,'target')
execFileSync('cargo',['build','--release','--locked','--manifest-path',resolve(dir,'Cargo.toml'),'--target','wasm32-unknown-unknown','--target-dir',target],{stdio:'inherit'})
copyFileSync(resolve(target,'wasm32-unknown-unknown/release/padesk_account.wasm'),resolve(dir,'../web/src/account-engine.wasm'))
