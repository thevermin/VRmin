#!/usr/bin/env python3
"""Preflight by default. --build creates a Quest + Host package and a local tag only."""
from pathlib import Path
import argparse, hashlib, json, os, plistlib, re, shutil, subprocess, tempfile, zipfile

ROOT = Path(__file__).resolve().parents[1]
CERT = 'cba8dc63e511a3daf6644b203593ac76fb4697350bbf8f7191b83c3990190976'


def require(ok, message):
    if not ok:
        raise SystemExit(message)


def git(*args):
    return subprocess.check_output(['git', *args], cwd=ROOT, text=True).strip()


def clean():
    require(not git('status','--porcelain','--untracked-files=all','--ignore-submodules=none'),
            'Hay cambios sin guardar en un commit. Revisá git status.')
    return git('rev-parse','HEAD')


def versions(src):
    gradle = (src/'quest-app/app/build.gradle').read_text()
    code, = re.findall(r'(?m)^\s*versionCode\s+(\d+)\s*$', gradle)
    name, = re.findall(r"""(?m)^\s*versionName\s+['"]([\d.]+)['"]\s*$""", gradle)
    info = plistlib.loads((src/'mac/app/Info.plist').read_bytes())
    return name, code, info['CFBundleShortVersionString'], info['CFBundleVersion']


def verify(apk, archive, expected, sdk):
    name, code, host, build = expected
    meta = subprocess.check_output([sdk/'aapt','dump','badging',apk], text=True).splitlines()[0]
    require(f"package: name='com.vrmin.app' versionCode='{code}' versionName='{name}'" in meta,
            'El paquete o la versión del APK no coincide con el commit.')
    cert = subprocess.check_output([sdk/'apksigner','verify','--print-certs',apk], text=True)
    require(re.findall(r'Signer #\d+ certificate SHA-256 digest: (\w+)', cert)==[CERT],
            'El certificado del APK cambió desde la beta anterior.')
    with zipfile.ZipFile(archive) as z:
        info = plistlib.loads(z.read('VRmin Host.app/Contents/Info.plist'))
        require((info['CFBundleShortVersionString'],info['CFBundleVersion'])==(host,build),
                'La versión de Host no coincide con el commit.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('tag')
    parser.add_argument('--build', type=Path, metavar='NEW_DIRECTORY')
    args = parser.parse_args()
    commit = clean()
    require(re.fullmatch(r'v\d+\.\d+',args.tag), 'Etiqueta inválida.')
    require(git('ls-files','--','tools/release.py'), 'Guardá el script en el commit.')
    require(re.fullmatch(r'(?:https://github.com/|git@github.com:)thevermin/VRmin(?:\.git)?',
                         git('remote','get-url','origin')), 'Usá el repositorio público thevermin/VRmin.')
    require(not git('tag','--list',args.tag), 'Ya existe la etiqueta local.')
    refs = git('ls-remote','origin','refs/heads/vrmin-os','refs/tags/'+args.tag).splitlines()
    require(not any(x.endswith('refs/tags/'+args.tag) for x in refs), 'Ya existe la etiqueta remota.')
    require(commit+'\trefs/heads/vrmin-os' in refs, 'HEAD debe coincidir con vrmin-os en GitHub.')
    require(git('var','GIT_COMMITTER_IDENT').startswith('thevermin <341828814+thevermin@users.noreply.github.com> '),
            'Revisá la identidad de Git para la etiqueta.')
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp)/'src'
        subprocess.run(['git','clone','--quiet','--no-checkout','--no-local',ROOT,src],check=True)
        subprocess.run(['git','checkout','--quiet','--detach',commit],cwd=src,check=True)
        expected = versions(src)
        name, code, host, build = expected
        require('v'+host==args.tag and int(code)>166 and int(build)>64 and name!='1.66',
                'Actualizá las versiones y números de compilación de Quest y Host.')
        print(commit,args.tag,'Quest',name,code,'Host',host,build)
        if not args.build:
            return
        out = args.build.resolve()
        require(ROOT not in out.parents and not out.exists(), 'Elegí una carpeta nueva fuera del repositorio.')
        sdk = Path(os.environ.get('ANDROID_HOME',Path.home()/'Library/Android/sdk'))/'build-tools/34.0.0'
        require((sdk/'apksigner').is_file() and (sdk/'aapt').is_file(), 'Faltan Android Build Tools 34.')
        require(os.environ.get('VRMIN_ADHOC')!='1', 'La firma de prueba de Host está activa.')
        subprocess.run(['gradle','--no-daemon','-PvrminLab=false',':app:assembleRelease'],
                       cwd=src/'quest-app',check=True)
        subprocess.run(['bash','mac/crear_app.sh','--paquete'],cwd=src,check=True)
        apk = src/f'quest-app/app/build/outputs/apk/release/VRmin-{name}.apk'
        archive = src/f'mac/VRmin Host {host}.zip'
        verify(apk,archive,expected,sdk)
        subprocess.run(['git','diff','--exit-code','--quiet',commit,'--'],cwd=src,check=True)
        require(clean()==commit, 'El repositorio cambió durante la compilación.')
        out.mkdir()
        hashes = {}
        for source in (apk,archive):
            dest = out/source.name.replace(' ','.')
            shutil.copyfile(source,dest)
            hashes[dest.name] = hashlib.sha256(dest.read_bytes()).hexdigest()
        manifest = dict(commit=commit,tag=args.tag,quest=name,versionCode=int(code),
                        host=host,hostBuild=build,sha256=hashes)
        data = json.dumps(manifest,indent=2)
        (out/'release.json').write_text(data+'\n')
        (out/'SHA256SUMS').write_text(''.join(f'{v}  {k}\n' for k,v in hashes.items()))
        git('tag','-a',args.tag,commit,'-m',data)
        require(git('rev-parse',args.tag+'^{commit}')==commit, 'Revisá la etiqueta antes de publicar.')
        print('Etiqueta local creada. No se publicó nada.')


if __name__=='__main__':
    main()

