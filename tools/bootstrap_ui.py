"""Fetch pinned LVGL + SDL2 into .tools; licenses remain with each package."""
import hashlib,pathlib,subprocess,tarfile,urllib.request
ROOT=pathlib.Path(__file__).resolve().parents[1]
LVGL_COMMIT='74d0a816a440eea53e030c4f1af842a94f7ce3d3'
SDL_SHA='0590db0a47b564aab92499ed03eaa75db9aee17c371080caa3b05df9d49d9ff9'
def main():
    path=ROOT/'.tools'; path.mkdir(exist_ok=True)
    lv=path/'lvgl'
    if not lv.exists():
        subprocess.run(['git','clone','--depth','1','--branch','v8.3.11','https://github.com/lvgl/lvgl.git',str(lv)],check=True)
    actual=subprocess.check_output(['git','-C',str(lv),'rev-parse','HEAD'],text=True).strip()
    if actual!=LVGL_COMMIT: raise SystemExit('Unexpected LVGL commit')
    archive=path/'sdl.tar.gz'
    if not archive.exists(): urllib.request.urlretrieve('https://github.com/libsdl-org/SDL/releases/download/release-2.30.11/SDL2-devel-2.30.11-mingw.tar.gz',archive)
    if hashlib.sha256(archive.read_bytes()).hexdigest()!=SDL_SHA: raise SystemExit('SDL checksum mismatch')
    with tarfile.open(archive) as package: package.extractall(path,filter='data')
    print('LVGL 8.3.11 and SDL 2.30.11 ready; licenses: .tools/lvgl/LICENCE.txt and .tools/SDL2-2.30.11/LICENSE.txt')
if __name__=='__main__': main()
