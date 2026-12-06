#!/usr/bin/env python3
'''
Build a CMSIS-DSP static library for the Cortex-M55 (STM32N6) gyro FFT.

cortexM55lfdp_nomve: scalar, for libraries/AP_GyroFFT/CMSIS_5/lib.
The M4 and M7 libraries there are Arm's prebuilt GCC libraries from the CMSIS_5
5.6.0 release, unchanged (their sha256 equal the Git LFS ids at that tag).
Arm ships none for the Cortex-M55, so this target fetches the same release
and builds one from source with the options of Arm's GCC projects
(CMSIS/DSP/Projects/GCC/arm_cortexM_math.uvprojx): -fno-strict-aliasing
-ffunction-sections -fdata-sections -ffp-contract=off, ARM_MATH_MATRIX_CHECK,
ARM_MATH_ROUNDING, ARM_MATH_LOOPUNROLL, one object per source file, and the
C arm_bitreversal2.c (not the .S). Arm's objects record "Aggressive Speed"
(-O2 or -O3); -O2 is used: the FFT stages come out the same size at both,
and arm_mat_mult_f32 matches Arm's size better at -O2. No debug information
(Arm's libraries have it), which keeps the library under half the size.

cortexM55lfdp_mve: Helium (MVE with floating point, ARM_MATH_MVEF), for
libraries/AP_GyroFFT/CMSIS-DSP. CMSIS_5 5.6.0 has no Helium code, so this
target fetches ARM-software/CMSIS-DSP v1.18.0 and the CMSIS_5 5.9.0 Core
headers (those of ChibiOS os/common/ext/ARM/CMSIS-5.9, which the STM32N6 build
uses), applies build_cmsis_dsp_lib_v1.18.0.patch (makes the Helium FFT stages
that AP_HAL_ChibiOS/DSP_Helium.cpp calls one by one non-static, declared in
arm_fft_stages_mve.h), and builds the same source folders, without the
float16 sources, with the same options. It also installs the headers that
arm_math.h, arm_fft_stages_mve.h, arm_common_tables.h and arm_const_structs.h
need (found with the compiler's dependency output).

  Tools/scripts/build_cmsis_dsp_lib.py --workdir /tmp/cmsis cortexM55lfdp_nomve
  Tools/scripts/build_cmsis_dsp_lib.py --workdir /tmp/cmsis cortexM55lfdp_mve

The output is deterministic for a given compiler (paths are mapped, the
archive is written in deterministic mode).

AP_FLAKE8_CLEAN
'''

import argparse
import concurrent.futures
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

# pinned sources: tag and the commit it must resolve to
SOURCES = {
    'CMSIS_5-5.6.0': {
        'url': 'https://github.com/ARM-software/CMSIS_5.git',
        'tag': '5.6.0',
        'commit': 'b5f0603d6a584d1724d952fd8b0737458b90d62b',
        'sparse': ['/CMSIS/DSP/Include/', '/CMSIS/DSP/Source/', '/CMSIS/Core/Include/'],
    },
    'CMSIS_5-5.9.0': {
        'url': 'https://github.com/ARM-software/CMSIS_5.git',
        'tag': '5.9.0',
        'commit': '2b7495b8535bdcb306dac29b9ded4cfb679d7e5c',
        'sparse': ['/CMSIS/Core/Include/'],
    },
    'CMSIS-DSP-v1.18.0': {
        'url': 'https://github.com/ARM-software/CMSIS-DSP.git',
        'tag': 'v1.18.0',
        'commit': '4b6f26593e9d3b24a9bc93b3646a3a859238eae2',
        'sparse': ['/Include/', '/PrivateInclude/', '/Source/', '/LICENSE'],
        'patch': os.path.join(ROOT, 'Tools', 'scripts', 'build_cmsis_dsp_lib_v1.18.0.patch'),
    },
}

SOURCE_DIRS = [
    'BasicMathFunctions',
    'CommonTables',
    'ComplexMathFunctions',
    'ControllerFunctions',
    'FastMathFunctions',
    'FilteringFunctions',
    'MatrixFunctions',
    'StatisticsFunctions',
    'SupportFunctions',
    'TransformFunctions',
]

COMMON_FLAGS = [
    '-O2', '-std=gnu99',
    '-fno-strict-aliasing', '-ffunction-sections', '-fdata-sections', '-ffp-contract=off',
    '-DARM_MATH_MATRIX_CHECK', '-DARM_MATH_ROUNDING', '-DARM_MATH_LOOPUNROLL',
]

