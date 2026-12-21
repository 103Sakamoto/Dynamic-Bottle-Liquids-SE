"""Compile the release shaders and record their SHA-256 hashes."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import ctypes as c
import hashlib
import json
import os
from pathlib import Path
from tempfile import TemporaryDirectory


SOURCE = Path(__file__).resolve().parent
COMPILER = Path(os.environ["SystemRoot"]) / "System32/d3dcompiler_47.dll"
D3D_COMPILE_STANDARD_FILE_INCLUDE = c.c_void_p(1)
D3DCOMPILE_OPTIMIZATION_LEVEL3 = 1 << 15


class Macro(c.Structure):
    _fields_ = [('Name', c.c_char_p), ('Definition', c.c_char_p)]


compile_from_file = c.WinDLL(str(COMPILER)).D3DCompileFromFile
compile_from_file.argtypes = [
    c.c_wchar_p, c.POINTER(Macro), c.c_void_p, c.c_char_p, c.c_char_p, c.c_uint,
    c.c_uint, c.POINTER(c.c_void_p), c.POINTER(c.c_void_p),
]
compile_from_file.restype = c.c_long


def data(blob):
    vt = c.cast(blob, c.POINTER(c.POINTER(c.c_void_p))).contents
    ptr = c.WINFUNCTYPE(c.c_void_p, c.c_void_p)(vt[3])(blob)
    size = c.WINFUNCTYPE(c.c_size_t, c.c_void_p)(vt[4])(blob)
    return c.string_at(ptr, size)


jobs = [
    ('Bottle', 'BottleVertex', 'VSMain', 'vs_5_0', ['DBL_VERTEX']),
    ('Bottle', 'BottleImmediate', 'PSMain', 'ps_5_0', []),
    ('Bottle', 'BottleDirectLiquid', 'PSMain', 'ps_5_0', ['DBL_NO_REFRACTION']),
    ('Bottle', 'BottleDirectLiquidOnlyCS', 'PSMain', 'ps_5_0', ['DBL_NO_REFRACTION', 'DBL_LIQUID_ONLY', 'DBL_CS_PREEXPOSED_ONLY']),
    ('Bottle', 'BottleDirectLiquidOnlyOpen', 'PSMain', 'ps_5_0', ['DBL_NO_REFRACTION', 'DBL_LIQUID_ONLY', 'DBL_CS_OPEN_ONLY']),
    ('Bottle', 'BottleDirectLiquidOnlyVanilla', 'PSMain', 'ps_5_0', ['DBL_NO_REFRACTION', 'DBL_LIQUID_ONLY', 'DBL_VANILLA_ONLY']),
    ('Bottle', 'BottleOptical', 'PSMain', 'ps_5_0', ['DBL_OPTICAL']),
    ('Bottle', 'BottleForward', 'PSMain', 'ps_5_0', ['DBL_OPTICAL', 'DBL_FORWARD']),
    ('Bottle', 'BottleForwardCS', 'PSMain', 'ps_5_0', ['DBL_OPTICAL', 'DBL_FORWARD', 'DBL_CS_PREEXPOSED_ONLY']),
    ('Bottle', 'BottleForwardOpen', 'PSMain', 'ps_5_0', ['DBL_OPTICAL', 'DBL_FORWARD', 'DBL_CS_OPEN_ONLY']),
    ('Bottle', 'BottleForwardVanilla', 'PSMain', 'ps_5_0', ['DBL_OPTICAL', 'DBL_FORWARD', 'DBL_VANILLA_ONLY']),
    ('OpticalCompose', 'ComposeVertex', 'VS', 'vs_5_0', []),
    ('OpticalCompose', 'ComposePixel', 'PS', 'ps_5_0', []),
    ('NativeCapture', 'NativeCapture', 'main', 'cs_5_0', []),
    ('Bottle', 'BottleNativeLiquid', 'PSMain', 'ps_5_0', ['DBL_NATIVE_GLASS']),
    ('NativeCapture', 'NativeCaptureCS', 'main', 'cs_5_0', ['DBL_CS_CAPTURE']),
    ('SharedBlur', 'SharedBlurDown', 'main', 'cs_5_0', []),
    ('SharedBlur', 'SharedBlurReverseDown', 'main', 'cs_5_0', ['DBL_REVERSE_DEPTH']),
    ('SharedBlur', 'SharedBlurCameraDown', 'main', 'cs_5_0', ['DBL_CAMERA_DEPTH']),
    ('SharedBlur', 'SharedBlurCameraReverseDown', 'main', 'cs_5_0', ['DBL_CAMERA_DEPTH', 'DBL_REVERSE_DEPTH']),
    ('SharedBlur', 'SharedBlurReduce', 'main', 'cs_5_0', ['DBL_REDUCE']),
    ('SharedBlur', 'SharedBlurDownLimited', 'main', 'cs_5_0', ['DBL_LIMIT_DISPATCH']),
    ('SharedBlur', 'SharedBlurReverseDownLimited', 'main', 'cs_5_0', ['DBL_REVERSE_DEPTH', 'DBL_LIMIT_DISPATCH']),
    ('SharedBlur', 'SharedBlurReduceLimited', 'main', 'cs_5_0', ['DBL_REDUCE', 'DBL_LIMIT_DISPATCH']),
    ('TmdShellOptics', 'TmdShellOptics', 'main', 'ps_5_0', []),
    ('TmdShellCoverage', 'TmdShellCoverage', 'main', 'ps_5_0', []),
    ('BottleProjection', 'BottleProjectionVS', 'VS', 'vs_5_0', []),
    ('BottleProjection', 'BottleProjectionPS', 'PS', 'ps_5_0', []),
    ('BottleProjection', 'BottleShadowMaskVS', 'VS', 'vs_5_0', ['PROJECTION_MASK']),
    ('BottleProjection', 'BottleShadowMaskPS', 'PS', 'ps_5_0', ['PROJECTION_MASK']),
    ('BottleProjection', 'BottleTileVS', 'TileVS', 'vs_5_0', []),
    ('BottleProjection', 'BottleCausticTilePS', 'CausticTilePS', 'ps_5_0', []),
    ('BottleProjection', 'BottleTilePS', 'TilePS', 'ps_5_0', []),
]


def compile_job(job, output_dir):
    source, name, entry, target, defines = job
    macros = (Macro * (len(defines) + 1))(*[Macro(x.encode(), b'1') for x in defines], Macro(None, None))
    code = c.c_void_p()
    err = c.c_void_p()
    hr = compile_from_file(
        str(SOURCE / (source + '.hlsl')), macros, D3D_COMPILE_STANDARD_FILE_INCLUDE, entry.encode(),
        target.encode(), D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, c.byref(code), c.byref(err),
    )
    try:
        diagnostics = data(err).decode(errors='replace').strip() if err.value else ''
        if hr < 0:
            raise RuntimeError(f'{name} ({entry}, {target}) failed with {hr & 0xffffffff:#x}: {diagnostics}')
        if diagnostics:
            print(f'{name} warnings:\n{diagnostics}', flush=True)
        output = output_dir / (name + '.cso')
        output.write_bytes(data(code))
        print(name, 'compiled', flush=True)
    finally:
        for blob in (code, err):
            if blob.value:
                vt = c.cast(blob, c.POINTER(c.POINTER(c.c_void_p))).contents
                c.WINFUNCTYPE(c.c_ulong, c.c_void_p)(vt[2])(blob)

def build(output_dir):
    output_dir.mkdir(parents=True, exist_ok=True)
    includes = sorted(path.name for path in SOURCE.glob('*.hlsli'))
    sources = dict.fromkeys([job[0] + '.hlsl' for job in jobs] + includes + [Path(__file__).name])
    inputs = {name: hashlib.sha256((SOURCE / name).read_bytes()).hexdigest() for name in sources}
    compiler_hash = hashlib.sha256(COMPILER.read_bytes()).hexdigest()
    outputs = [job[1] + '.cso' for job in jobs]
    manifest_name = 'shader-build.json'
    try:
        existing = json.loads((output_dir / manifest_name).read_text(encoding='utf-8'))
        current = {name: hashlib.sha256((output_dir / name).read_bytes()).hexdigest() for name in outputs}
        if existing == {**inputs, 'compiler_sha256': compiler_hash, **current}:
            print(f'Verified cached bytecode for {len(outputs)} production shaders.')
            return
    except (OSError, ValueError):
        pass
    with TemporaryDirectory(dir=output_dir) as folder:
        staging = Path(folder)
        with ThreadPoolExecutor(max_workers=min(len(jobs), os.cpu_count() or 4)) as pool:
            futures = [pool.submit(compile_job, job, staging) for job in jobs]
            for future in futures:
                future.result()
        if any(hashlib.sha256((SOURCE / name).read_bytes()).hexdigest() != digest for name, digest in inputs.items()):
            raise RuntimeError('Shader sources changed during compilation. Rerun the build.')
        manifest = {**inputs, 'compiler_sha256': compiler_hash}
        for name in outputs:
            manifest[name] = hashlib.sha256((staging / name).read_bytes()).hexdigest()
        (staging / manifest_name).write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')
        for name in [*outputs, manifest_name]:
            (staging / name).replace(output_dir / name)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, default=SOURCE / 'build/shaders')
    build(parser.parse_args().output.resolve())
