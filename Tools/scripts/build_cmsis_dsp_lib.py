#!/usr/bin/env python3
'''
Build a CMSIS-DSP static library for libraries/AP_GyroFFT/CMSIS_5/lib.

The M4 and M7 libraries there are Arm's prebuilt GCC libraries from the CMSIS_5
5.6.0 release, unchanged (their sha256 equal the Git LFS ids at that tag).
Arm ships none for the Cortex-M55, so this script fetches the same release
and builds one from source with the options of Arm's GCC projects
(CMSIS/DSP/Projects/GCC/arm_cortexM_math.uvprojx): -fno-strict-aliasing
-ffunction-sections -fdata-sections -ffp-contract=off, ARM_MATH_MATRIX_CHECK,
ARM_MATH_ROUNDING, ARM_MATH_LOOPUNROLL, one object per source file, and the
C arm_bitreversal2.c (not the .S). Arm's objects record "Aggressive Speed"
(-O2 or -O3); -O2 is used: the FFT stages come out the same size at both,
and arm_mat_mult_f32 matches Arm's size better at -O2. No debug information
(Arm's libraries have it), which keeps the library under half the size.

  Tools/scripts/build_cmsis_dsp_lib.py --workdir /tmp/cmsis cortexM55lfdp_nomve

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

CMSIS_URL = 'https://github.com/ARM-software/CMSIS_5.git'
CMSIS_TAG = '5.6.0'
CMSIS_COMMIT = 'b5f0603d6a584d1724d952fd8b0737458b90d62b'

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

TARGETS = {
    # STM32N6 with Helium off, as libraries/AP_HAL_ChibiOS/hwdef/scripts/STM32N657xx.py
    'cortexM55lfdp_nomve': ['-mcpu=cortex-m55+nomve', '-mfloat-abi=hard', '-mthumb'],
}

# symbols AP_HAL_ChibiOS/DSP.cpp uses, including CMSIS internal FFT stages
REQUIRED_SYMBOLS = [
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


def run(cmd, **kwargs):
    print(' '.join(cmd), flush=True)
    subprocess.run(cmd, check=True, **kwargs)


def fetch(workdir):
    '''sparse, blob-less clone of the pinned release, without Git LFS objects'''
    src = os.path.join(workdir, 'CMSIS_5-%s' % CMSIS_TAG)
    env = dict(os.environ, GIT_LFS_SKIP_SMUDGE='1')
    if not os.path.isdir(src):
        run(['git', 'clone', '--filter=blob:none', '--no-checkout', '--depth', '1',
             '--branch', CMSIS_TAG, CMSIS_URL, src], env=env)
        run(['git', '-C', src, 'sparse-checkout', 'set', '--no-cone',
             '/CMSIS/DSP/Include/', '/CMSIS/DSP/Source/', '/CMSIS/Core/Include/'], env=env)
        run(['git', '-C', src, 'checkout', CMSIS_TAG], env=env)
    head = subprocess.run(['git', '-C', src, 'rev-parse', 'HEAD'], check=True,
                          capture_output=True, text=True).stdout.strip()
    if head != CMSIS_COMMIT:
        sys.exit('CMSIS_5 checkout is at %s, expected %s (%s)' % (head, CMSIS_COMMIT, CMSIS_TAG))
    return src


def sources(src):
    files = []
    for d in SOURCE_DIRS:
        folder = os.path.join(src, 'CMSIS', 'DSP', 'Source', d)
        # arm_*.c only: the <Group>.c files #include every source of their folder
        files += [os.path.join(folder, f) for f in sorted(os.listdir(folder))
                  if f.startswith('arm_') and f.endswith('.c')]
    names = [os.path.basename(f) for f in files]
    if len(set(names)) != len(names):
        sys.exit('duplicate source file names')
    return files


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('target', choices=sorted(TARGETS.keys()))
    parser.add_argument('--workdir', required=True, help='folder for the CMSIS_5 checkout and objects')
    parser.add_argument('--cc', default='arm-none-eabi-gcc')
    parser.add_argument('--output', default=None, help='library path (default: in AP_GyroFFT/CMSIS_5/lib)')
    parser.add_argument('-j', '--jobs', type=int, default=os.cpu_count())
    args = parser.parse_args()

    workdir = os.path.abspath(args.workdir)
    os.makedirs(workdir, exist_ok=True)
    src = fetch(workdir)

    prefix = args.cc[:-len('gcc')] if args.cc.endswith('gcc') else 'arm-none-eabi-'
    ar = prefix + 'ar'
    nm = prefix + 'nm'
    libname = 'libarm_%s_math.a' % args.target
    output = args.output
    if output is None:
        root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
        output = os.path.join(root, 'libraries', 'AP_GyroFFT', 'CMSIS_5', 'lib', libname)

    objdir = os.path.join(workdir, 'obj-%s' % args.target)
    shutil.rmtree(objdir, ignore_errors=True)
    os.makedirs(objdir)

    flags = TARGETS[args.target] + COMMON_FLAGS + [
        '-ffile-prefix-map=%s=CMSIS_5-%s' % (src, CMSIS_TAG),
        '-I', os.path.join(src, 'CMSIS', 'DSP', 'Include'),
        '-I', os.path.join(src, 'CMSIS', 'Core', 'Include'),
    ]
    files = sources(src)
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
    print('compiled %u files with: %s' % (len(files), ' '.join(TARGETS[args.target] + COMMON_FLAGS)))

    if os.path.exists(output):
        os.unlink(output)
    print('%s rcsD %s <%u objects>' % (ar, output, len(objects)), flush=True)
    subprocess.run([ar, 'rcsD', output] + objects, check=True)

    defined = subprocess.run([nm, '--defined-only', '-g', output], check=True,
                             capture_output=True, text=True).stdout.split()
    missing = [s for s in REQUIRED_SYMBOLS if s not in defined]
    if missing:
        sys.exit('missing symbols: %s' % ' '.join(missing))
    print('wrote %s' % output)


if __name__ == '__main__':
    main()
