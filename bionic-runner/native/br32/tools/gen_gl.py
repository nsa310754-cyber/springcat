#!/usr/bin/env python3
# br32: NDK の GLES・EGL の見出し (header) から、橋渡しの型の表 (rt_gl_tab.c) を作る。
import re, sys
inc = sys.argv[1]
out = sys.argv[2]
files = ['GLES2/gl2.h', 'GLES3/gl3.h', 'GLES3/gl31.h', 'GLES3/gl32.h', 'GLES/gl.h', 'EGL/egl.h', 'GLES2/gl2ext.h', 'EGL/eglext.h', 'GLES/glext.h']
H = {'GLsync', 'EGLDisplay', 'EGLSurface', 'EGLContext', 'EGLConfig', 'EGLClientBuffer', 'EGLImage', 'EGLImageKHR',
     'EGLSync', 'EGLSyncKHR', 'EGLNativeDisplayType', 'EGLNativeWindowType', 'EGLNativePixmapType', 'EGLStreamKHR',
     'GLeglImageOES', 'EGLDeviceEXT', 'EGLOutputLayerEXT', 'EGLOutputPortEXT', 'GLeglClientBufferEXT'}
F = {'GLfloat', 'GLclampf'}
L = {'GLint64', 'GLuint64', 'EGLTime', 'EGLTimeKHR', 'EGLuint64KHR', 'EGLnsecsANDROID', 'GLint64EXT', 'GLuint64EXT', 'EGLuint64NV'}
SKIP = {'eglGetProcAddress', 'glDebugMessageCallback', 'glDebugMessageCallbackKHR', 'eglSetBlobCacheFuncsANDROID',
        'eglDebugMessageControlKHR', 'glMapBufferRange', 'glMapBufferRangeEXT', 'glMapBufferOES', 'glUnmapBuffer',
        'glUnmapBufferOES', 'glGetBufferPointerv', 'glGetBufferPointervOES', 'glGetPointerv', 'glGetPointervKHR',
        'eglCreatePlatformWindowSurface', 'eglCreatePlatformPixmapSurface', 'eglCreateSync', 'eglGetPlatformDisplay',
        'eglCreateImage', 'eglGetSyncAttrib'}
def ty(t, ret):
    t = t.replace('const', ' ').strip()
    if '*' in t:
        base = t.replace('*', ' ').split()[0]
        if ret and base in ('GLubyte', 'char', 'GLchar'):
            return 'S'
        return 'p'
    base = t.split()[0] if t.split() else 'void'
    if base == 'void':
        return 'v'
    if base in H:
        return 'h'
    if base in F:
        return 'f'
    if base in L:
        return 'l'
    if base in ('GLsizeiptr', 'GLintptr', 'GLsizeiptrARB', 'GLintptrARB', 'EGLAttrib', 'EGLAttribKHR'):
        return 'i'
    if base.startswith('GLDEBUGPROC') or base.startswith('EGLDEBUGPROC') or base.endswith('PROC'):
        return None
    return 'u'
seen = {}
for f in files:
    s = open(inc + '/' + f).read()
    s = re.sub(r'/\*.*?\*/', '', s, flags=re.S)
    for m in re.finditer(r'(?:GL_APICALL|GL_API|EGLAPI)\s+([\w\s\*]+?)\s*(?:GL_APIENTRY|EGLAPIENTRY)\s+(\w+)\s*\(([^)]*)\)\s*;', s):
        ret, name, args = m.group(1), m.group(2), m.group(3)
        if name in seen or name in SKIP:
            continue
        sig = ty(ret, True)
        if sig is None:
            continue
        ok = True
        a = args.strip()
        if a and a != 'void':
            for p in a.split(','):
                p = p.strip()
                p = re.sub(r'\[\s*\w*\s*\]', '*', p)
                m2 = re.match(r'(.*?)(\w+)\s*$', p)
                t = m2.group(1) if m2 and m2.group(1).strip() else p
                c = ty(t, False)
                if c is None or c == 'v':
                    ok = False
                    break
                sig += c
        if ok:
            seen[name] = sig
with open(out, 'w') as o:
    o.write('/* br32: GLES・EGL の橋渡しの型 (tools/gen_gl.py が NDK の見出しから作ったもの。手で直さない) */\n')
    o.write('#include "rt.h"\n\nconst tdef_t g_gl_defs[] = {\n')
    for n in sorted(seen):
        o.write('    {"%s", "%s", 0, 0},\n' % (n, seen[n]))
    o.write('};\nconst int g_gl_ndefs = sizeof g_gl_defs / sizeof g_gl_defs[0];\n')
print(len(seen))
