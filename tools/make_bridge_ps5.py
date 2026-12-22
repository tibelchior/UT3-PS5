#!/usr/bin/env python3
"""Writes the console's DXVK bridge source from the repo's android/dxvk/bridge.cpp: the Android window type becomes an SDL
window (ps5/dxvk/ps5_native_window.h), Turnip and the dlopen of libdxvk_d3d9.so go (DXVK is linked in statically), and
Direct3DCreate9 is called directly. Everything else (the typed D3D9 boundary) is the repo's. Usage: make_bridge_ps5.py OUT.cpp"""
import re, sys
src = open("/src/android/dxvk/bridge.cpp", encoding="utf-8").read()
def sub(pattern, repl, flags=re.S):
    global src
    new, n = re.subn(pattern, lambda m: repl, src, count=1, flags=flags)
    if n != 1: sys.exit("bridge transform: no match for " + pattern[:60])
    src = new
sub(r'#include <android/native_window\.h>\n', '#include "ps5_native_window.h"\n')
sub(r'#include "turnip\.inc"\n', '')
sub(r'extern "C" uint32_t ut3_dxvk_native_create9\(uint32_t sdk\) \{.*?\n\}\n(?=extern "C" uint32_t ut3_dxvk_native_call)',
'''extern "C" uint32_t ut3_dxvk_native_create9(uint32_t sdk) {
  try {
    WorkerAffinityScope workers;
    setenv("DXVK_WSI_DRIVER","SDL3",1);setenv("DXVK_FORCE_WINDOWED","1",1);
    display_width=render_dimension("UT3_RENDER_WIDTH",1920);display_height=render_dimension("UT3_RENDER_HEIGHT",1080);
    if(const char *limit=getenv("UT3_FPS_LIMIT"))setenv("DXVK_FRAME_RATE",limit,1);
    ut3_ps5_sdl_window();   // starts SDL first and logs its errors
    ut3_dxvk_host_log("DXVK (static, console): creating Direct3D 9");
    return wrap(Direct3DCreate9(sdk));
  }catch(const std::exception &e){ut3_dxvk_host_log(e.what());return 0;}
}
''')
# DXVK's own exception type is not a std::exception: log its message instead of terminating.
sub(r'#include "ps5_native_window\.h"\n', '#include "ps5_native_window.h"\n#include "util/util_error.h"\n')
sub(r'(\}catch\(const std::exception &e\)\{ut3_dxvk_host_log\(e\.what\(\)\);return 0;\}\n\})',
    '}catch(const dxvk::DxvkError &e){ut3_dxvk_host_log(("DXVK error: "+e.message()).c_str());return 0;}\ncatch(const std::exception &e){ut3_dxvk_host_log(e.what());return 0;}\ncatch(...){ut3_dxvk_host_log("DXVK: unknown exception");return 0;}\n}')
sub(r'  catch\(const std::exception &e\)\{ut3_dxvk_host_log\(e\.what\(\)\);return D3DERR_INVALIDCALL;\}',
    '  catch(const dxvk::DxvkError &e){ut3_dxvk_host_log(("DXVK error: "+e.message()).c_str());return D3DERR_INVALIDCALL;}\n  catch(const std::exception &e){ut3_dxvk_host_log(e.what());return D3DERR_INVALIDCALL;}\n  catch(...){ut3_dxvk_host_log("DXVK: unknown exception");return D3DERR_INVALIDCALL;}',1)
sub(r'void \*ut3_dxvk_native_window\(\);\n', 'void *ut3_dxvk_native_window();\nvoid *ut3_ps5_sdl_window();\nextern "C" void ut3_cache_device(void *);\n')
# No DXVK presenter callback in the static build: count a frame when Present succeeds.
sub(r'  if\(SUCCEEDED\(hr\)\) \{\n    void_android_window_ack\(serial\);\n  \}',
    '  if(SUCCEEDED(hr)) {\n    void_android_window_ack(serial);\n    static uint64_t ps5_frame_id=0;presented(nullptr,++ps5_frame_id,0);\n  }')
src = src.replace('  WindowLease next;if(!next.value)return D3DERR_DEVICELOST;\n  D3DPRESENT_PARAMETERS pp=native_parameters(c.a[4],next.value);',
  '  ut3_dxvk_host_log("CreateDevice: begin");\n  WindowLease next;if(!next.value){ut3_dxvk_host_log("CreateDevice: no window");return D3DERR_DEVICELOST;}\n  D3DPRESENT_PARAMETERS pp=native_parameters(c.a[4],next.value);',1)
src = src.replace('  if(SUCCEEDED(hr)){save_parameters(device,c.a[4],pp);',
  '  {char b[96];snprintf(b,sizeof b,"CreateDevice: hr=%08x %ux%u fmt=%u",(unsigned)hr,pp.BackBufferWidth,pp.BackBufferHeight,(unsigned)pp.BackBufferFormat);ut3_dxvk_host_log(b);}\n  if(SUCCEEDED(hr)){save_parameters(device,c.a[4],pp);ut3_cache_device(device);',1)
src = src.replace('extern "C" uint32_t ut3_dxvk_native_call(unsigned kind,void *native,unsigned slot,const uint32_t *args) {',
 'static uint32_t ut3_dxvk_native_call_impl(unsigned kind,void *native,unsigned slot,const uint32_t *args);\n'
 'extern "C" uint32_t ut3_dxvk_native_call(unsigned kind,void *native,unsigned slot,const uint32_t *args) {\n'
 '  uint32_t r=ut3_dxvk_native_call_impl(kind,native,slot,args);\n'
 '  static std::atomic<int> traced{0};\n'
 '  if((r&0x80000000u)&&traced.load()<60){traced++;char b[96];snprintf(b,sizeof b,"call kind=%u slot=%u -> %08x",kind,slot,r);ut3_dxvk_host_log(b);}\n'
 '  else if(traced.load()<60&&kind<=1){static std::atomic<int> first{0};if(first++<40){char b[96];snprintf(b,sizeof b,"call kind=%u slot=%u ok %08x",kind,slot,r);ut3_dxvk_host_log(b);}}\n'
 '  return r;\n}\n'
 'static uint32_t ut3_dxvk_native_call_impl(unsigned kind,void *native,unsigned slot,const uint32_t *args) {',1)
open(sys.argv[1], "w", encoding="utf-8").write(src)