# symbols AP_HAL_ChibiOS/DSP.cpp uses, including CMSIS internal FFT stages
REQUIRED_NOMVE = [
    'arm_bitreversal_32',
    'arm_cfft_radix8by2_f32',
    'arm_cfft_radix8by4_f32',
    'arm_cmplx_mag_squared_f32',
    'arm_mult_f32',
    'arm_radix8_butterfly_f32',
    'arm_rfft_32_fast_init_f32',
    'arm_rfft_64_fast_init_f32',
    'arm_rfft_128_fast_init_f32',
    'arm_rfft_256_fast_init_f32',
    'arm_rfft_512_fast_init_f32',
    'arm_rfft_1024_fast_init_f32',
    'stage_rfft_f32',
]

# symbols AP_HAL_ChibiOS/DSP.cpp, DSP.h and DSP_Helium.cpp use; arm_bitreversal_32_mve exists
# only in a build with ARM_MATH_MVEF and the patch applied
REQUIRED_MVE = [
    'arm_add_f32',
    'arm_bitreversal_32_mve',
    'arm_cfft_f32',
    'arm_cmplx_mag_squared_f32',
    'arm_max_f32',
    'arm_mean_f32',
    'arm_mult_f32',
    'arm_rfft_fast_f32',
    'arm_rfft_fast_init_32_f32',
    'arm_rfft_fast_init_64_f32',
    'arm_rfft_fast_init_128_f32',
    'arm_rfft_fast_init_256_f32',
    'arm_rfft_fast_init_512_f32',
    'arm_rfft_fast_init_1024_f32',
    'arm_scale_f32',
    'stage_rfft_f32',
]

TARGETS = {
    # STM32N6 with Helium off, as libraries/AP_HAL_ChibiOS/hwdef/scripts/STM32N657xx.py
    'cortexM55lfdp_nomve': {
        'dsp': 'CMSIS_5-5.6.0',
        'cflags': ['-mcpu=cortex-m55+nomve', '-mfloat-abi=hard', '-mthumb'],
        'folder': 'CMSIS_5',
        'required': REQUIRED_NOMVE,
    },
    # STM32N6 with Helium, as AP_HAL_ChibiOS/DSP_Helium.cpp is built (Tools/ardupilotwaf/chibios.py)
    'cortexM55lfdp_mve': {
        'dsp': 'CMSIS-DSP-v1.18.0',
        'core': 'CMSIS_5-5.9.0',
        'cflags': ['-mcpu=cortex-m55', '-mfloat-abi=hard', '-mthumb', '-DARM_MATH_MVEF'],
        'folder': 'CMSIS-DSP',
        'required': REQUIRED_MVE,
        'headers': ['arm_math.h', 'arm_fft_stages_mve.h', 'arm_common_tables.h', 'arm_const_structs.h'],
    },
}


def run(cmd, **kwargs):
    print(' '.join(cmd), flush=True)
    subprocess.run(cmd, check=True, **kwargs)


def git_out(src, *args):
    return subprocess.run(['git', '-C', src] + list(args), check=True,
                          capture_output=True, text=True).stdout.strip()


def fetch(workdir, name):
    '''sparse, blob-less clone of a pinned release, without Git LFS objects; patched if the release has a patch'''
    s = SOURCES[name]
    src = os.path.join(workdir, name)
    env = dict(os.environ, GIT_LFS_SKIP_SMUDGE='1')
    if not os.path.isdir(src):
        run(['git', 'clone', '--filter=blob:none', '--no-checkout', '--depth', '1',
             '--branch', s['tag'], s['url'], src], env=env)
        run(['git', '-C', src, 'sparse-checkout', 'set', '--no-cone'] + s['sparse'], env=env)
        run(['git', '-C', src, 'checkout', s['tag']], env=env)
    head = git_out(src, 'rev-parse', 'HEAD')
    if head != s['commit']:
        sys.exit('%s checkout is at %s, expected %s (%s)' % (name, head, s['commit'], s['tag']))
    if 'patch' in s:
        # start from the pristine release each time, then apply the patch
        run(['git', '-C', src, 'reset', '--quiet', '--hard', s['commit']])
        run(['git', '-C', src, 'clean', '--quiet', '-fdx'])
        run(['git', '-C', src, 'apply', '--whitespace=nowarn', s['patch']])
    return src


def dsp_paths(name, src):
    '''source root and include folders of a release'''
    if name.startswith('CMSIS_5-'):
        dsp = os.path.join(src, 'CMSIS', 'DSP')
        return os.path.join(dsp, 'Source'), [os.path.join(dsp, 'Include')]
    return os.path.join(src, 'Source'), [os.path.join(src, 'Include'), os.path.join(src, 'PrivateInclude')]


def sources(source_root):
    files = []
    for d in SOURCE_DIRS:
        folder = os.path.join(source_root, d)
        # arm_*.c only: the <Group>.c files #include every source of their folder; no float16 sources
        files += [os.path.join(folder, f) for f in sorted(os.listdir(folder))
                  if f.startswith('arm_') and f.endswith('.c') and not f.endswith('_f16.c')]
    names = [os.path.basename(f) for f in files]
    if len(set(names)) != len(names):
        sys.exit('duplicate source file names')
    return files


