#!/usr/bin/env python3
"""genogl.py - envelopes WINAPI das funcoes gl* da opengl32.dll sobre o TinyGL.

  genogl.py MINGW_GL_H TINYGL_GL_H SODOS_GL_H NM_DEFINIDOS SAIDA.c

Para cada funcao do gl.h do Windows (OpenGL 1.1, as 336 gl* da opengl32):
- se o TinyGL (ou o glcompat.c) tem a funcao com o mesmo numero de
  argumentos, o envelope chama a do TinyGL convertendo cada argumento para o
  tipo dele (float/double/int/ponteiro: os protocolos de chamada mudam);
- senao vira um stub com o protocolo certo (no i386 o stdcall limpa a pilha
  pelo numero de bytes dos argumentos: um stub errado derruba o programa) que
  avisa uma vez no log e devolve 0.
Os nomes da lista MANUAIS ficam fora: estao escritos no ogl.c.
"""
import re
import sys

MANUAIS = {"glGetString", "glGetIntegerv", "glGetFloatv", "glGetDoublev", "glGetBooleanv",
           "glGetError", "glIsEnabled", "glFinish", "glFlush", "glTexImage2D", "glTexImage1D",
           "glTexSubImage2D", "glCopyTexImage2D", "glCopyTexSubImage2D", "glReadPixels",
           "glDrawPixels", "glDeleteTextures", "glGenTextures", "glBindTexture", "glIsTexture",
           "glViewport", "glGetTexLevelParameteriv", "glPixelStorei", "glPixelStoref",
           "glTexParameteri", "glTexParameterf", "glTexParameteriv", "glTexParameterfv",
           "glTexEnvi", "glTexEnvf", "glTexEnviv", "glTexEnvfv", "glHint", "glEnable", "glDisable",
           "glBlendFunc", "glDepthFunc", "glAlphaFunc", "glDepthMask", "glColorMask", "glFogf",
           "glFogi", "glFogfv", "glFogiv", "glScissor", "glClear", "glClearColor", "glPolygonMode",
           "glDepthRange", "glLineWidth", "glPointSize", "glDrawElements", "glDrawArrays",
           "glVertexPointer", "glColorPointer", "glNormalPointer", "glTexCoordPointer",
           "glEnableClientState", "glDisableClientState", "glArrayElement",
           "glInterleavedArrays", "glPushAttrib", "glPopAttrib", "glPushClientAttrib",
           "glPopClientAttrib", "glClipPlane", "glStencilFunc", "glStencilOp", "glStencilMask",
           "glClearStencil", "glLightModelf", "glLightModeli", "glReadBuffer", "glDrawBuffer"}

# tipo do GL -> tipo base em C (o que importa e o protocolo de chamada)
BASE = {
    "GLenum": "unsigned int", "GLboolean": "unsigned char", "GLbitfield": "unsigned int",
    "GLbyte": "signed char", "GLshort": "short", "GLint": "int", "GLsizei": "int",
    "GLubyte": "unsigned char", "GLushort": "unsigned short", "GLuint": "unsigned int",
    "GLfloat": "float", "GLclampf": "float", "GLdouble": "double", "GLclampd": "double",
    "GLvoid": "void", "void": "void", "int": "int", "unsigned": "unsigned int",
    "float": "float", "double": "double", "char": "char", "GLchar": "char",
}
# o TinyGL tem GLenum/GLsizei como GLint e outros tipos proprios
BASE_TGL = dict(BASE)
BASE_TGL.update({"GLenum": "int", "GLsizei": "int", "GLTEXTSIZE": "int"})


def norm_type(t, base):
    t = t.replace("const", " ").strip()
    stars = t.count("*")
    t = t.replace("*", " ").strip()
    words = [w for w in t.split() if w not in ("struct", "WINGDIAPI", "APIENTRY", "extern", "inline", "static")]
    if not words:
        return None
    if words == ["unsigned"]:
        name = "unsigned"
    elif len(words) > 1 and words[0] in ("unsigned", "signed"):
        name = words[0] + " " + words[1]
    else:
        name = words[-1] if len(words) == 1 else " ".join(words)
    b = base.get(name, name if name in ("unsigned int", "unsigned char", "signed char") else None)
    if b is None:
        return None
    if stars:
        return "void" + "*" * stars if b == "void" else b + "*" * stars
    return b


