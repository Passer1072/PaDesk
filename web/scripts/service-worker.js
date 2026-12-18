// The build prepends version and assets. Only that static manifest is precached.
// Never reload another tab, claim an uncontrolled page or cache an API response.
const appCache=k=>/^padesk-shell-[0-9a-f]{16}$/.test(k)
const immutable=/^\/assets\/[a-zA-Z0-9_-]+-[a-zA-Z0-9_-]{8}\.(?:js|css|wasm)$/

self.addEventListener('install',event=>event.waitUntil((async()=>{
  const cache=await caches.open(version)
  await cache.addAll(assets.map(url=>new Request(url,{cache:'no-cache',credentials:'omit',redirect:'error'})))
  // Old cache-first workers could stay active indefinitely with a second tab
  // open. Switch only after the entire new generation was fetched.
  if(self.registration.active)await self.skipWaiting()
})()))

self.addEventListener('activate',event=>event.waitUntil((async()=>{
  const old=(await caches.keys()).filter(k=>appCache(k)&&k!==version)
  // Existing tabs can still import a lazy chunk by its old content hash.
  if((await self.clients.matchAll({type:'window',includeUncontrolled:true})).length)old.pop()
  await Promise.all(old.map(k=>caches.delete(k)))
})()))

async function cached(key){
  try{return await (await caches.open(version)).match(key)}catch{return undefined}
}

async function navigation(request){
  const offline=await cached('/index.html')
  const controller=new AbortController()
  const timer=offline&&setTimeout(()=>controller.abort(),4500)
  try{
    const response=await fetch(request,{cache:'no-cache',signal:controller.signal})
    // Respect access denials. Only a transient failure can use the offline UI.
    return offline&&response.status>=500?offline:response
  }catch(e){
    if(offline)return offline
    throw e
  }finally{clearTimeout(timer)}
}

async function historicalChunk(key,request){
  try{
    const previous=(await caches.keys()).filter(k=>appCache(k)&&k!==version).pop()
    if(previous){
      const hit=await caches.match(key,{cacheName:previous})
      if(hit)return hit
    }
  }catch{}
  return fetch(request)
}

self.addEventListener('fetch',event=>{
  const req=event.request,u=new URL(req.url)
  if(req.method!=='GET'||u.origin!==self.location.origin||u.search||req.headers.has('authorization'))return
  const key=u.pathname==='/'?'/index.html':u.pathname
  if(key==='/index.html'&&req.mode==='navigate')event.respondWith(navigation(req))
  else if(assets.includes(key))event.respondWith(cached(key).then(hit=>hit||fetch(req)))
  else if(immutable.test(key))event.respondWith(historicalChunk(key,req))
})
