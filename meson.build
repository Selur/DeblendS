project('DeblendS', 'cpp',
  default_options : ['buildtype=release', 'b_ndebug=if-release', 'cpp_std=c++17'],
  meson_version : '>=0.64.0',
  version : '1.0.0'
)

# Vendored VapourSynth (API 4) headers.
incs = include_directories('src')
api = include_directories('include/vapoursynth', is_system : true)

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

core_sources = ['src/core/cadence.cpp', 'src/core/decision.cpp', 'src/core/picture.cpp']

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

shared_module('DeblendS', core_sources + ['src/statsfile.cpp', 'src/vs_plugin.cpp'],
  include_directories : [incs, api],
  dependencies : dependency('threads'),
  install : true,
  install_dir : install_dir,
  gnu_symbol_visibility : 'hidden',
  kwargs : module_kwargs
)

# C interface to the core for test/test_core.py: meson compile -C build core_test
shared_library('core_test', core_sources + ['test/core_api.cpp'],
  include_directories : incs,
  gnu_symbol_visibility : 'hidden',
  build_by_default : false
)
