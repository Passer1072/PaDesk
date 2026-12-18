"""Fetch pinned C++ dependencies and Linux build tools. No global installation."""
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
import requests, zipfile, hashlib
root = Path(__file__).resolve().parents[1]
dist = root/'build'/'dist'
dist.mkdir(parents=True, exist_ok=True)
packages=[
('paullouisageneau/libdatachannel','v0.25.0','libdatachannel-v0.25.0-windows-x64.zip','rtcwin.zip'),
('paullouisageneau/libdatachannel','v0.25.0','libdatachannel-v0.25.0.zip','rtc.zip'),
('Kitware/CMake','v4.5.1','cmake-4.5.1-linux-x86_64.tar.gz','cmake.tar.gz'),
('ninja-build/ninja','v1.13.2','ninja-linux.zip','ninja.zip'),
('ip7z/7zip','26.06','7z2606-linux-x64.tar.xz','7zz.tar.xz'),
('jedisct1/libsodium','1.0.22-RELEASE','libsodium-1.0.22.tar.gz','sodium.tar.gz'),
('jedisct1/libsodium','1.0.22-RELEASE','libsodium-1.0.22-msvc.zip','sodium-msvc.zip'),
]
def run(row):
    slug,version,asset,file=row
    for _ in range(3):
        try:
            info=requests.get(f'https://api.github.com/repos/{slug}/releases/tags/{version}',timeout=20).json()
            spec=next(a for a in info['assets'] if a['name']==asset)
            dest=dist/file
            def check(data):return 'sha256:'+hashlib.sha256(data).hexdigest()==spec['digest']
            if dest.exists() and check(dest.read_bytes()): print('cached',file,flush=True);return
            r=requests.get(spec['browser_download_url'],timeout=130)
            r.raise_for_status()
            if not check(r.content):raise ValueError('digest verification failed')
            dest.write_bytes(r.content)
            print('ok',asset,len(r.content),flush=True)
            if file=='rtcwin.zip':
                zipfile.ZipFile(dest).extractall(root/'vendor'/'rtc')
            if file=='sodium-msvc.zip' and not (root/'vendor'/'libsodium').exists():
                zipfile.ZipFile(dest).extractall(root/'vendor')
            return
        except Exception as exc: print(file,type(exc).__name__,str(exc)[:100],flush=True)
    raise RuntimeError(file)
with ThreadPoolExecutor(7) as pool:list(pool.map(run,packages))
