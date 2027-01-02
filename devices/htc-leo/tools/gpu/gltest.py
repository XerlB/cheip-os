#!/usr/bin/python3
# GPU smoke test on the HD2 (freedreno a2xx): surfaceless EGL, GLES2, one FBO, a shader,
# glReadPixels, timing. Read-only for the system; needs /dev/dri/renderD128.
import ctypes as C, sys, time, os
W,H=int(sys.argv[1]) if len(sys.argv)>1 else 480, int(sys.argv[2]) if len(sys.argv)>2 else 800
N=int(sys.argv[3]) if len(sys.argv)>3 else 20
egl=C.CDLL("libEGL.so.1"); gl=C.CDLL("libGLESv2.so.2")
egl.eglGetProcAddress.restype=C.c_void_p
egl.eglGetProcAddress.argtypes=[C.c_char_p]
def proc(name,res,args):
    p=egl.eglGetProcAddress(name.encode()); assert p,name
    return C.CFUNCTYPE(res,*args)(p)
getPlat=proc("eglGetPlatformDisplayEXT",C.c_void_p,[C.c_uint,C.c_void_p,C.c_void_p])
dpy=getPlat(0x31DD,None,None)   # EGL_PLATFORM_SURFACELESS_MESA
assert dpy,"no display"
egl.eglInitialize.argtypes=[C.c_void_p,C.POINTER(C.c_int),C.POINTER(C.c_int)]
maj,mino=C.c_int(),C.c_int()
assert egl.eglInitialize(C.c_void_p(dpy),C.byref(maj),C.byref(mino)),"eglInitialize failed"
egl.eglQueryString.restype=C.c_char_p; egl.eglQueryString.argtypes=[C.c_void_p,C.c_int]
print("EGL",maj.value,mino.value,egl.eglQueryString(C.c_void_p(dpy),0x3053).decode())  # vendor
egl.eglBindAPI(0x30A0)
cfgattr=(C.c_int*9)(0x3033,0x1,0x3040,0x4,0x3024,8,0x3038,0x3038,0)  # SURFACE_TYPE=PBUFFER(1), RENDERABLE=ES2(4), RED=8
cfgattr=(C.c_int*7)(0x3033,0x1,0x3040,0x4,0x3038,0x3038,0)
cfg=C.c_void_p(); n=C.c_int()
egl.eglChooseConfig.argtypes=[C.c_void_p,C.POINTER(C.c_int),C.POINTER(C.c_void_p),C.c_int,C.POINTER(C.c_int)]
assert egl.eglChooseConfig(C.c_void_p(dpy),cfgattr,C.byref(cfg),1,C.byref(n)) and n.value,"no config"
egl.eglCreateContext.restype=C.c_void_p; egl.eglCreateContext.argtypes=[C.c_void_p,C.c_void_p,C.c_void_p,C.POINTER(C.c_int)]
ctx=egl.eglCreateContext(C.c_void_p(dpy),cfg,None,(C.c_int*3)(0x3098,2,0x3038))
assert ctx,"no context"
pb=(C.c_int*5)(0x3057,16,0x3056,16,0x3038)
egl.eglCreatePbufferSurface.restype=C.c_void_p; egl.eglCreatePbufferSurface.argtypes=[C.c_void_p,C.c_void_p,C.POINTER(C.c_int)]
surf=egl.eglCreatePbufferSurface(C.c_void_p(dpy),cfg,pb)
egl.eglMakeCurrent.argtypes=[C.c_void_p,C.c_void_p,C.c_void_p,C.c_void_p]
assert egl.eglMakeCurrent(C.c_void_p(dpy),C.c_void_p(surf),C.c_void_p(surf),C.c_void_p(ctx)),"makecurrent failed"
gl.glGetString.restype=C.c_char_p
for k,nm in ((0x1F00,"vendor"),(0x1F01,"renderer"),(0x1F02,"version")): print(nm,gl.glGetString(k).decode())
def sh(kind,src):
    s=gl.glCreateShader(kind); b=C.c_char_p(src.encode()); gl.glShaderSource(s,1,C.byref(b),None); gl.glCompileShader(s)
    ok=C.c_int(); gl.glGetShaderiv(s,0x8B81,C.byref(ok))
    if not ok.value:
        buf=C.create_string_buffer(2048); gl.glGetShaderInfoLog(s,2048,None,buf); print("shader error:",buf.value.decode()); sys.exit(2)
    return s
vs=sh(0x8B31,"attribute vec2 p; varying vec2 uv; void main(){uv=p*0.5+0.5; gl_Position=vec4(p,0.0,1.0);}")
fs=sh(0x8B30,"precision mediump float; varying vec2 uv; void main(){gl_FragColor=vec4(uv.x,uv.y,0.25,1.0);}")
pr=gl.glCreateProgram(); gl.glAttachShader(pr,vs); gl.glAttachShader(pr,fs)
gl.glBindAttribLocation(pr,0,b"p"); gl.glLinkProgram(pr)
ok=C.c_int(); gl.glGetProgramiv(pr,0x8B82,C.byref(ok)); assert ok.value,"link failed"
gl.glUseProgram(pr)
tex=C.c_uint(); gl.glGenTextures(1,C.byref(tex)); gl.glBindTexture(0xDE1,tex)
gl.glTexImage2D(0xDE1,0,0x1908,W,H,0,0x1908,0x1401,None)
gl.glTexParameteri(0xDE1,0x2801,0x2600); gl.glTexParameteri(0xDE1,0x2800,0x2600)
fbo=C.c_uint(); gl.glGenFramebuffers(1,C.byref(fbo)); gl.glBindFramebuffer(0x8D40,fbo)
gl.glFramebufferTexture2D(0x8D40,0x8CE0,0xDE1,tex,0)
st=gl.glCheckFramebufferStatus(0x8D40); print("fbo status",hex(st)); assert st==0x8CD5
verts=(C.c_float*8)(-1,-1, 1,-1, -1,1, 1,1)
gl.glEnableVertexAttribArray(0); gl.glVertexAttribPointer(0,2,0x1406,0,0,verts)
gl.glViewport(0,0,W,H)
buf=(C.c_ubyte*(W*H*4))()
def frame():
    gl.glClearColor(0,0,0,1); gl.glClear(0x4000)
    gl.glDrawArrays(5,0,4)
t0=time.time(); frame(); gl.glFinish(); print("first frame %.1f ms"%((time.time()-t0)*1000))
gl.glReadPixels(0,0,W,H,0x1908,0x1401,buf)
def px(x,y): o=(y*W+x)*4; return tuple(buf[o:o+4])
print("pixel bottom-left",px(0,0),"center",px(W//2,H//2),"top-right",px(W-1,H-1))
ok = px(W-1,H-1)[0]>240 and px(W-1,H-1)[1]>240 and 50<px(W//2,H//2)[0]<200
print("PIXELS", "OK" if ok else "WRONG")
t0=time.time()
for i in range(N): frame()
gl.glFinish(); dt=time.time()-t0
print("draw %dx%d: %d frames in %.1f ms = %.1f ms/frame (GPU only, no readback)"%(W,H,N,dt*1000,dt*1000/N))
t0=time.time()
for i in range(5):
    frame(); gl.glReadPixels(0,0,W,H,0x1908,0x1401,buf)
dt=time.time()-t0
print("draw + glReadPixels: %.1f ms/frame"%(dt*1000/5))
print("DONE")
