import {readFile} from 'node:fs/promises'
import assert from 'node:assert/strict'

const read=async file=>(await readFile(file,'utf8')).replaceAll('\r\n','\n').trimEnd()

// Read the exact notices from the installed packages, including transitive
// runtime dependencies and the build helpers included in the generated code.
export async function notices(){
  const lock=JSON.parse(await read('package-lock.json'))
  const dependencies=Object.keys(lock.packages).filter(dir=>dir&&!lock.packages[dir].dev).sort()
  const sections=['PaDesk Web '+lock.version+' • Third-party notices\n'+
    'PaDesk is licensed under GPL-3.0-only. See the accompanying LICENSE.\n'+
    'The components listed below retain their respective notices and terms.']
  for(const dir of [...dependencies,'node_modules/vite','node_modules/rolldown']){
    assert(/^node_modules\/(?:@[\w-]+\/)?[\w.-]+$/.test(dir),'Review dependency layout before distributing')
    const pkg=JSON.parse(await read(dir+'/package.json'))
    assert.equal(pkg.version,lock.packages[dir].version)
    const body=dir==='node_modules/vite'
      ?(await read(dir+'/LICENSE.md')).split('\n# Licenses of bundled dependencies')[0].trimEnd()
      :await read(dir+'/LICENSE')
    assert(body.includes('Copyright')&&body.includes('Permission'),'Missing notice for '+pkg.name)
    const heading=pkg.name+' '+pkg.version+(dependencies.includes(dir)?'':' (generated runtime helpers)')
    sections.push(heading+'\n'+'='.repeat(heading.length)+'\n\n'+body)
  }
  const rust=await read('../desktop/licenses/account-rust.txt')
  assert(rust.includes('opaque-ke ')&&rust.includes('argon2 '),'Missing account library notices')
  sections.push(rust)
  return sections.join('\n\n\n')+'\n'
}