def split_params(s, base):
    s = s.strip()
    if s in ("", "void"):
        return []
    out = []
    for p in s.split(","):
        p = p.strip()
        # tira o nome do parametro (ultimo identificador, se ha mais de uma palavra)
        m = re.match(r"^(.*?)(\b[A-Za-z_]\w*)\s*(\[[^\]]*\])?$", p)
        typ = p
        if m and (" " in p.strip() or "*" in p):
            head, name, arr = m.group(1), m.group(2), m.group(3)
            if head.strip() and name not in BASE and name not in BASE_TGL:
                typ = head + ("*" if arr else "")
        t = norm_type(typ, base)
        if t is None:
            return None
        out.append(t)
    return out


def parse_protos(text, base, prefix_re):
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    text = re.sub(r"//[^\n]*", " ", text)
    text = re.sub(r"^\s*#.*$", " ", text, flags=re.M)
    protos = {}
    for m in re.finditer(prefix_re + r"([\w\s\*]+?)\s*\b(gl[A-Z]\w*)\s*\(([^;{}]*)\)\s*;", text):
        ret, name, params = m.group(1), m.group(2), m.group(3)
        r = norm_type(ret, base)
        ps = split_params(params, base)
        if r is None or ps is None:
            continue
        protos.setdefault(name, (r, ps))
    return protos


def tinygl_protos(path, sodos_path):
    text = open(path, encoding="latin-1").read()
    # comentarios com prototipos "inline" falsos ficam de fora
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    protos = parse_protos(text, BASE_TGL, r"(?:^|\n|;)\s*")
    # PROTO_GLn(nome) do TinyGL
    for m in re.finditer(r"PROTO_GL([1-4])\((\w+)\)", text):
        n, name = int(m.group(1)), m.group(2)
        protos.setdefault("gl%s%df" % (name, n), ("void", ["float"] * n))
        protos.setdefault("gl%s%dd" % (name, n), ("void", ["double"] * n))
        protos.setdefault("gl%s%dfv" % (name, n), ("void", ["float*"]))
        protos.setdefault("gl%s%ddv" % (name, n), ("void", ["double*"]))
    sod = open(sodos_path, encoding="latin-1").read()
    for k, v in parse_protos(sod, BASE_TGL, r"(?:^|\n)\s*").items():
        protos[k] = v
    return protos


def cast(val, to):
    return "(%s)%s" % (to, val)


# escala das cores inteiras (glColor3ub etc.) para 0..1
ESCALA = {"b": "127.0f", "ub": "255.0f", "s": "32767.0f", "us": "65535.0f",
          "i": "2147483647.0f", "ui": "4294967295.0f", "f": None, "d": None}
VARIANTE = re.compile(r"^gl(Vertex|Color|Normal|TexCoord|RasterPos)([1-4])(b|s|i|f|d|ub|us|ui)(v?)$")


