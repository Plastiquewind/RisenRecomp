"""Builds lib<library>.so for a 64-bit game: the lifted modules of generated/modules64.inc and the 64-bit host
(android-win32-d3d9-host/host/host64_android.c, one translation unit) for AArch64, linked with the native Direct3D
bridge (libport_dxvk.a) and the shader compiler (vkd3d). Needs the native libraries first:

    python ext/android-port-native-libs/tools/fetch_sources.py --only dxvk --only host-tools
    python ext/android-port-native-libs/tools/build_dxvk.py
    python ext/android-port-native-libs/tools/build_vkd3d.py

The lifted sources are the bulk of the work (every file compiles apart, objects are cached by their inputs): -O2 by
default, which costs little more build time than -O1 (the largest file, ~450 MB of C, 69 s against 50 s) and runs
the game faster; --opt 1 for a quicker build while bringing a game up.

    python ext/android-port-build/tools/build_android64.py [--opt N] [--opt-module ID=N ...] [--jobs N] [--output PATH]

--opt-module raises (or lowers) the level of one lifted module, by its MODULE64 id: a small module whose loops carry
the time (a video codec's colour conversion, say) gains from -O2's vectoriser at little build cost.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import hashlib
import os
from pathlib import Path
import re
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import port

ROOT = port.GAME
HOST = port.HOST
NATIVE = port.NATIVE
CPU64 = port.LIFTER / "reference/pcrecomp/runtime/recomp64_cpu"
TARGET = "--target=aarch64-linux-android29"


def module_ids(generated):
    """(id, folder) of every MODULE64 line of generated/modules64.inc; the folder is the id with '-' for '_' as lifted."""
    ids = re.findall(r"^MODULE64\((\w+),", (generated / "modules64.inc").read_text(encoding="utf-8"), re.M)
    folders = {p.name.replace("-", "_"): p for p in generated.iterdir() if p.is_dir()}
    return [(i, folders[i]) for i in ids]


def sha(data):
    return hashlib.sha256(data).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--generated", type=Path, default=ROOT / "generated")
    parser.add_argument("--output", type=Path, default=ROOT / "build/android" / port.LIBRARY_FILE)
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 1)
    parser.add_argument("--opt", type=int, default=2, choices=(0, 1, 2), help="optimisation level of the lifted code")
    parser.add_argument("--opt-module", action="append", default=[], metavar="ID=N",
                        help="optimisation level of one lifted module (MODULE64 id), repeatable")
    args = parser.parse_args()

    module_opt = {}
    for item in args.opt_module:
        ident, _, level = item.partition("=")
        if level not in ("0", "1", "2", "3"):
            parser.error(f"--opt-module {item}: expected ID=0..3")
        module_opt[ident] = level
    ndk = port.android_ndk()
    bin_dir = ndk / "toolchains/llvm/prebuilt/windows-x86_64/bin"
    clang = bin_dir / "clang.exe"
    if not clang.is_file():
        parser.error(f"NDK compiler not found: {clang}")
    for needed in (NATIVE / "build/dxvk/libport_dxvk.a", NATIVE / "build/vkd3d/libvkd3d_shader.a"):
        if not needed.is_file():
            parser.error(f"missing {needed}: build the native libraries first (see --help)")
    generated = args.generated.resolve()
    compiler = subprocess.check_output([str(clang), "--version"], text=True)
    out = args.output.resolve()
    obj_root = out.parent / "obj64"
    obj_root.mkdir(parents=True, exist_ok=True)

    # ARMv8.2: the LSE atomics inline, as the 32-bit build (every 64-bit Android SoC since 2018).
    common = [TARGET, "-march=armv8.2-a", f"-O{args.opt}", "-fno-strict-aliasing", "-fwrapv", "-fvisibility=hidden",
              "-fPIC", "-ffp-contract=off", "-fno-math-errno", "-g0", "-std=gnu11", "-DRECOMP_TLS=_Thread_local",
              "-I" + str(CPU64)]
    tasks = []   # (source, flags)
    modules = module_ids(generated)
    unknown = set(module_opt) - {ident for ident, _ in modules}
    if unknown:
        parser.error(f"--opt-module: no such module {', '.join(sorted(unknown))}")
    for ident, folder in modules:
        # RECOMP64_SITE_CACHE: each indirect call site keeps the lifted body it reached last (cpu64.h); the host's
        # HOST64_SITE_CACHE=0 turns the caches off at run time. RECOMP64_CONST_GUEST_BASE: the host sets the guest
        # base once, before any lifted code runs, so lifted bodies load it once. The capture-tracking limit keeps
        # LLVM from ignoring the bodies' restrict CPU in large functions, which use it more than 100 times.
        flags = common + ["-w", "-DRECOMP64_SITE_CACHE", "-DRECOMP64_CONST_GUEST_BASE",
                          "-mllvm", "-capture-tracking-max-uses-to-explore=100000", "-I" + str(folder)]
        if ident in module_opt:
            flags = [f"-O{module_opt[ident]}" if f.startswith("-O") else f for f in flags]
        renames = [f"-Drecomp_dispatch_table={ident}_dispatch_table", f"-Drecomp_dispatch_count={ident}_dispatch_count",
                   f"-Drecomp_imports={ident}_imports"]
        for source in sorted(folder.glob("recomp_funcs_*.c")):
            tasks.append((source, flags))
        for name in ("recomp_dispatch.c", "recomp_imports.c"):
            tasks.append((folder / name, flags + renames))
    host_flags = common + ["-Wall", "-Wno-unused-function", "-Wno-unused-variable", "-DPORT_ANDROID_APP",
                           "-I" + str(HOST / "host"), "-I" + str(ROOT / "android/game"), "-I" + str(generated),
                           "-I" + str(NATIVE / "build/dxvk")]
    tasks.append((HOST / "host/host64_android.c", host_flags))
    tasks.append((HOST / "host/hlsl_vkd3d.c", host_flags + ["-I" + str(NATIVE / "reference/vkd3d/include"),
                                                           "-I" + str(HOST / "runtime")]))

    host_inputs = b"".join(p.read_bytes() for p in sorted((HOST / "host").glob("host64*.[ch]")) +
                           sorted((HOST / "host").glob("guest_*.h")) + sorted((ROOT / "android/game").glob("*.h")) +
                           [generated / "modules64.inc", NATIVE / "build/dxvk/guest_slots64.inc"])
    # Every source includes the lifter's CPU header, whose inline helpers end up in each object.
    cpu_inputs = b"".join(p.read_bytes() for p in sorted(CPU64.glob("*.h")))

    def compile_one(task):
        source, flags = task
        obj = obj_root / (sha(str(source).encode())[:8] + "_" + source.stem + ".o")
        stamp = obj.with_suffix(".key")
        key = sha(compiler.encode() + source.read_bytes() + repr(flags).encode() + cpu_inputs +
                  (host_inputs if source.parent == HOST / "host" else b""))
        if stamp.is_file() and obj.is_file() and stamp.read_text() == key:
            return obj, True
        result = subprocess.run([str(clang), *flags, "-c", str(source), "-o", str(obj)], cwd=ROOT, text=True,
                                capture_output=True)
        if result.returncode:
            raise RuntimeError(f"compile failed: {source}\n{result.stdout}{result.stderr}")
        if result.stderr:
            print(result.stderr.rstrip(), flush=True)
        stamp.write_text(key)
        return obj, False

    objects, cached = [], 0
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        futures = [pool.submit(compile_one, task) for task in tasks]
        for index, future in enumerate(as_completed(futures), 1):
            try:
                obj, reused = future.result()
            except BaseException:
                for pending in futures:
                    pending.cancel()
                raise
            objects.append(obj)
            cached += reused
            if index % 25 == 0 or index == len(tasks):
                print(f"compiled {index}/{len(tasks)} ({cached} cached)", flush=True)

    response = obj_root / "link.rsp"
    response.write_text("\n".join('"' + p.as_posix() + '"' for p in sorted(objects)))
    libcxx = ndk / "toolchains/llvm/prebuilt/windows-x86_64/sysroot/usr/lib/aarch64-linux-android/libc++_shared.so"
    subprocess.run([str(clang), TARGET, "-shared", "-Wl,-z,defs", "-Wl,-z,max-page-size=16384", "@" + str(response),
                    "-o", str(out), "-lm", "-ldl", "-llog", "-landroid", "-laaudio",
                    str(NATIVE / "build/dxvk/libport_dxvk.a"), str(NATIVE / "build/vkd3d/libvkd3d_shader.a"),
                    "-Wl,--exclude-libs,libvkd3d_shader.a", str(libcxx)], cwd=ROOT, check=True)
    print(f"built {out} ({out.stat().st_size} bytes) from {len(tasks)} sources, {cached} cached")


if __name__ == "__main__":
    main()
