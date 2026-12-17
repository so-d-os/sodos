#!/usr/bin/env python3
"""sodos-clang.py - o "clang" do toolchain custom do engine do Flutter.

O GN do engine (//build/toolchain/custom) chama ${custom_toolchain}/bin/clang,
clang++ e ${custom_target_triple}-ar/nm/readelf/strip, sempre com is_clang. Os
utilitarios do host (flatc, impellerc...) continuam no clang Linux normal.

Compilar: o clang do proprio engine (FLUTTER_CLANG_DIR) com os headers e o
modelo de codigo do port do SODOS, os mesmos do firefox/sodos/sodos-cxxlib64:
libc++ 18 do port (com threads), libc do SODOS (firefox/sodos/include,
c_compiler/include) e o sodos_dart_compat.h do port do Dart (o engine embute a
VM do Dart).

Ligar: repassa ao driver do port (firefox/toolchain/sodos-gcc.py, LP64), que
liga com o GNU ld e converte para SOX2; -shared vira objeto relocavel.
"""
import glob
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SRC13 = os.path.dirname(os.path.dirname(HERE))
FF = os.path.join(SRC13, "firefox")
SODOS = os.path.join(FF, "sodos")
C = os.path.join(SRC13, "c_compiler")
DART_INC = os.path.join(SRC13, "dart", "port", "include")
CLANG_DIR = os.environ.get("FLUTTER_CLANG_DIR") or os.path.join(
    os.path.expanduser("~"), "fluttersrc", "engine", "src", "flutter", "buildtools",
    "linux-x64", "clang", "bin")
GCC_DRIVER = os.path.join(FF, "toolchain", "sodos-gcc.py")

# Flags do GN que nao valem aqui (o alvo nao e um Linux com glibc).
DROP = ("-fsanitize", "-stdlib=", "-fuse-ld=", "--target=", "-fprofile", "-fcoverage",
        "--rtlib=", "-rtlib=", "-unwindlib=", "--unwindlib=",
        # sem canario na pilha no SODOS (o sodos-cxxlib64 tambem desliga);
        # vindo depois do -fno-stack-protector, o do engine o desfazia
        "-fstack-protector", "--param=ssp-buffer-size")
DROP_PAIR = ("--sysroot", "-target")


def is_cxx():
    # Os atalhos do scripts/toolchain.sh dizem quem foi chamado.
    return os.environ.get("SODOS_CLANG_KIND") == "cxx"


def resource_include():
    clang = os.path.join(CLANG_DIR, "clang")
    rd = subprocess.check_output([clang, "-print-resource-dir"], text=True).strip()
    return os.path.join(rd, "include")


def clean(args):
    out = []
    i = 0
    while i < len(args):
        a = args[i]
        if a in DROP_PAIR and i + 1 < len(args):
            i += 2
            continue
        if a.startswith(DROP) or a.startswith("--sysroot="):
            i += 1
            continue
        out.append(a)
        i += 1
    return out


def code_model(args):
    """Como o sodos-cxxlib64: sem -fPIC, large e nao-PIC; com -fPIC/-fPIE,
    PIC no modelo small e TLS initial-exec."""
    model = ["-mcmodel=large", "-fno-pic", "-fno-pie", "-fno-jump-tables"]
    if os.environ.get("SODOS_PIC"):
        model = ["-fPIC", "-ftls-model=initial-exec"]
    for a in args:
        if a in ("-fPIC", "-fpic", "-fPIE", "-fpie"):
            model = ["-ftls-model=initial-exec"]
        elif a in ("-fno-pic", "-fno-PIC", "-fno-pie", "-fno-PIE"):
            model = ["-mcmodel=large", "-fno-pic", "-fno-pie", "-fno-jump-tables"]
    return model


def compile_cmd(args):
    cxx = is_cxx()
    clang = os.path.join(CLANG_DIR, "clang++" if cxx else "clang")
    cmd = [clang, "--target=x86_64-linux-gnu", "-nostdinc", "-mno-red-zone",
           "-fno-stack-protector", "-fcf-protection=none", "-D__SODOS__"]
    cmd += code_model(args)
    if cxx:
        cmd += ["-nostdinc++", "-fno-exceptions", "-D_LIBCPP_PSTL_CPU_BACKEND_SERIAL",
                "-isystem", os.path.join(SODOS, "libcxx64", "include"),
                "-isystem", os.path.join(FF, "vendor", "libcxx-18.1.8", "include"),
                "-isystem", os.path.join(SODOS, "libcxx", "include")]
    cmd += ["-isystem", DART_INC,
            "-isystem", os.path.join(SODOS, "include"),
            "-isystem", os.path.join(C, "include"),
            "-isystem", resource_include(),
            "-include", os.path.join(DART_INC, "sodos_dart_compat.h")]
    # Os -Werror do engine valem para o clang do Linux; os avisos daqui
    # (headers do port, libc++ 18) nao sao erros de port.
    return cmd + clean(args) + ["-Wno-error", "-Wno-unknown-warning-option"]


def main():
    args = sys.argv[1:]
    if any(a in ("--version", "-dumpversion", "-print-resource-dir") for a in args):
        return subprocess.call([os.path.join(CLANG_DIR, "clang")] + args)
    compile_only = any(a in ("-c", "-E", "-S", "-M", "-MM") for a in args)
    if compile_only:
        cmd = compile_cmd(args)
        if os.environ.get("SODOS_CC_DEBUG"):
            sys.stderr.write("+ " + " ".join(cmd) + "\n")
        return subprocess.call(cmd)
    # Link: o driver do port (C++ LP64 -> SOX2), com os objetos do port do
    # Dart (dart/scripts/build-port.sh: sodos_dart_libc, epoll, timerfd...),
    # como faz o dart/toolchain/bin/x86_64-sodos64-g++.
    port = sorted(glob.glob(os.path.join(SRC13, "dart", "build", "port", "*.o")))
    env = dict(os.environ, SODOS_CC_64="1", SODOS_CC_KIND="cxx")
    return subprocess.call([sys.executable, GCC_DRIVER] + clean(args) + port, env=env)


if __name__ == "__main__":
    sys.exit(main())
