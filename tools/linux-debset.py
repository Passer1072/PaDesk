"""Export WSL Ubuntu package URLs and hashes. Extract to a scratch sysroot, never install globally."""
import sys,hashlib,concurrent.futures,subprocess,re,json
from pathlib import Path
folder=Path(__file__).resolve().parents[1]/'build'/'dist'/'debs'
folder.mkdir(exist_ok=True,parents=True)
manifest=folder/'packages.json'
if sys.argv[1]=='index':
    sources=Path('/var/lib/apt/lists')
    pkgs=set('libgl-dev libglx-dev libegl-dev libopengl-dev libopengl0 libx11-dev x11proto-dev libxau-dev libxdmcp-dev libxcb1-dev libglvnd-core-dev libgles-dev libglvnd-dev libxkbcommon-dev libxcb-cursor0 libxcb-icccm4 libxcb-keysyms1 libxcb-image0 libxcb-util1 libxcb-render-util0 libxcb-shape0 libxcb-xkb1 libxkbcommon-x11-0 libxcb-xinerama0 libxcb-xinput0 libxcb-xfixes0 libxrender1 libvulkan-dev libwayland-dev libwayland-bin libice6 libsm6 pkgconf-bin libpkgconf3 libxext-dev libxkbcommon0 libegl1 libgl1 libglx0 libgles2 libgles1 libopengl-dev libvulkan1 libx11-xcb1 libxkbcommon-x11-dev libxext6 libpulse0 libasound2t64 libdbus-1-dev libb2-1 libdouble-conversion3 libproxy1v5 libmd4c0 libva-drm2 libva2 libsndfile1 libflac12t64 libmp3lame0 libvorbisenc2 libogg0 libvorbis0a libopus0 libmpg123-0t64 libasyncns0 libwrap0 libxcb-render0 libxcb-shm0 libxcb1 libxshmfence1 libva-x11-2 libvdpau1 libxv1 libxcb-shm0 libxfixes3 libdrm2 libxau6 libxdmcp6 libxtst6 libxi6 libxinerama1 libxcursor1 libxrandr2'.split())
    meta={}
    sig=next(sources.glob('*_noble_InRelease'))
    subprocess.run(['gpgv','--keyring=/usr/share/keyrings/ubuntu-archive-keyring.gpg',str(sig)],check=True)
    for comp in ('main','universe'):
        raw=next(sources.glob(f'*_noble_{comp}_binary-amd64_Packages')).read_bytes()
        assert re.search(r' '+hashlib.sha256(raw).hexdigest()+r'\s+\d+ '+comp+r'/binary-amd64/Packages\s',sig.read_text())
        for block in raw.decode().split('\n\n'):
            pkg=block.split('\n',1)[0].split(': ')[-1]
            if pkg in pkgs:
                d=dict(line.split(': ',1) for line in block.splitlines() if ': ' in line)
                meta[pkg]=[d["Filename"],d["SHA256"]]
    print('Indexed',len(meta),'not listed',pkgs-meta.keys())
    manifest.write_text(json.dumps(meta))
elif sys.argv[1]=='fetch':
    import requests
    def fetch(item):
        pkg,(path,h)=item
        file=folder/(pkg+'.deb')
        if file.exists() and hashlib.sha256(file.read_bytes()).hexdigest()==h: return
        for mirror in ('mirrors.aliyun.com','archive.ubuntu.com','mirrors.tuna.tsinghua.edu.cn'):
            try:
                r=requests.get(f'https://{mirror}/ubuntu/{path}',timeout=15)
                if hashlib.sha256(r.content).hexdigest()==h:
                    file.write_bytes(r.content);return
            except requests.RequestException: pass
        print('Unavailable',pkg,flush=True)
    with concurrent.futures.ThreadPoolExecutor(10) as t:list(t.map(fetch,json.loads(manifest.read_text()).items()))
elif sys.argv[1]=='extract':
    sysroot=Path('/var/tmp/padesk-build-017/sysroot')
    sysroot.mkdir(exist_ok=True)
    for pkg,(_,sha) in json.loads(manifest.read_text()).items():
        file=folder/(pkg+'.deb')
        if file.exists() and hashlib.sha256(file.read_bytes()).hexdigest()==sha:
            subprocess.run(['dpkg-deb','-x',file,sysroot],check=True)
    print('Extracted',len(list(folder.glob('*.deb'))))