def sintetiza(n, ps, tp, defined):
    """Corpo de uma variante (glVertex3d, glColor4ubv...) feita sobre a versao
    float que o TinyGL tem, ou None."""
    m = VARIANTE.match(n)
    if m:
        fam, k, suf, vec = m.group(1), int(m.group(2)), m.group(3), m.group(4)
        vals = ["a0[%d]" % i for i in range(k)] if vec else ["a%d" % i for i in range(k)]
        if fam == "Color" and ESCALA[suf]:
            vals = ["(float)%s / %s" % (v, ESCALA[suf]) for v in vals]
        else:
            vals = ["(float)%s" % v for v in vals]
        # numero de componentes que o TinyGL aceita
        alvo = k
        if fam == "TexCoord":
            if k == 1:
                vals.append("0.0f"); alvo = 2
            elif k == 3:
                vals.append("1.0f"); alvo = 4
        if fam == "Normal":
            alvo = 3
        if fam == "Color" and k == 3 and "glColor3f" not in defined:
            vals.append("1.0f"); alvo = 4
        base = "gl%s%df" % (fam, alvo)
        if base not in defined or base not in tp:
            if fam == "TexCoord" and alvo == 4 and "glTexCoord2f" in defined:
                base, vals = "glTexCoord2f", vals[:2]
            elif fam == "Vertex" and alvo == 4 and "glVertex4f" not in defined:
                return None
            else:
                return None
        return base, "%s(%s);" % (base, ", ".join(vals))
    if n in ("glLoadMatrixd", "glMultMatrixd"):
        f = n[:-1] + "f"
        if f in defined:
            return f, "float m[16]; int i; for (i = 0; i < 16; i++) m[i] = (float)a0[i]; %s(m);" % f
    if re.match(r"^glRect[dfis]v?$", n) and "glRectf" in defined:
        if n.endswith("v"):
            return "glRectf", "glRectf((float)a0[0], (float)a0[1], (float)a1[0], (float)a1[1]);"
        return "glRectf", "glRectf((float)a0, (float)a1, (float)a2, (float)a3);"
    if n in ("glMateriali", "glLighti") and n[:-1] + "f" in defined:
        f = n[:-1] + "fv"
        return f, "float v[4] = {(float)a2, 0, 0, 0}; %s(a0, a1, v);" % f
    if n in ("glMaterialiv", "glLightiv") and n[:-2] + "fv" in defined:
        f = n[:-2] + "fv"
        return f, "float v[4]; int i; for (i = 0; i < 4; i++) v[i] = (float)a2[i]; %s(a0, a1, v);" % f
    return None


def main():
    mingw, tgl, sod, nmfile, out = sys.argv[1:6]
    win = parse_protos(open(mingw, encoding="latin-1").read(), BASE, r"WINGDIAPI\s+")
    tp = tinygl_protos(tgl, sod)
    defined = set()
    for line in open(nmfile):
        parts = line.split()
        if len(parts) >= 3 and parts[1] in ("T", "t") and parts[2].startswith("gl"):
            defined.add(parts[2])
    names = sorted(n for n in win if n not in MANUAIS)
    L = []
    L.append("/* ogl_gen.c - GERADO por scripts/genogl.py: nao edite. */")
    L.append('#include "wine_int.h"')
    L.append("void ogl_falta(const char* nome); /* ogl.c: avisa uma vez */")
    L.append("void ogl_ctx_needed(void);")
    chamadas = stubs = 0
    for n in names:
        r, ps = win[n]
        args = ", ".join("%s a%d" % (t, i) for i, t in enumerate(ps)) or "void"
        use = n in defined and n in tp and len(tp[n][1]) == len(ps)
        sint = None if use else sintetiza(n, ps, tp, defined)
        if sint:
            base, body = sint
            tr, tps = tp[base]
            decl = "extern %s %s(%s);" % (tr, base, ", ".join(tps) or "void")
            if decl not in L:
                L.append(decl)
            chamadas += 1
        elif use:
            tr, tps = tp[n]
            L.append("extern %s %s(%s);" % (tr, n, ", ".join(tps) or "void"))
            call = "%s(%s)" % (n, ", ".join(cast("a%d" % i, tps[i]) for i in range(len(ps))))
            body = ("return (%s)%s;" % (r, call)) if r != "void" else call + ";"
            chamadas += 1
        else:
            body = 'ogl_falta("%s");' % n
            for i in range(len(ps)):
                body += " (void)a%d;" % i
            if r != "void":
                body += " return (%s)0;" % r
            stubs += 1
        L.append("static WINAPI %s w_%s(%s) { %s }" % (r, n, args, body))
    L.append("const struct wine_sym ogl_gen_syms[] = {")
    for n in names:
        L.append('    {"%s", (void*)w_%s},' % (n, n))
    L.append("    {0, 0}};")
    open(out, "w").write("\n".join(L) + "\n")
    sys.stderr.write("genogl: %d chamam o TinyGL, %d stubs, %d manuais\n" % (chamadas, stubs, len(MANUAIS & set(win))))


if __name__ == "__main__":
    main()
