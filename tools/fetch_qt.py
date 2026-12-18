"""Download exact Qt SDK packages verified against the official Qt repository."""
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
from xml.etree import ElementTree as ET
import subprocess, requests, hashlib, sys, re
root = Path(__file__).resolve().parents[1]
download = root/'build'/'qt'
download.mkdir(exist_ok=True, parents=True)
hosts = ['https://download.qt.io','https://mirrors.tuna.tsinghua.edu.cn/qt','https://mirrors.aliyun.com/qt']
def get(url,timeout=20):
    r=requests.get(url,timeout=timeout)
    r.raise_for_status()
    return r.content
def find_pkgs(target):
    plat, folder = ('windows_x86','qt6_6121_msvc2022_64') if target=='win' else ('linux_x64','qt6_6121')
    folder = f'/online/qtsdkrepository/{plat}/desktop/qt6_6121/{folder}/'
    meta=ET.fromstring(get(hosts[0]+folder+'Updates.xml'))
    for pkg in meta.findall('PackageUpdate'):
        name=pkg.findtext('Name')
        if 'debug' in name or 'mingw' in name:continue
        for arc in (pkg.findtext('DownloadableArchives') or '').split(', '):
            key=arc.split('-')[0]
            if arc.startswith("qtwayland-compositor-"):continue
            if key in ('icu','qtbase','qtsvg','qtdeclarative','qttools','qttranslations','qtshadertools','qtmultimedia','qtimageformats','qtwayland','qt5compat','qtwebsockets'):
                yield target,key,folder+name+'/'+pkg.findtext('Version')+arc
def fetch(job):
    target,key,path=job
    dst=download/f'{target}-{key}.7z'
    for attempt in range(3):
        try:
            digest=get(hosts[0]+path+'.sha1').decode().strip().split()[0]
            if not re.fullmatch('[0-9a-f]{40}',digest): raise ValueError(digest[:55])
            break
        except Exception as exc:print(key,'CHECKSUM',str(exc)[:140],flush=True)
    else: return False
    if dst.exists() and hashlib.sha1(dst.read_bytes()).hexdigest()==digest:
        print(target,key,'verified',flush=True);return True
    for host in (hosts[2],hosts[0],hosts[1]):
        try:
            print('FETCH',target,key,host,flush=True)
            data=get(host+path,90)
            if hashlib.sha1(data).hexdigest()!=digest:raise ValueError('hash mismatch')
            dst.write_bytes(data)
            print('OK',target,key,len(data),hashlib.sha256(data).hexdigest(),flush=True)
            return True
        except Exception as exc:print(target,key,str(exc)[:150],flush=True)
    return False
if __name__=="__main__":
    jobs=[j for target in sys.argv[1:] for j in find_pkgs(target)]
    with ThreadPoolExecutor(10) as pool:
        results=list(pool.map(fetch,jobs))
    for (target,key,path),ok in zip(jobs,results):
        if target=='win' and ok:
            subprocess.run(['7z','x','-y','-o'+str(root/'vendor'/'Qt'),str(download/f'{target}-{key}.7z')],stdout=subprocess.DEVNULL,check=True)
        elif not ok:print('FAILED',target,key)
    print('Done',len(jobs),sum(results))
    if not jobs or not all(results):sys.exit(1)
    