project('DeblendS', 'cpp',
  default_options : ['buildtype=release', 'b_ndebug=if-release', 'cpp_std=c++17'],
  meson_version : '>=0.64.0',
  version : '1.2.0'
)

# Vendored AviSynth+ (3.7.5) and VapourSynth (API 4) headers.
incs = include_directories('src')
api = include_directories('include/avisynth', 'include/vapoursynth', is_system : true)

cxx = meson.get_compiler('cpp')
# The decisions compare products of doubles and the masks round exactly: strict floating point everywhere.
if cxx.get_argument_syntax() == 'msvc'
  add_project_arguments('/fp:precise', language : 'cpp')
else
  add_project_arguments('-Wall', '-Wextra', '-ffp-contract=off', language : 'cpp')
  if host_machine.cpu_family() in ['x86', 'x86_64']
    add_project_arguments('-mfpmath=sse', '-msse2', language : 'cpp')
  endif
endif

core_sources = ['src/core/cadence.cpp', 'src/core/decision.cpp', 'src/core/detection.cpp', 'src/core/overlay.cpp',
  'src/core/picture.cpp', 'src/core/cpu.cpp', 'src/core/kernels_c.cpp']

# Row kernels, selected at runtime (cpu.cpp); every file has the compiler flags of its instruction set.
simd_libs = []
cpu = host_machine.cpu_family()
if cpu in ['x86', 'x86_64']
  add_project_arguments('-DDEBLENDS_X86', language : 'cpp')
  msvc = cxx.get_argument_syntax() == 'msvc'
  foreach set : [
    ['sse2', [], []],
    ['sse41', [], ['-msse4.1']],
    ['avx', ['/arch:AVX'], ['-mavx']],
    ['avx2', ['/arch:AVX2'], ['-mavx2']],
    ['avx512', ['/arch:AVX512'], ['-mavx512f', '-mavx512bw', '-mavx512dq']],
  ]
    simd_libs += static_library('kernels_' + set[0], 'src/core/kernels_' + set[0] + '.cpp',
      include_directories : incs,
      cpp_args : msvc ? set[1] : set[2],
      gnu_symbol_visibility : 'hidden',
      pic : true
    )
  endforeach
elif cpu == 'aarch64'
  add_project_arguments('-DDEBLENDS_NEON', language : 'cpp')
  core_sources += 'src/core/kernels_neon.cpp'
endif

# VapourSynth only autoloads *.dylib on macOS, while Meson defaults to *.so for modules.
module_kwargs = {}
if host_machine.system() == 'darwin'
  module_kwargs += {'name_suffix' : 'dylib'}
endif

if get_option('python_package')
  # Same layout as the VapourSynth PyPI package autoloads from: site-packages/vapoursynth/plugins
  py = import('python').find_installation(pure : false)
  install_dir = join_paths(py.get_install_dir(), 'vapoursynth', 'plugins')
else
  install_dir = join_paths(get_option('prefix'), get_option('libdir'), 'vapoursynth')
endif

# Compiled once for the plugin and the two test targets.
core = static_library('core', core_sources,
  include_directories : incs,
  link_with : simd_libs,
  gnu_symbol_visibility : 'hidden',
  pic : true
)

shared_module('DeblendS', ['src/avs_plugin.cpp', 'src/statsfile.cpp', 'src/vs_plugin.cpp'],
  include_directories : [incs, api],
  dependencies : dependency('threads'),
  link_with : core,
  install : true,
  install_dir : install_dir,
  gnu_symbol_visibility : 'hidden',
  kwargs : module_kwargs
)

# C interface to the core for test/test_core.py: meson compile -C build core_test
shared_library('core_test', ['test/core_api.cpp'],
  include_directories : incs,
  link_with : core,
  gnu_symbol_visibility : 'hidden',
  build_by_default : false
)

# The path of the statistics file in both encodings (Windows).
test('path', executable('path_test', ['test/path_test.cpp', 'src/statsfile.cpp'],
  include_directories : incs,
  build_by_default : false
))

# Every instruction set against plain C++: meson test -C build
test('kernels', executable('kernels_test', ['test/kernels_test.cpp'],
  include_directories : incs,
  link_with : core,
  build_by_default : false
))