def install_headers(cc, flags, include_dir, headers, dest, workdir):
    '''copy the headers the given ones include from include_dir to dest, found with -MM'''
    probe = os.path.join(workdir, 'headers-probe.c')
    with open(probe, 'w') as f:
        f.write(''.join('#include "%s"\n' % h for h in headers))
    try:
        deps = subprocess.run([cc] + flags + ['-MM', probe], check=True,
                              capture_output=True, text=True).stdout
    finally:
        os.unlink(probe)
    found = sorted(set(d for d in deps.replace('\\\n', ' ').split()[1:]
                       if os.path.abspath(d).startswith(include_dir + os.sep)))
    shutil.rmtree(dest, ignore_errors=True)
    for h in found:
        rel = os.path.relpath(os.path.abspath(h), include_dir)
        os.makedirs(os.path.dirname(os.path.join(dest, rel)), exist_ok=True)
        shutil.copyfile(h, os.path.join(dest, rel))
    print('installed %u headers in %s' % (len(found), dest))


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('target', choices=sorted(TARGETS.keys()))
    parser.add_argument('--workdir', required=True, help='folder for the source checkouts and objects')
    parser.add_argument('--cc', default='arm-none-eabi-gcc')
    parser.add_argument('--output', default=None, help='library path (default: in AP_GyroFFT/<folder>/lib)')
    parser.add_argument('--no-headers', action='store_true', help='do not install the headers')
    parser.add_argument('-j', '--jobs', type=int, default=os.cpu_count())
    args = parser.parse_args()

    target = TARGETS[args.target]
    workdir = os.path.abspath(args.workdir)
    os.makedirs(workdir, exist_ok=True)
    dsp_name = target['dsp']
    src = fetch(workdir, dsp_name)
    source_root, dsp_includes = dsp_paths(dsp_name, src)
    prefix_maps = ['-ffile-prefix-map=%s=%s' % (src, dsp_name)]
    if 'core' in target:
        core = fetch(workdir, target['core'])
        prefix_maps.append('-ffile-prefix-map=%s=%s' % (core, target['core']))
    else:
        core = src
    core_include = os.path.join(core, 'CMSIS', 'Core', 'Include')

    prefix = args.cc[:-len('gcc')] if args.cc.endswith('gcc') else 'arm-none-eabi-'
    ar = prefix + 'ar'
    nm = prefix + 'nm'
    libname = 'libarm_%s_math.a' % args.target
    folder = os.path.join(ROOT, 'libraries', 'AP_GyroFFT', target['folder'])
    output = args.output or os.path.join(folder, 'lib', libname)

    objdir = os.path.join(workdir, 'obj-%s' % args.target)
    shutil.rmtree(objdir, ignore_errors=True)
    os.makedirs(objdir)

    includes = []
    for d in dsp_includes + [core_include]:
        includes += ['-I', d]
    flags = target['cflags'] + COMMON_FLAGS + prefix_maps + includes
    files = sources(source_root)
    objects = [os.path.join(objdir, os.path.basename(f)[:-2] + '.o') for f in files]

    def compile_one(pair):
        cfile, ofile = pair
        r = subprocess.run([args.cc] + flags + ['-c', cfile, '-o', ofile], capture_output=True, text=True)
        return cfile, r.returncode, r.stderr

    run([args.cc, '--version'])
    failed = False
    with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
        for cfile, rc, err in pool.map(compile_one, zip(files, objects)):
            if err:
                print('%s:\n%s' % (cfile, err))
            if rc != 0:
                failed = True
    if failed:
        sys.exit('compile failed')
    print('compiled %u files with: %s' % (len(files), ' '.join(target['cflags'] + COMMON_FLAGS)))

    os.makedirs(os.path.dirname(os.path.abspath(output)), exist_ok=True)
    if os.path.exists(output):
        os.unlink(output)
    print('%s rcsD %s <%u objects>' % (ar, output, len(objects)), flush=True)
    subprocess.run([ar, 'rcsD', output] + objects, check=True)

    defined = subprocess.run([nm, '--defined-only', '-g', output], check=True,
                             capture_output=True, text=True).stdout.split()
    missing = [s for s in target['required'] if s not in defined]
    if missing:
        sys.exit('missing symbols: %s' % ' '.join(missing))
    print('wrote %s' % output)

    if 'headers' in target and not args.no_headers:
        install_headers(args.cc, target['cflags'] + includes, dsp_includes[0], target['headers'],
                        os.path.join(folder, 'include'), workdir)
        shutil.copyfile(os.path.join(src, 'LICENSE'), os.path.join(folder, 'LICENSE'))


if __name__ == '__main__':
    main()
