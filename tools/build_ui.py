"""Build actual LVGL/SDL simulator (not a browser mockup)."""
import concurrent.futures,hashlib,os,pathlib,shutil,subprocess,sys
sys.path.insert(0,str(pathlib.Path(__file__).resolve().parent))
from run import ROOT,compiler

def main():
    lv=ROOT/'.tools/lvgl'; sdl=ROOT/'.tools/SDL2-2.30.11/x86_64-w64-mingw32'
    if not lv.exists():raise SystemExit('Run python tools/bootstrap_ui.py first')
    output=ROOT/'build/ui';output.mkdir(parents=True,exist_ok=True)
    env=os.environ.copy();env['ZIG_GLOBAL_CACHE_DIR']=str(ROOT/'.tools/zig-cache');env['ZIG_LOCAL_CACHE_DIR']=str(ROOT/'.tools/zig-local-cache')
    cpp=compiler();cc=cpp[:-1]+['cc'] if cpp[-1]=='c++' else ['clang' if 'clang' in cpp[0] else 'gcc']
    includes=['-I',str(ROOT/'include'),'-I',str(ROOT/'ui'),'-I',str(lv),'-I',str(sdl/'include/SDL2'),'-DLV_CONF_INCLUDE_SIMPLE','-DLV_LVGL_H_INCLUDE_SIMPLE','-DMYLO_SDL_AUDIO']
    sources=list((lv/'src').rglob('*.c'))+[ROOT/'ui/mylo_font.c']
    def one(source):
        obj=output/(hashlib.sha1((str(source)+(ROOT/'ui/lv_conf.h').read_text()).encode()).hexdigest()+'.o')
        if '--rebuild' in sys.argv or not obj.exists() or obj.stat().st_mtime<source.stat().st_mtime:
            subprocess.run(cc+['-std=c99','-O1']+includes+['-c',str(source),'-o',str(obj)],env=env,check=True,stdout=subprocess.DEVNULL)
        return str(obj)
    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:objects=list(pool.map(one,sources))
    sources=['ui/device_ui.cpp','simulator/main.cpp','simulator/host_backend.cpp','src/settings.cpp','src/capture.cpp','src/filters.cpp','src/photo_store.cpp','src/images.cpp','src/gallery.cpp','src/transfer.cpp','src/power.cpp','src/battery_monitor.cpp','simulator/http_server.cpp']
    if '--ui-only' in sys.argv:
        sources=['ui/device_ui.cpp','simulator/main.cpp','src/settings.cpp','src/filters.cpp','src/power.cpp','src/battery_monitor.cpp']; includes+=['-DMYLO_UI_TEST_ONLY']
    executable=ROOT/('build/mylo_ui_tests.exe' if '--ui-only' in sys.argv else 'build/mylo_simulator.exe')
    subprocess.run(cpp+['-std=c++17','-Wall','-Wextra','-Werror','-O1']+includes+['-I',str(ROOT/'third_party/stb')]+[str(ROOT/p) for p in sources]+objects+['-L',str(sdl/'lib'),str(sdl/'lib/libSDL2.dll.a'),'-lws2_32','-o',str(executable)],env=env,check=True)
    shutil.copy2(sdl/'bin/SDL2.dll',executable.parent/'SDL2.dll')
    shutil.copy2(ROOT/'.tools/lvgl/LICENCE.txt',executable.parent/'LVGL-LICENSE.txt')
    shutil.copy2(ROOT/'.tools/SDL2-2.30.11/LICENSE.txt',executable.parent/'SDL2-LICENSE.txt')
    shutil.copy2(ROOT/'assets/fonts/LICENSE.txt',executable.parent/'3270font-LICENSE.txt')
    shutil.copy2(ROOT/'assets/fonts/COPYRIGHT.txt',executable.parent/'3270font-COPYRIGHT.txt')
    subprocess.run([str(executable),'--self-test'],cwd=ROOT,check=True)
    print(executable)
if __name__=='__main__':main()
